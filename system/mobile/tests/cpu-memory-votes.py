"""Compile the real CPU path properties and execute production RPMh aggregation.

The small DT fixture supplies providers only; all eight interconnect properties
and binding constants come from the kernel source. This proves the DT/aggregator
boundary, not firmware acceptance, clock residency, or physical power savings.
"""
import os
from pathlib import Path
import re
import resource
import subprocess
import sys
import tempfile


def capture(*args):
    return subprocess.check_output(args, text=True).strip()


def function(source, name):
    m = re.search(r"^int " + name + r"\(", source, re.M)
    if not m:
        raise ValueError("missing production function: " + name)
    return source[m.start():source.index("\n}", m.start()) + 2]


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    root = Path(sys.argv[1])
    source = (root / "arch/arm64/boot/dts/qcom/sm8250.dtsi").read_text()
    properties = []
    for cpu in range(8):
        node = re.search(r"cpu" + str(cpu) + r": cpu@[0-9a-f]+ \{(.*?)\n\t\t\};", source, re.S)
        assert node, "CPU node missing"
        prop = re.search(r"interconnects\s*=\s*(.*?);", node[1], re.S)
        assert prop, "CPU interconnects missing"
        properties.append("cpu" + str(cpu) + " { interconnects = " + prop[1] + "; };")
    dts = """/dts-v1/;
#include <dt-bindings/interconnect/qcom,icc.h>
#include <dt-bindings/interconnect/qcom,sm8250.h>
#include <dt-bindings/interconnect/qcom,osm-l3.h>
/ {
 gem_noc: gem-noc { #interconnect-cells = <2>; };
 mc_virt: mc-virt { #interconnect-cells = <2>; };
 epss_l3: epss-l3 { #interconnect-cells = <1>; };
 reference { interconnects =
  <&gem_noc MASTER_AMPSS_M0 QCOM_ICC_TAG_ACTIVE_ONLY
   &mc_virt SLAVE_EBI_CH0 QCOM_ICC_TAG_ACTIVE_ONLY>,
  <&epss_l3 MASTER_OSM_L3_APPS &epss_l3 SLAVE_OSM_L3>; };
""" + "\n".join(properties) + "\n};\n"
    cc = os.environ.get("CC", "cc")
    dtc = os.environ.get("DTC", "dtc")
    fdtget = os.environ.get("FDTGET", "fdtget")
    aggregator = function((root / "drivers/interconnect/qcom/icc-rpmh.c").read_text(), "qcom_icc_aggregate")
    fixture = Path(__file__).with_suffix(".c").read_text().replace("/* PRODUCTION AGGREGATOR */", aggregator)
    with tempfile.TemporaryDirectory(prefix="cpu-memory-votes-") as tmp:
        tmp = Path(tmp)
        (tmp / "test.dts").write_text(dts)
        subprocess.run([cc, "-E", "-P", "-nostdinc", "-undef", "-D__DTS__", "-x", "assembler-with-cpp",
                        "-I" + str(root / "include"), str(tmp / "test.dts"), "-o", str(tmp / "test.pp")], check=True)
        subprocess.run([dtc, "-I", "dts", "-O", "dtb", "-o", str(tmp / "test.dtb"), str(tmp / "test.pp")], check=True)
        def cells(node, prop):
            return [int(v) for v in capture(fdtget, "-t", "u", str(tmp / "test.dtb"), node, prop).split()]
        expected = cells("/reference", "interconnects")
        (tmp / "test.c").write_text(fixture)
        subprocess.run([cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-I" + str(root / "include"),
                        str(tmp / "test.c"), "-o", str(tmp / "test")], check=True)
        for cpu in range(8):
            values = cells("/cpu" + str(cpu), "interconnects")
            assert len(values) == 10, "CPU path count changed"
            # of_icc_get_by_index applies a tag only when both nonzero endpoint tags agree.
            tag = values[2] if values[2] and values[2] == values[5] else 0
            p = subprocess.run([str(tmp / "test"), str(tag)], capture_output=True, text=True, timeout=5)
            if p.returncode:
                raise SystemExit("cpu" + str(cpu) + ": " + p.stderr.strip())
            assert values == expected, "CPU endpoint, tag, or L3 path changed"
            print("cpu" + str(cpu) + ": " + p.stdout.strip())
    print("PASS: eight compiled CPU paths; production aggregation and L3 path preservation")


if __name__ == "__main__":
    main()
