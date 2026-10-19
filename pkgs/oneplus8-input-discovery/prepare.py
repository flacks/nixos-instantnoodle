"""Prepare, but never install, a OnePlus 8 input-bus diagnostic boot image.

The default changes only the slider bus status. The optional haptics diagnostic
also releases the panel's erroneous GPIO 61 claim before enabling I2C11, matching
the stock OnePlus 8 device tree. No devices, reset lines, kernel code, initrd,
command line or encrypted-root policy are added. This does not drive the motor.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

BUSES = (
    "/soc@0/geniqup@9c0000/i2c@984000",
)
HAPTICS_BUS = "/soc@0/geniqup@ac0000/i2c@a8c000"
PANEL = "/regulator-panel-avdd"
TLMM = "/soc@0/pinctrl@f100000"
PARTITION_SIZE = 100663296


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def boot_id(parts):
    digest = hashlib.sha1()
    for data in parts:
        digest.update(data)
        digest.update(struct.pack("<I", len(data)))
    return digest.digest() + bytes(12)


def parse_boot(image):
    require(1660 <= len(image) <= PARTITION_SIZE, "Invalid image length")
    require(image[:8] == b"ANDROID!", "Not an Android boot image")
    u32 = lambda offset: struct.unpack_from("<I", image, offset)[0]
    require(u32(40) == 2 and u32(1644) == 1660, "Expected boot header version 2")
    require(u32(36) == 4096, "Expected 4096-byte pages")
    require(u32(24) == 0 and u32(1632) == 0, "Unexpected second stage or recovery DTBO")
    require(struct.unpack_from("<Q", image, 1636)[0] == 0, "Unexpected recovery offset")
    sizes = [u32(offset) for offset in (8, 16, 24, 1632, 1648)]
    require(all(sizes[i] > 0 for i in (0, 1, 4)), "Missing kernel, initrd or DTB")
    header, cursor, parts = image[:4096], 4096, []
    for size in sizes:
        end, aligned = cursor + size, cursor + (size + 4095) // 4096 * 4096
        require(aligned <= len(image), "Truncated component")
        require(not any(image[end:aligned]), "Nonzero component padding")
        parts.append(image[cursor:end])
        cursor = aligned
    require(not any(image[cursor:]), "Unexpected image trailer")
    require(header[576:608] == boot_id(parts), "Boot payload digest mismatch")
    return header, parts


def fdt_properties(data):
    require(len(data) >= 40, "Truncated FDT header")
    magic, total, start, strings, _, version, _, _, string_size, block_size = struct.unpack_from(
        ">10I", data
    )
    require(magic == 0xD00DFEED and total == len(data) and version == 17, "Invalid FDT header")
    require(40 <= start < start + block_size <= total, "Invalid FDT structure bounds")
    require(40 <= strings < strings + string_size <= total, "Invalid FDT string bounds")
    result, stack, nodes, cursor = {}, [], set(), start
    end = start + block_size
    while cursor + 4 <= end:
        token = struct.unpack_from(">I", data, cursor)[0]
        cursor += 4
        if token == 1:
            terminator = data.find(b"\0", cursor, end)
            require(terminator >= 0, "Unterminated node")
            stack.append(data[cursor:terminator].decode("ascii"))
            path = "/".join(stack) or "/"
            require(path not in nodes, "Duplicate FDT node")
            nodes.add(path)
            cursor = (terminator + 4) & ~3
        elif token == 2:
            require(bool(stack), "Unbalanced FDT node")
            stack.pop()
        elif token == 3:
            require(bool(stack) and cursor + 8 <= end, "Invalid FDT property")
            size, name = struct.unpack_from(">II", data, cursor)
            cursor += 8
            require(cursor + size <= end and name < string_size, "Invalid FDT property bounds")
            terminator = data.find(b"\0", strings + name, strings + string_size)
            require(terminator >= 0, "Unterminated property name")
            key = ("/".join(stack) or "/", data[strings + name:terminator].decode("ascii"))
            require(key not in result, "Duplicate FDT property")
            result[key] = data[cursor:cursor + size]
            cursor = (cursor + size + 3) & ~3
        elif token == 4:
            continue
        elif token == 9:
            require(not stack and cursor == end, "Invalid FDT end")
            return result
        else:
            raise ValueError("Unknown FDT token")
    raise ValueError("Missing FDT end")


def haptics_changes(properties):
    """Require the proven stock-to-mainline mismatch before releasing the pin."""
    panel_state = TLMM + "/panel-avdd-state"
    bus_state = TLMM + "/qup-i2c11-default-state"
    tlmm = properties.get((TLMM, "phandle"))
    panel = properties.get((panel_state, "phandle"))
    bus = properties.get((bus_state, "phandle"))
    require(all(x is not None and len(x) == 4 for x in (tlmm, panel, bus)),
            "Missing expected pinctrl handles")
    expected = {
        (PANEL, "compatible"): b"regulator-fixed\0",
        (PANEL, "gpio"): tlmm + struct.pack(">II", 61, 0),
        (PANEL, "pinctrl-0"): panel,
        (PANEL, "pinctrl-names"): b"default\0",
        (PANEL, "regulator-min-microvolt"): struct.pack(">I", 5500000),
        (PANEL, "regulator-max-microvolt"): struct.pack(">I", 5500000),
        (PANEL, "regulator-boot-on"): b"",
        (panel_state, "pins"): b"gpio61\0",
        (HAPTICS_BUS, "status"): b"disabled\0",
        (HAPTICS_BUS, "pinctrl-names"): b"default\0",
        (HAPTICS_BUS, "pinctrl-0"): bus,
        (bus_state, "pins"): b"gpio60\0gpio61\0",
        (bus_state, "function"): b"qup11\0",
        (bus_state, "drive-strength"): struct.pack(">I", 2),
        (bus_state, "bias-disable"): b"",
    }
    require(all(properties.get(key) == value for key, value in expected.items()),
            "Unexpected panel or haptics pin configuration")
    require((PANEL, "gpios") not in properties, "Unexpected alternate panel GPIO")
    consumers = set()
    for (node, name), value in properties.items():
        if name.startswith("pinctrl-") and name[8:].isdigit():
            require(len(value) % 4 == 0, "Malformed pinctrl reference")
            if panel in [value[i:i + 4] for i in range(0, len(value), 4)]:
                consumers.add((node, name))
    require(consumers == {(PANEL, "pinctrl-0")}, "Another consumer owns the panel pin state")
    return {(PANEL, name) for name in ("gpio", "pinctrl-0", "pinctrl-names")}


def prepare(image, scratch, include_haptics=False):
    header, parts = parse_boot(image)
    old = fdt_properties(parts[-1])
    require(b"oneplus,instantnoodle" in old.get(("/", "compatible"), b"").split(b"\0"),
            "Expected exact OnePlus 8 compatible")
    for bus in BUSES:
        require(old.get((bus, "status")) == b"disabled\0", "Input bus is not disabled")
    removed = haptics_changes(old) if include_haptics else set()
    buses = (*BUSES, HAPTICS_BUS) if include_haptics else BUSES
    dtb = scratch / "input-buses.dtb"
    with dtb.open("xb") as stream:
        stream.write(parts[-1])
    for node, name in sorted(removed):
        subprocess.run(["fdtput", "-d", str(dtb), node, name], check=True)
    for bus in buses:
        subprocess.run(["fdtput", "-t", "s", str(dtb), bus, "status", "okay"], check=True)
    new_dtb = dtb.read_bytes()
    new = fdt_properties(new_dtb)
    changed = {key for key in old.keys() | new.keys() if old.get(key) != new.get(key)}
    require(changed == {(bus, "status") for bus in buses} | removed,
            "Unexpected device-tree changes")
    require(not any(key in new for key in removed), "Panel pin claim was not removed")
    for bus in buses:
        require(new[(bus, "status")] == b"okay\0", "Bus enable did not persist")
    parts[-1] = new_dtb
    output_header = bytearray(header)
    struct.pack_into("<I", output_header, 1648, len(new_dtb))
    output_header[576:608] = boot_id(parts)
    output = bytes(output_header) + b"".join(data + bytes(-len(data) % 4096) for data in parts)
    require(len(output) <= PARTITION_SIZE, "Candidate exceeds boot partition")
    require(parse_boot(output)[1] == parts, "Repacked image verification failed")
    return output, {
        "changed_properties": sorted(node + "/" + name for node, name in changed),
        "haptics_bus_enabled": include_haptics,
        "original_image_sha256": sha(image),
        "original_partition_sha256": sha(image + bytes(PARTITION_SIZE - len(image))),
        "candidate_image_sha256": sha(output),
        "candidate_partition_sha256": sha(output + bytes(PARTITION_SIZE - len(output))),
        "candidate_bytes": len(output),
        "kernel_sha256": sha(parts[0]),
        "initrd_sha256": sha(parts[1]),
        "header_changes": ["id", "dtb_size"],
        "kernel_and_initrd_preserved": True,
        "target_mutations": False,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--expected-partition-sha256", required=True)
    parser.add_argument("--include-haptics", action="store_true",
                        help="Release the stock-proven panel GPIO conflict and enable I2C11")
    args = parser.parse_args()
    image = args.image.read_bytes()
    require(len(image) <= PARTITION_SIZE, "Input exceeds boot partition")
    require(sha(image + bytes(PARTITION_SIZE - len(image))) == args.expected_partition_sha256,
            "Normal image does not match the expected partition digest")
    with tempfile.TemporaryDirectory(prefix="oneplus8-input-", dir=os.environ.get("TMPDIR", "/dev/shm")) as directory:
        output, report = prepare(image, Path(directory), include_haptics=args.include_haptics)
    with args.output.open("xb") as stream:
        stream.write(output)
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
