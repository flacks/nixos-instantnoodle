"""Check BB3's shared parent in a saved IN2017 host AOP ELF and command database."""

import argparse
import re
import struct
from collections import Counter
from pathlib import Path

from prepare import require, sha

# Absolute literals and record layouts below are specific to AOP.HO.2.0-00194.
ELF_SHA256 = "af5b0bba4b72da7f3a3e15feaf9a3c9ac50a411504bd7f1dd045f7745ba63be9"
ELF_SIZE = 203372
MAX_DB = 64 * 1024
# AOP-local address, file offset and file-backed size. TCM uses local pointers.
REGIONS = (
    (0, 0x3000, 0x14F08),
    (0x80810000, 0x2BF38, 0x1384),
    (0x80818000, 0x2D2BC, 0x47B0),
)
CHILDREN = {1: "lnbclka1", 2: "lnbclka2", 3: "lnbclka3", 4: "rfclka1", 6: "rfclka3"}


def check_tables(image):
    require(len(image) == ELF_SIZE, "Incorrect AOP size")

    def read(address, size):
        for base, offset, length in REGIONS:
            if 0 < address and base <= address <= base + length - size:
                start = offset + address - base
                return image[start : start + size]
        raise ValueError("Unmapped AOP clock reference")

    def word(address):
        require(address % 4 == 0, "Unaligned word")
        return struct.unpack("<I", read(address, 4))[0]

    def tables(chip):
        # Selector 0x148f4, properties 0x11, 0x12 and 0x13 respectively.
        return tuple(
            word(word(literal) + 4 * chip) for literal in (0x14984, 0x14980, 0x1497C)
        )

    def label(ptr, expected):
        value = expected.encode("ascii") + b"\0"
        require(read(ptr, len(value)) == value, "Wrong clock name")

    def clock(tables, slot, expected, active=True):
        config, names, deps = tables
        # Zero-based 12-byte configuration, one-based names and dependencies.
        flags = word(config + 12 * (slot - 1))
        require(flags & 0x3F == int(active), "Unexpected clock configuration")
        name = names + slot * 8
        label(word(name), expected)
        alias = word(name + 4)
        if expected == "lnbclka1":
            label(alias, "vrm.xob")
        else:
            require(alias == 0, "Unexpected alias")
        return name, struct.unpack("<4I", read(deps + slot * 16, 16))

    a, d = tables(0), tables(3)
    parent, (up, children, count, extra) = clock(d, 7, "rfclkd4")
    require(up == extra == 0 and count == len(CHILDREN), "Invalid parent record")
    for i, (slot, expected) in enumerate(CHILDREN.items()):
        name, dep = clock(a, slot, expected)
        require(dep == (parent, 0, 0, 0), "Wrong child dependency")
        require(word(children + 4 * i) == name, "Wrong reverse dependency")
    # The disabled A5 row must not shift the last child. D6 is not the parent.
    for row in (clock(a, 5, "rfclka2", False), clock(d, 6, "rfclkd3")):
        require(not any(row[1]), "Unexpected adjacent dependency")


def check_vrm(data):
    """Match by name and address so duplicate entries cannot mask a conflict."""
    lines = data.decode("ascii").splitlines()
    header = "Slave VRM (v1.0)"
    require(
        lines[:1] == ["Command DB DUMP"]
        and sum(row.startswith("Slave VRM") for row in lines) == 1
        and header in lines,
        "Wrong VRM section",
    )
    start = lines.index(header) + 1
    require(lines[start : start + 1] == ["-" * 25], "Invalid VRM header")
    expected = Counter(
        (0x42700 + 0x100 * i, name) for i, name in enumerate(CHILDREN.values())
    )
    expected.update(
        [
            (0x42700, "vrm.xob"),
            (0x40600, "rfclkd4"),
            (0x40600, "rfclkd4"),
            (0x43300, "rfclkd3"),
        ]
    )
    names = {name for _, name in expected} | {"rfclka2"}
    addresses = {address for address, _ in expected}
    found = Counter()
    for line in lines[start + 1 :]:
        match = re.fullmatch(
            r"(0x4[0-9a-f]{2}00): ([a-z0-9.]+) \[(0[01]) 00 00 00\]", line
        )
        require(match is not None, "Malformed VRM row")
        address = int(match[1], 16)
        name = match[2]
        if address in addresses or name in names:
            require(match[3] == "01", "Wrong resource type")
            found[address, name] += 1
    require(found == expected, "Unexpected VRM clock mapping")


def check(image, db):
    require(sha(image) == ELF_SHA256, "Unreviewed host AOP image")
    check_tables(image)
    check_vrm(db)


def saved(path, limit):
    require(path.is_file(), "Expected a saved regular file")
    with path.open("rb") as stream:
        data = stream.read(limit + 1)
    require(len(data) <= limit, "Oversized input")
    return data


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("cmd_db", type=Path)
    args = parser.parse_args()
    try:
        check(saved(args.elf, ELF_SIZE), saved(args.cmd_db, MAX_DB))
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print("lnbclka3=0x42900 parent=rfclkd4@0x40600 children=5. Static tables only.")
