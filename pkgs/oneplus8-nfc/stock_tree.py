"""Compare NFC wiring in a merged IN2017 OxygenOS 13.1 device tree offline."""

import argparse
import struct
from pathlib import Path

from preflight import cells, enabled, phandles, rpmh_references
from prepare import fdt_properties, require, sha
from stock_overlay import PROJECTS

MAX_SIZE = 8 * 1024 * 1024
RPMH = "/soc/rsc@18200000/qcom,rpmhclk"
XO = "/soc/clocks/xo-board"
TLMM = "/soc/pinctrl@f000000"
BUS = "/soc/i2c@984000"
NQ = BUS + "/nq@28"
# OnePlus 1d2678a3548f kona_rpmh_clocks. Slots 10 and 11 are empty.
KONA_CLOCKS = set(range(10)) | set(range(12, 18))
BB3 = {6, 7}
CLKD4 = {16, 17}
REVISIONS = {0x20001: "v2.1", 0x20000: "v2", 0x10000: "v1"}


def check_states(tree, owners):
    groups = {
        "int": b"gpio111\0",
        "enable": b"gpio83\0gpio110\0",
        "clk_req": b"gpio7\0",
    }
    handles = set()
    for index, state in enumerate(("active", "suspend")):
        refs = cells(tree.get((NQ, f"pinctrl-{index}"), b""))
        handles.update(refs)
        require(len(refs) == len(groups), "Incomplete NFC pin state")
        for handle, (group, pins) in zip(refs, groups.items()):
            path = f"{TLMM}/nfc/nfc_{group}_{state}"
            require(
                owners.get(handle) == path and enabled(tree, path),
                "Wrong NFC pin group",
            )
            bias = (
                "bias-pull-up"
                if state == "active" or group == "int"
                else "bias-disable"
            )
            props = {
                (node, key): value
                for (node, key), value in tree.items()
                if node.startswith(path + "/") or (node == path and key != "phandle")
            }
            require(
                props
                == {
                    (path + "/mux", "pins"): pins,
                    (path + "/mux", "function"): b"gpio\0",
                    (path + "/config", "pins"): pins,
                    (path + "/config", "drive-strength"): struct.pack(">I", 2),
                    (path + "/config", bias): b"",
                },
                f"Unexpected pin settings on {path}",
            )
    for (node, key), value in tree.items():
        if (
            node != NQ
            and key.startswith("pinctrl-")
            and key[8:].isdigit()
            and enabled(tree, node)
        ):
            require(
                handles.isdisjoint(cells(value)), "Another consumer of an NFC pin group"
            )


def check_ldoa12(tree):
    bank = "/soc/rsc@18200000/rpmh-regulator-ldoa12"
    rail = bank + "/regulator-pm8150-l12"
    sensor = "/soc/qcom,cpufreq-hw/qcom,limits-dcvs"
    expected = {
        (bank, "compatible"): b"qcom,rpmh-vrm-regulator\0",
        (bank, "qcom,resource-name"): b"ldoa12\0",
        (bank, "qcom,regulator-type"): b"pmic5-ldo\0",
        (sensor, "compatible"): b"qcom,msm-hw-limits\0",
        (sensor, "isens-vref-1p8-settings"): struct.pack(
            ">III", 1800000, 1800000, 20000
        ),
        (rail + "-so", "qcom,init-enable"): struct.pack(">I", 0),
    }
    users = {
        (sensor, "isens_vref_1p8-supply"): rail + "-ao",
        ("/soc/hsphy@88e3000", "vdda18-supply"): rail,
        ("/soc/hsphy@88e4000", "vdda18-supply"): rail,
    }
    handles = {}
    for suffix, mask in (("", 3), ("-ao", 1), ("-so", 2)):
        node = rail + suffix
        handle = tree.get((node, "phandle"))
        if handle is not None:
            handles[handle] = node
        name = "pm8150_l12" + suffix.replace("-", "_")
        expected[node, "regulator-name"] = name.encode("ascii") + b"\0"
        expected[node, "qcom,set"] = struct.pack(">I", mask)
        for limit in ("min", "max"):
            expected[node, f"regulator-{limit}-microvolt"] = struct.pack(">I", 1800000)
        if suffix != "-so":
            require(
                (node, "qcom,init-enable") not in tree, "Unexpected L12A initial enable"
            )
        for flag in ("regulator-always-on", "regulator-boot-on"):
            require((node, flag) not in tree, "Unexpected L12A enable constraint")
    for (node, key), value in expected.items():
        require(
            enabled(tree, node) and tree.get((node, key)) == value,
            f"Unexpected {key} on {node}",
        )
    actual = {}
    for (node, key), value in tree.items():
        if key.endswith("-supply") and value and enabled(tree, node):
            require(len(value) == 4, "Malformed stock regulator reference")
            if value in handles:
                actual[node, key] = handles[value]
    require(actual == users, "Unexpected L12A supply references")


def check_tree(tree, project):
    def expect(node, key, value):
        require(tree.get((node, key)) == value, f"Unexpected {key} on {node}")

    def word(node, key, value):
        expect(node, key, struct.pack(">I", value))

    require(project in PROJECTS, "Unsupported project")
    expect("/", "compatible", b"qcom,kona\0")
    word("/", "oplus,dtsi_no", project)
    soc = cells(tree.get(("/", "qcom,msm-id"), b""))
    require(len(soc) == 2 and soc[0] == 356 and soc[1] in REVISIONS, "Unexpected SoC")
    revision = REVISIONS[soc[1]]
    expect(
        "/",
        "model",
        f"Qualcomm Technologies, Inc. kona {revision} SoC {project}\0".encode(),
    )
    owners = phandles(tree)
    check_ldoa12(tree)
    for node in (TLMM, XO, RPMH):
        require(
            (node, "phandle") in tree and enabled(tree, node),
            f"Missing or disabled {node}",
        )
    expect(XO, "compatible", b"fixed-clock\0")
    word(XO, "#clock-cells", 0)
    word(XO, "clock-frequency", 38400000)
    expect(XO, "clock-output-names", b"xo_board\0")
    expect(RPMH, "compatible", b"qcom,kona-rpmh-clk\0")
    word(RPMH, "#clock-cells", 1)
    expect(TLMM, "compatible", b"qcom,kona-pinctrl\0")
    word(TLMM, "#gpio-cells", 2)
    word(TLMM, "#interrupt-cells", 2)
    require(enabled(tree, NQ), "Disabled NFC client or parent")
    expect(BUS, "compatible", b"qcom,i2c-geni\0")
    expect(BUS, "reg", struct.pack(">II", 0x984000, 0x4000))
    word(BUS, "#address-cells", 1)
    word(BUS, "#size-cells", 0)
    expect(BUS, "pinctrl-names", b"default\0sleep\0")
    word(BUS, "qcom,clk-freq-out", 400000)
    expect(NQ, "compatible", b"qcom,nq-nci\0")
    word(NQ, "reg", 0x28)
    expect(NQ, "pinctrl-names", b"nfc_active\0nfc_suspend\0")
    tlmm = tree[TLMM, "phandle"]
    expect(NQ, "interrupt-parent", tlmm)
    expect(NQ, "interrupts", struct.pack(">II", 111, 0))
    expect(NQ, "interrupt-names", b"nfc_irq\0")
    for signal, pin in {"irq": 111, "ven": 83, "firm": 110, "clkreq": 7}.items():
        expect(NQ, "qcom,nq-" + signal, tlmm + struct.pack(">II", pin, 0))
    # Extra clock, supply, power control or state properties change the baseline.
    expected = {
        "compatible",
        "reg",
        "interrupt-parent",
        "interrupts",
        "interrupt-names",
        "pinctrl-names",
        "pinctrl-0",
        "pinctrl-1",
        "qcom,nq-irq",
        "qcom,nq-ven",
        "qcom,nq-firm",
        "qcom,nq-clkreq",
    }
    require(
        {key for node, key in tree if node == NQ} == expected, "Changed NFC properties"
    )
    check_states(tree, owners)
    refs = list(rpmh_references(tree, owners, RPMH, KONA_CLOCKS))
    for node, key, index in refs:
        require(
            index not in BB3 | CLKD4, f"Stock clock {index} referenced by {node} {key}"
        )
    # Positive control for phandle resolution and the vendor index space.
    require(
        [(node, key, index) for node, key, index in refs if index in (4, 5)]
        == [("/soc/qcom,dsi-display-primary", "clocks", 4)],
        "Unexpected stock BB2 display reference",
    )
    return revision, len(refs)


def check_merged(data, expected_sha256, project):
    require(len(data) <= MAX_SIZE, "Merged tree too large")
    require(sha(data) == expected_sha256, "Merged tree digest mismatch")
    return check_tree(fdt_properties(data), project)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    parser.add_argument(
        "--sha256", required=True, help="Trusted SHA-256 of the merged DTB"
    )
    parser.add_argument("--project", type=int, required=True, choices=PROJECTS)
    args = parser.parse_args()
    try:
        require(args.tree.is_file(), "Expected a regular merged DTB file")
        with args.tree.open("rb") as stream:
            revision, count = check_merged(
                stream.read(MAX_SIZE + 1), args.sha256, args.project
            )
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(
        f"project={args.project} kona={revision} rpmh_references={count} "
        "display_bb2=1 bb3=0 clkd4=0. Static declarations only."
    )
