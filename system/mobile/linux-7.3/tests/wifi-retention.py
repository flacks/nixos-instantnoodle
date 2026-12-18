"""Compile the opt-in WoW changes with the prepared 7.3 suspend fixtures.

Usage: python3 wifi-retention.py PATCHED_SOURCE PREPARED_TESTS
The second path contains the C fixtures after applying wifi-suspend.patch.
These tests mock hardware operations. IRQ routing and firmware require a phone.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def functions(file, names):
    src = file.read_text()
    bodies = []
    for name in names.split():
        m = re.search(r"(?m)^(?:static )?(?:__maybe_unused )?(?:inline )?"
                      r"(?:int|bool|void) " + name + r"\([^;]*?\)\n\{", src)
        if not m:
            raise ValueError(f"{file}: missing {name}")
        bodies.append(src[m.start():src.index("\n}", m.end()) + 2])
    return "\n".join(bodies)


def insert(text, key, replacement):
    if text.count(key) != 1:
        raise ValueError(f"fixture mismatch at {key}")
    return text.replace(key, replacement)


def run(name, code):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / name
        source = path.with_suffix(".c")
        source.write_text(code)
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra",
                        "-Werror", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                        str(source), "-o", str(path)], check=True)
        subprocess.run([str(path)], timeout=10, check=True)


source, fixtures = map(Path, sys.argv[1:])
ath = source / "drivers/net/wireless/ath/ath11k"
common = """
static bool wake_enabled;
#define device_may_wakeup(d) ((void)(d), wake_enabled)
#define dev_info(...) ((void)0)
"""


def endpoint_fixture(name):
    template = (fixtures / (name + ".c")).read_text()
    template = insert(template, "bool strict_s2idle;",
                      "bool strict_s2idle, wifi_wow_active, wifi_wow_blocked;")
    return insert(template, "int resume_error;",
                  "int resume_error, wifi_wake_irq, wifi_wake_gpio; struct ath11k_base *ab;")


pci = endpoint_fixture("ath11k-strict-suspend")
stubs = """
struct irq_data { int unused; };
static struct irq_data line;
static int fault;
#define IRQ_TYPE_EDGE_FALLING 2
#define irq_get_irq_data(n) (fault == 1 ? NULL : &line)
#define irqd_is_wakeup_set(d) (fault != 2)
#define irqd_is_wakeup_armed(d) (fault != 3)
#define irqd_irq_disabled(d) (fault == 4)
#define irqd_irq_masked(d) (fault == 5)
#define irqd_get_trigger_type(d) (fault == 6 ? 1 : IRQ_TYPE_EDGE_FALLING)
#define gpiod_get_raw_value_cansleep(g) (g)
"""
policy = functions(ath / "core.h", "ath11k_strict_s2idle")
callbacks = functions(ath / "pci.c", """
    ath11k_pci_resume_ready ath11k_pci_wifi_wow_check
    ath11k_pci_pm_suspend_noirq ath11k_pci_pm_suspend ath11k_pci_pm_suspend_late
    ath11k_pci_pm_resume ath11k_pci_pm_resume_early""")
body = common + stubs + policy + "\n" + callbacks
match = functions(ath / "pci.c", "ath11k_pci_strict_s2idle_match")
pci = insert(pci, "/* ACTUAL FUNCTIONS */", body + "\n" + match)
resume = endpoint_fixture("ath11k-resume-error")
run("resume", insert(resume, "/* ACTUAL FUNCTIONS */", body))
anchor = "    struct device dev = {.data = &ab};\n    pm_suspend_target_state = PM_SUSPEND_TO_IDLE;"
pci = insert(pci, anchor, anchor + """
    pci.ab = &ab;
    CHECK(ath11k_pci_pm_suspend_noirq(&dev), 0);
    wake_enabled = true;
    CHECK(ath11k_pci_pm_suspend(&dev), -EBUSY);
    ab.wifi_wow_active = true;
    CHECK(ath11k_pci_pm_suspend(&dev), -EBUSY);
    pci.wifi_wake_irq = 81;
    CHECK(ath11k_pci_pm_suspend(&dev), -EBUSY);
    pci.wifi_wake_gpio = -EIO;
    CHECK(ath11k_pci_pm_suspend_late(&dev), -EIO);
    pci.wifi_wake_gpio = 1;
    CHECK(ath11k_pci_pm_suspend(&dev), 0);
    CHECK(ath11k_pci_pm_suspend_late(&dev), 0);
    for (fault=6; fault; fault--) CHECK(ath11k_pci_pm_suspend_noirq(&dev), -EIO);
    CHECK(ath11k_pci_pm_suspend_noirq(&dev), 0);
    CHECK(ath11k_pci_pm_resume_early(&dev), 0);
    CHECK(ath11k_pci_pm_resume(&dev), 0);
    CHECK(suspend_calls + late_calls + early_calls + resume_calls, 0);
    endpoint.current_state = 3;
    CHECK(ath11k_pci_pm_resume_early(&dev), -EIO);
    CHECK(ath11k_pci_pm_resume(&dev), -EIO);
    CHECK(ab.wifi_wow_blocked, true);
    CHECK(early_calls + resume_calls, 0);
    pci.resume_error = 0;
    endpoint.current_state = PCI_D0;
    wake_enabled = false;
    CHECK(ath11k_pci_pm_suspend(&dev), -EBUSY);
    ab.wifi_wow_active = ab.wifi_wow_blocked = false;
""")
run("pci", "#define LAYER_PCI\n#define HAVE_MATCH\n#define HAVE_POLICY\n" + pci)

rc = (fixtures / "qcom-pcie-wifi-d3cold.c").read_text()
actual = functions(source / "drivers/pci/controller/dwc/pcie-qcom.c", """
    qcom_pcie_wifi_root_d3_test qcom_pcie_wifi_d3cold_test qcom_pcie_wifi_endpoint_ready
    qcom_pcie_wifi_suspend qcom_pcie_wifi_resume qcom_pcie_fast_link_on
    qcom_pcie_suspend_noirq qcom_pcie_resume_noirq""")
rc = insert(rc, "/* ACTUAL FUNCTIONS */", common + actual)
rc = insert(rc, "int main(void) {", """
int main(void) {
    reset();
    wake_enabled = true;
    assert(qcom_pcie_suspend_noirq(&dev) == 0);
    assert(powered && !pci.suspended && !pcie.wifi_d3cold_active);
    assert(pcie.wifi_root_d3_test_active && !n_events && !endpoint_refs && !legacy);
    assert(qcom_pcie_suspend_noirq(&dev) == -EBUSY);
    assert(!qcom_pcie_resume_noirq(&dev));
    assert(!pcie.wifi_root_d3_test_active && !n_events && powered);
    strict_property = false;
    assert(qcom_pcie_suspend_noirq(&dev) < 0 && !endpoint_refs && !n_events);
    wake_enabled = false;
""")
run("controller", rc)
wow = Path(__file__).with_suffix(".c").read_text()
run("station", insert(wow, "/* ACTUAL FUNCTIONS */", common + functions(ath / "wow.c",
    "ath11k_wifi_wow_admit ath11k_wow_op_suspend ath11k_wow_op_resume")))
irq = Path(__file__).with_name("wifi-wake-irq.c").read_text()
run("binding", insert(irq, "/* ACTUAL FUNCTIONS */", functions(ath / "pci.c",
    "ath11k_pci_wifi_wake_release ath11k_pci_wifi_wake_setup")))
