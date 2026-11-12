"""Reuse Qcom register/resource peers to test actual init/deinit across sleep."""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile


def function(source, name):
    match = re.search(r"(?m)^static [^\n]+\b" + name + r"\(", source)
    if not match:
        return ""
    return source[match.start():source.index("\n}", match.end()) + 2]


root = Path(sys.argv[1])
source = (root / "drivers/pci/controller/dwc/pcie-qcom.c").read_text()
base = Path(__file__).with_name("qcom-pcie-wifi-root-d3.c").read_text()
prefix = base.split("/* ACTUAL FUNCTIONS */")[0]
prefix = prefix.replace("struct dw_pcie_rp { struct dw_pcie *pci; };",
                        "struct dw_pcie_host_ops { int unused; };\n"
                        "struct dw_pcie_ops { int unused; };\n"
                        "static const struct dw_pcie_host_ops qcom_pcie_wifi_dw_ops={0};\n"
                        "static const struct dw_pcie_ops dw_pcie_wifi_ops={0};\n"
                        "struct dw_pcie_rp { struct dw_pcie *pci; const struct dw_pcie_host_ops *ops; };")
prefix = prefix.replace("struct dw_pcie_rp pp; };",
                        "struct dw_pcie_rp pp; bool suspended; const struct dw_pcie_ops *ops; };")
prefix = prefix.replace("bool wifi_root_d3_test_active;", "bool wifi_root_d3_test_active,retained_phy_on,retained_core_on; void *parf;")
prefix = prefix.replace("static int reads,writes,", "static bool cold_property; static int post_error; static u32 phy_control;\nstatic int reads,writes,")
prefix = prefix.replace('assert(!strcmp(s,"oneplus,modem-fast-link-on"));return modem_property;',
                        'if (!strcmp(s,"oneplus,wifi-d3cold-test")) return cold_property;\n    assert(!strcmp(s,"oneplus,modem-fast-link-on"));return modem_property;')
prefix = prefix.replace("slot_cap=post_slot_cap;return 0;", "slot_cap=post_slot_cap;return post_error;")
prefix = re.sub(r"static void qcom_pcie_host_deinit\([^\n]+\n", "", prefix)
prefix += """
#define PARF_PHY_CTRL 0
#define PHY_TEST_PWR_DOWN 1U
static u32 readl(void *p) { (void)p;return phy_control; }
static void writel(u32 v,void *p) { (void)p;phy_control=v; }
"""
actual = "\n\n".join(function(source, name) for name in (
    "qcom_pcie_wifi_root_d3_test", "qcom_pcie_wifi_root_d3_prepare",
    "qcom_pcie_wifi_d3cold_test", "qcom_pcie_host_init", "qcom_pcie_host_deinit"))
reset = base[base.index("static void reset(void)"):base.index("static bool admitted(void)")]
reset = reset.replace("dev=(struct device){0};", "cold_property=true;post_error=0;phy_control=0;dev=(struct device){0};")
main = """
int main(void) {
    reset();assert(!qcom_pcie_host_init(&pci.pp));
    assert(create==1 && on==1 && !destroy);
    pci.suspended=true;
    qcom_pcie_host_deinit(&pci.pp);
    assert(off==1 && phy_off==1 && core_deinit==1);
    assert(phy_control & PHY_TEST_PWR_DOWN);
    assert(!qcom_pcie_host_init(&pci.pp));
    assert(create==1 && on==2 && !destroy);
    assert(pci.ops==&dw_pcie_wifi_ops && pci.pp.ops==&qcom_pcie_wifi_dw_ops);
    reset();assert(!qcom_pcie_host_init(&pci.pp));pci.suspended=true;
    qcom_pcie_host_deinit(&pci.pp);post_error=-EIO;
    assert(qcom_pcie_host_init(&pci.pp)==-EIO);
    assert(create==1 && !destroy && off==2 && phy_off==2 && core_deinit==2);
    reset();post_error=-EIO;
    assert(qcom_pcie_host_init(&pci.pp)==-EIO);
    assert(create==1 && destroy==1 && off==1 && phy_off==1 && core_deinit==1);
    reset();cold_property=false;
    assert(!qcom_pcie_host_init(&pci.pp));pci.suspended=true;
    qcom_pcie_host_deinit(&pci.pp);
    assert(!(phy_control & PHY_TEST_PWR_DOWN));
    assert(!qcom_pcie_host_init(&pci.pp) && create==2);
    puts("PASS: Qcom Wi-Fi power-control registration, PHY ordering and resume unwind");
}
"""
with tempfile.TemporaryDirectory(prefix="wifi-power-", dir=os.environ.get("NIX_BUILD_TOP")) as tmp:
    c, exe = Path(tmp)/"test.c", Path(tmp)/"test"
    c.write_text(prefix+actual+reset+main)
    # Shared root-admission peers include functions unused by this narrower slice.
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-function", "-Wno-unused-variable",
                    "-fsanitize=undefined", "-fno-sanitize-recover=all", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
