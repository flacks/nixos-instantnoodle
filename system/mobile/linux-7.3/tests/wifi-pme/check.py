"""Run the real selection and capture helpers against simulated PCI reads."""

from pathlib import Path
import os
import subprocess
import tempfile
from decode import parse, bdf, decode

if not __debug__:
    raise SystemExit("run with Python assertions enabled")
src = Path(__file__).with_name("wifi_pme_observer.c").read_text()
code = src[src.index("static struct pci_dev") : src.index("/* The host resumes")]
assert (
    src.index("tracepoint_probe_unregister(")
    < src.index("tracepoint_synchronize_unregister(")
    < src.rindex("put_devices();")
)
stub = """
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint16_t u16;
#define U32_MAX UINT32_MAX
#define U16_MAX UINT16_MAX
#define PCI_PM_CTRL 4
#define PCI_EXP_RTSTA 32
#define PCI_EXP_RTCTL 28
#define PCI_EXP_LNKSTA 18
#define PCI_EXP_LNKCTL 16
#define PCI_D3cold 4
#define PM_EVENT_SUSPEND 2
#define PM_EVENT_RESUME 16
#define PM_SUSPEND_TO_IDLE 1
#define ARRAY_SIZE(a) (sizeof(a)/sizeof(a[0]))
#define smp_store_release(a,b) (*(a)=(b))
#define ATOMIC_INIT(i) (i)
#define atomic_inc_return(p) (++*(p))
typedef int atomic_t;
struct device { bool enabled; };
struct pci_bus { struct pci_dev *self; };
struct pci_dev { struct device dev; struct pci_bus *bus; int irq,pm_cap,current_state,down; };
struct irq_data { int unused; };
static struct irq_data data;
static struct pci_bus outer,inner;
static struct pci_dev r={.bus=&outer,.irq=158,.pm_cap=64}, w={.bus=&inner};
static int pm_suspend_target_state=1, reads, fail, ones;
#define device_may_wakeup(p) ((p)->enabled)
#define pci_dev_is_disconnected(d) ((d)->down)
#define irq_get_irq_data(n) ((n)==158? &data:NULL)
#define irqd_is_wakeup_set(d) ((d)==&data)
#define irqd_is_wakeup_armed(d) ((d)==&data)
static u64 ktime_get_boot_fast_ns(void){return reads;}
static int pcie_capability_read_dword(struct pci_dev *dev, int offset,u32 *v) {
    assert(dev==&r && offset==32 && (reads==0 || reads==5));
    reads++;
    *v=reads==ones ? U32_MAX : reads==1 ? 0 : 0x10100;
    return reads==fail ? -EINVAL : 0;
}
static int pcie_capability_read_word(struct pci_dev *dev,int offset,u16 *v){
    int order[]={0,28,18,16,68};
    assert(dev==&r && reads>=1 && reads<=4 && offset==order[reads]);
    reads++; *v=reads==ones?U16_MAX:8;
    return reads==fail?-EINVAL:0;
}
#define pci_read_config_word pcie_capability_read_word
"""
cases = """
int main(void){
    root=&r;wifi=&w;inner.self=root;
    assert(select_boundary(&w.dev,"noirq bus ",2)==IGNORE);
    w.dev.enabled=1;
    assert(select_boundary(&w.dev,"noirq bus ",2)==EP_SLEEP);
    assert(select_boundary(&r.dev,"noirq bus ",2)==RP_SLEEP);
    assert(select_boundary(&r.dev,"noirq bus ",16)==RP_WAKE);
    assert(select_boundary(&w.dev,"noirq bus ",16)==EP_WAKE);
    struct device other={1};
    assert(select_boundary(&other,"noirq bus ",16)==IGNORE);
    assert(select_boundary(&r.dev,"bus ",2)==IGNORE);
    assert(select_boundary(&r.dev,"noirq bus ",1)==IGNORE);
    assert(select_boundary(&r.dev,NULL,16)==IGNORE);
    pm_suspend_target_state=3;
    assert(select_boundary(&r.dev,"noirq bus ",2)==IGNORE);
    assert(snapshot(BASELINE)==0 && reads==6);
    assert(samples[0].valid && samples[0].first==0 && samples[0].last==0x10100);
    for(int i=1;i<=6;i++){
        reads=taken=0; fail=i; ones=0;
        assert(snapshot(RP_WAKE)==-EIO && reads==i);
        reads=taken=0; ones=i; fail=0;
        assert(snapshot(RP_SLEEP)==-EIO);
    }
    reads=taken=0;w.down=1;assert(snapshot(RP_WAKE)==-ENODEV && reads==0);
    w.down=0; r.current_state=4;assert(snapshot(RP_WAKE)==-ENODEV && reads==0);
    r.current_state=0; inner.self=NULL;assert(snapshot(RP_WAKE)==-ENODEV && reads==0);
    inner.self=root; r.irq=0;assert(snapshot(RP_WAKE)==-ENODEV && reads==0);
    taken=10;assert(snapshot(RP_SLEEP)==-ENOSPC && reads==0);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as d:
    exe = Path(d) / "check"
    subprocess.run(
        [os.getenv("CC", "cc"), "-std=c11", "-Werror", "-x", "c", "-", "-o", exe],
        input=stub + code + cases,
        text=True,
        check=True,
    )
    subprocess.run([exe], check=True)
print(
    "PASS callback scope, root-only reads, PME transition, failed reads, all-ones, lost device and overflow"
)

assert bdf(0x100) is None and bdf(0x10100) == "01:00.0"
assert bdf(0x10000) == "00:00.0" and bdf(0x20000) is None
assert bdf(0x30100) == "01:00.0"
lines = ["irq=158 count=5"]
for i in range(5):
    status = "00010100" if i == 3 else "00000100"
    lines.append(
        f"phase={i} start={i*10} end={i*10+8} rc=0 root=0 ep=3 enabled=1 armed=1 first={status} rtctl=0008 link=2011 lnkctl=0001 pm=0000 last={status}"
    )
data = "\n".join(lines)
irq, samples = parse(data)
assert irq == 158 and [s["first_requester"] for s in samples] == [
    None,
    None,
    None,
    "01:00.0",
    None,
]
assert not samples[3]["bw_interrupts"] and samples[3]["pme_interrupt"]
for old, new in [
    ("count=5", "count=11"),
    ("rc=0", "rc=-5"),
    ("phase=3", "phase=2"),
    ("start=30", "start=20"),
    ("first=00010100", "first=ffffffff"),
    ("pm=0000", "pm=ffff"),
]:
    try:
        parse(data.replace(old, new))
    except ValueError:
        continue
    raise AssertionError(old)
print("PASS real/stale requesters, pending, failed reads, chronology and count checks")

with tempfile.TemporaryDirectory() as d:
    folder = Path(d)
    trace = """# entries-in-buffer/entries-written: 6/6
  0.250000: rdev_suspend: phy0, wow - magic pkt: 1
  1.100000: suspend_resume: dpm_suspend_noirq[2] begin
  1.200000: suspend_resume: dpm_suspend_noirq[2] end
  1.200005: suspend_resume: dpm_resume_noirq[16] begin
  1.300000: suspend_resume: dpm_resume_noirq[16] end
  1.400000: suspend_resume: thaw_processes[0] end"""
    before = "irq=158 count=1\n" + lines[1]
    fixture = {
        "pm.trace": trace,
        "pm.trace-loss": "0",
        "done": "0",
        "alarm.left": "",
        "irqs": "158: wifi-rc0",
        "wake-irq": "158",
        "pme.before": before,
        "pme.after": data,
        "pm.kernel": "firmware reason=58 (WOW_REASON_PAGE_FAULT)",
        "wow.after": "WoWLAN is disabled.",
        "rtc": "rtc_arm=100 target=180\n101",
    }
    for name, value in fixture.items():
        (folder / name).write_text(value)
    decoded = decode(folder)
    assert decoded["root_first"] and decoded["noirq_gap_us"] == 5
    assert decoded["machine_intervals"] == 0 and decoded["rtc_remaining_s"] == 79
    (folder / "pm.trace").write_text(
        trace.replace("6/6", "7/7") + "\n  1.5: drv_add_interface: phy0"
    )
    assert decode(folder)["interface_events_after_thaw"] == ["drv_add_interface"]
    (folder / "pm.trace").write_text(trace)
    for name, bad in [
        ("pm.trace", trace.replace("6/6", "5/6")),
        ("pm.trace", trace.replace("resume_noirq", "other")),
        (
            "pm.trace",
            trace.replace("6/6", "7/7").replace(
                "  1.400000:", "  1.350000: drv_add_interface: phy0\n  1.400000:"
            ),
        ),
        ("pm.trace", trace.replace("thaw_processes", "unknown")),
        ("pm.trace-loss", "1"),
        ("alarm.left", "180"),
        ("irqs", "159: wifi-rc0"),
        ("pme.before", before.replace("158", "159")),
        ("done", "1"),
    ]:
        (folder / name).write_text(bad)
        try:
            decode(folder)
        except ValueError:
            pass
        else:
            raise AssertionError(name)
        (folder / name).write_text(fixture[name])
print(
    "PASS baseline binding, IRQ source, cleanup, trace loss, interface changes and noirq timing"
)
