"""Read-only PM8150 diagnostics for the verified OnePlus 8 Linux 7.3.7 layout.

No module loading or NFC traffic. A separate operator controls any BB3 vote.
"""

import json
import os
import re
import sys
from pathlib import Path
from time import monotonic_ns, sleep

SPMI = Path("/sys/bus/spmi/devices/0-00")
REGMAP = Path("/sys/kernel/debug/regmap/0-00")
SUPPLY_MAP = Path("/sys/kernel/debug/regmap/0-01")
CLOCKS = Path("/sys/kernel/debug/clk")
BB3_FLAGS = (0x5346, 0x5308)  # Software enable, settled
BB3_REVISION2 = 0x5301
BB3_PC_EN = 0x534A
IDENTITY = {
    0x0104: 0x51,
    0x0105: 0x1E,
    0x5104: 6,
    0x5105: 8,
    0x5204: 6,
    0x5205: 8,
    0x5304: 6,
    0x5305: 8,
    0x5404: 6,
    0x5405: 9,
}
GPIO3 = (0xC204, 0xC205, 0xC246, 0xC240, 0xC244)


def check(condition, reason):
    if not condition:
        raise ValueError(reason)


def check_layout():
    # debugfs text offsets are kernel and regmap specific.
    node = SPMI / "of_node"
    gpio = node / "gpio@c000"
    check(os.uname().release == "7.3.7", "Unverified kernel")
    check(
        Path("/sys/firmware/devicetree/base/compatible").read_bytes()
        == b"oneplus,instantnoodle\0qcom,kona\0qcom,sm8250\0",
        "Unexpected board",
    )
    check(
        str(SPMI.resolve(strict=True))
        == "/sys/devices/platform/soc@0/c440000.spmi/spmi-0/0-00"
        and str((SPMI / "driver").resolve(strict=True))
        == "/sys/bus/spmi/drivers/pmic-spmi"
        and str(node.resolve(strict=True))
        == "/sys/firmware/devicetree/base/soc@0/spmi@c440000/pmic@0"
        and (node / "compatible").read_bytes() == b"qcom,pm8150\0qcom,spmi-pmic\0"
        and (node / "reg").read_bytes() == bytes(8)
        and (gpio / "compatible").read_bytes() == b"qcom,pm8150-gpio\0qcom,spmi-gpio\0"
        and (gpio / "reg").read_bytes() == bytes.fromhex("0000c000"),
        "Unexpected PM8150 or GPIO provider",
    )
    check(
        (REGMAP / "name").read_bytes() == b"pmic-spmi\n"
        and (REGMAP / "range").read_bytes() == b"0-ffff\n",
        "Unexpected regmap layout",
    )


def read_register(fd, addr):
    check(
        addr in IDENTITY
        or addr in BB3_FLAGS
        or addr in (BB3_REVISION2, BB3_PC_EN)
        or addr in GPIO3,
        "Unknown register",
    )
    return _record(fd, addr)


def _record(fd, addr):
    # One complete "aaaa: vv\n" line. Never retry with a wider read.
    raw = os.pread(fd, 9, 9 * addr)
    check(
        re.fullmatch(rb"[0-9a-f]{4}: [0-9a-f]{2}\n", raw) and int(raw[:4], 16) == addr,
        f"Unavailable or misaligned register {addr:04x}",
    )
    return int(raw[6:8], 16)


def identify(fd):
    for addr, expected in IDENTITY.items():
        check(read_register(fd, addr) == expected, f"Unexpected identity at {addr:04x}")


def gpio3_mode(fd):
    # Physical pin 3 is offset 2. Only decode the verified LV layout.
    check(read_register(fd, 0xC204) == 0x10, "Unexpected GPIO block")
    check(read_register(fd, 0xC205) == 0x10, "Unexpected GPIO subtype")
    return {
        "enabled": read_register(fd, 0xC246) >> 7,
        "direction": read_register(fd, 0xC240) & 3,
        "source": read_register(fd, 0xC244) & 15,
    }


def active():
    check(
        (CLOCKS / "ln_bb_clk3/clk_enable_count").read_bytes() == b"0\n",
        "Regular clock in use",
    )
    raw = (CLOCKS / "ln_bb_clk3_ao/clk_enable_count").read_bytes()
    check(raw in (b"0\n", b"1\n"), "Unexpected active-only count")
    return raw == b"1\n"


def bb3_control(fd):
    # Match the OnePlus PmicDxe clock status path. Before revision 4 the
    # control bit shares EN_CTL with the software vote. Only on newer blocks
    # is it in PC_EN_CTL. This is a setting, not a signal measurement.
    def read_idle():
        check(not active(), "Clock in use")
        revision = read_register(fd, BB3_REVISION2)
        enable, status = (read_register(fd, addr) for addr in BB3_FLAGS)
        check((enable | status) & 0x80 == 0, "BB3 is not idle")
        control = read_register(fd, BB3_PC_EN) if revision >= 4 else enable
        return {"revision2": revision, "pin_control": control & 1}

    start = monotonic_ns()
    result = read_idle()
    check(read_idle() == result, "BB3 control changed")
    check(not active(), "Clock in use")
    check(monotonic_ns() - start < 20_000_000, "Slow control sample")
    return result


def wait_for(expected):
    deadline = monotonic_ns() + 1_500_000_000
    while True:
        state = active()
        check(monotonic_ns() < deadline, "Missed clock transition")
        if state == expected:
            return
        sleep(0.001)


def sample(fd, phase, expected, *, private=False):
    # The private RPMh request leaves both common clock counts at zero.
    counted = False if private else expected
    start = monotonic_ns()
    check(active() == counted, "Outside vote window")
    enable, settled = (read_register(fd, a) >> 7 for a in BB3_FLAGS)
    check(active() == counted, "Vote changed during sample")
    elapsed = monotonic_ns() - start
    check(elapsed < 20_000_000, "Slow status sample")
    check(enable == settled == expected, f"Unexpected BB3 flags during {phase}")
    return {"phase": phase, "enable": enable, "settled": settled, "us": elapsed // 1000}


def observe(fd, ready, measure=sample):
    samples = [measure(fd, "idle", False)]
    ready()
    wait_for(True)
    sleep(0.010)
    samples.append(measure(fd, "requested", True))
    sleep(0.030)
    samples.append(measure(fd, "held", True))
    wait_for(False)
    sleep(0.050)
    samples.append(measure(fd, "released", False))
    sleep(0.150)
    samples.append(measure(fd, "idle-again", False))
    return samples


def check_supply_layout():
    device = Path("/sys/bus/spmi/devices/0-01")
    node = device / "of_node"
    check(
        str(device.resolve(strict=True))
        == "/sys/devices/platform/soc@0/c440000.spmi/spmi-0/0-01"
        and str((device / "driver").resolve(strict=True))
        == "/sys/bus/spmi/drivers/pmic-spmi"
        and str(node.resolve(strict=True))
        == "/sys/firmware/devicetree/base/soc@0/spmi@c440000/pmic@1"
        and (node / "compatible").read_bytes() == b"qcom,pm8150\0qcom,spmi-pmic\0"
        and (node / "reg").read_bytes() == bytes.fromhex("0000000100000000")
        and (SUPPLY_MAP / "name").read_bytes() == b"pmic-spmi\n"
        and (SUPPLY_MAP / "range").read_bytes() == b"0-ffff\n",
        "Unexpected L12A regulator map",
    )


def l12a(clock_fd, expected=False, *, private=False):
    # SID 1 is the regulator bank. No clock addresses on this descriptor.
    check_supply_layout()
    start = monotonic_ns()
    sample(clock_fd, "before", expected, private=private)
    fd = os.open(SUPPLY_MAP / "registers", os.O_RDONLY | os.O_CLOEXEC)
    try:
        check(_record(fd, 0x4B04) == 4, "Expected LDO")
        check(_record(fd, 0x4B05) == 0x72, "Expected LV_P300_510")

        def flags():
            return {
                "software_enable": _record(fd, 0x4B46) >> 7,
                "follow_hwen": _record(fd, 0x4B47),
                "ready": _record(fd, 0x4B08) >> 7,
            }

        result = flags()
        check(flags() == result, "L12A flags changed")
    finally:
        os.close(fd)
    sample(clock_fd, "after", expected, private=private)
    check(monotonic_ns() - start < 20_000_000, "Slow L12A sample")
    check_supply_layout()
    return result


USB_PHY = Path("/sys/devices/platform/soc@0/88e3000.phy")
CONSUMER = Path("/sys/devices/op8-nfc-supply")
RELEASE = Path("/sys/devices/op8-nfc-release")


def find_l12a():
    links = list(Path("/sys/class/regulator").glob("regulator.*/88e3000.phy-vdda18"))
    check(len(links) == 1, "Expected one USB supply link")
    return links[0].parent


def check_users(expected, *, private=False, ldo=None):
    consumer, other = (RELEASE, CONSUMER) if private else (CONSUMER, RELEASE)
    if ldo is None:
        ldo = find_l12a()
    check((ldo / "name").read_bytes() == b"vreg_l12a_1p8\n", "Unexpected USB supply")
    check(
        (ldo / "num_users").read_bytes() == (b"2\n" if expected else b"1\n"),
        "Unexpected L12A user count",
    )
    check(
        (ldo / "88e3000.phy-vdda18").resolve(strict=True) == USB_PHY,
        "Lost USB supply link",
    )
    check(
        not os.path.lexists(other)
        and not os.path.lexists(ldo / f"{other.name}-vdda18"),
        "Unexpected second diagnostic consumer",
    )
    own = ldo / f"{consumer.name}-vdda18"
    if expected:
        check(
            own.is_symlink() and own.resolve(strict=True) == consumer,
            "Missing diagnostic link",
        )
    else:
        check(
            not os.path.lexists(own) and not os.path.lexists(consumer),
            "Diagnostic consumer still present",
        )


def supply_sample(fd, phase, expected):
    check_users(expected)
    result = sample(fd, phase, expected)
    flags = l12a(fd, expected)
    check(
        flags == {"software_enable": 1, "ready": 1, "follow_hwen": 128},
        "L12A not ready or pin settings changed",
    )
    check_users(expected)
    return result | {"l12a": flags, "users": 2 if expected else 1}


def wait_release_flags(fd, expected):
    # These reads only find a candidate window. Validate both flags again
    # around each supply reading and compare timestamps with a stopped trace.
    deadline = monotonic_ns() + 1_500_000_000
    while True:
        flags = tuple(read_register(fd, addr) >> 7 for addr in BB3_FLAGS)
        check(monotonic_ns() < deadline, "Missed BB3 transition")
        if flags == (expected, expected):
            return
        sleep(0.001)


def release_sample(fd, phase, expected, *, ldo=None):
    start = monotonic_ns()
    check_users(expected, private=True, ldo=ldo)
    flags = l12a(fd, expected, private=True)
    check(
        flags == {"software_enable": 1, "ready": 1, "follow_hwen": 128},
        "L12A not ready or pin settings changed",
    )
    check_users(expected, private=True, ldo=ldo)
    result = sample(fd, phase, expected, private=True)
    end = monotonic_ns()
    check(0 < end - start < 20_000_000, f"Slow release sample elapsed_ns={end - start}")
    return {
        "phase": phase,
        "enable": result["enable"],
        "settled": result["settled"],
        "users": 2 if expected else 1,
        "l12a": flags,
        "start_ns": start,
        "end_ns": end,
    }


def observe_release(fd, ready):
    check(
        bb3_control(fd) == {"revision2": 5, "pin_control": 0}, "Unexpected BB3 control"
    )
    # Discover the unique regulator at the boundaries. Each timed sample
    # still reopens the selected files and checks both live links twice.
    ldo = find_l12a()
    rows = []

    def measure(phase, expected):
        try:
            rows.append(release_sample(fd, phase, expected, ldo=ldo))
        except (ValueError, OSError) as error:
            # Keep failure evidence off stdout and out of the five-row result.
            raise ValueError(f"{phase} {error} partial={json.dumps(rows)}") from error

    measure("idle", False)
    ready()
    wait_release_flags(fd, True)
    sleep(0.010)
    measure("requested", True)
    sleep(0.030)
    measure("held", True)
    wait_release_flags(fd, False)
    sleep(0.050)
    measure("released", False)
    sleep(0.150)
    measure("idle-again", False)
    check(find_l12a() == ldo, "L12A link changed")
    return rows


def run(mode):
    check_layout()
    fd = os.open(REGMAP / "registers", os.O_RDONLY | os.O_CLOEXEC)
    try:
        identify(fd)
        if mode == "gpio3":
            result = gpio3_mode(fd)
        elif mode == "l12a":
            result = l12a(fd)
        elif mode == "bb3-control":
            result = bb3_control(fd)
        elif mode == "observe-release":
            result = observe_release(fd, lambda: print("ready", flush=True))
        elif mode == "observe-supply":
            result = observe(fd, lambda: print("ready", flush=True), supply_sample)
        elif mode == "observe-bb3":
            result = observe(fd, lambda: print("ready", flush=True))
        elif mode == "idle":
            result = sample(fd, "idle", False)
        else:
            raise ValueError("Unknown mode")
    finally:
        os.close(fd)
    check_layout()
    return result


if __name__ == "__main__":
    if sys.argv[1:] not in (
        ["idle"],
        ["l12a"],
        ["gpio3"],
        ["bb3-control"],
        ["observe-bb3"],
        ["observe-supply"],
        ["observe-release"],
    ):
        sys.exit(
            "Expected idle, l12a, gpio3, bb3-control, observe-bb3, observe-supply or observe-release"
        )
    try:
        print(json.dumps(run(sys.argv[1])))
    except (OSError, ValueError) as error:
        sys.exit(str(error))
