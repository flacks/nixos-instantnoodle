"""Compile the actual ath11k wake function with deterministic callbacks."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "wifi-recovery"))
from replay import function

fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#define HZ 250
struct ath11k_base {
    bool wifi_wow_active;
    struct { bool smp2p_wow_exit; } hw_params;
    struct { int wakeup_completed; } wow;
};
struct ath11k { struct ath11k_base *ab; };
static struct ath11k radio;
static int delays, submits, resets, waits, outcome;
#define ath11k_ab_to_ar(ab, index) (&radio)
#define ath11k_warn(...) ((void)0)
static inline void msleep(int ms)
{
    assert(ms == 300 && !submits && !resets && !delays);
    delays++;
    /* An early completion must not acknowledge a future request. */
    radio.ab->wow.wakeup_completed = 1;
}
static void reinit_completion(int *c)
{
    assert(c == &radio.ab->wow.wakeup_completed && !resets && !submits);
    *c = 0;
    resets++;
}
static int ath11k_wmi_wow_host_wakeup_ind(struct ath11k *ar)
{
    assert(ar == &radio && !submits && resets == 1 && !ar->ab->wow.wakeup_completed);
    submits++;
    if (outcome == 1)
        return -EIO;
    if (outcome == 0)
        ar->ab->wow.wakeup_completed = 1;
    return 0;
}
static int wait_for_completion_timeout(int *c, int timeout)
{
    assert(submits == 1 && !waits && timeout == 3 * HZ);
    waits++;
    return *c;
}
@FUNCTION@
int main(void)
{
    for (int retained = 0; retained < 2; retained++)
        for (int smp = 0; smp < 2; smp++)
            for (outcome = 0; outcome < 3; outcome++) {
                struct ath11k_base ab = { .wifi_wow_active = retained,
                    .hw_params.smp2p_wow_exit = smp, .wow.wakeup_completed = 1 };
                radio.ab = &ab;
                delays = resets = submits = waits = 0;
                int ret = ath11k_wow_wakeup(&ab);
                assert(ret == (smp || !outcome ? 0 : outcome == 1 ? -EIO : -ETIMEDOUT));
                assert(delays == (GAP && !smp && retained));
                assert(resets == !smp && submits == !smp && waits == (!smp && outcome != 1));
            }
    puts(GAP ? "PASS 12 delayed wake cases" : "PASS 12 baseline wake cases");
}
"""

with tempfile.TemporaryDirectory() as d:
    binary = Path(d) / "wake"
    baseline, candidate = map(Path, sys.argv[1:])
    for gap, root in enumerate((baseline, candidate)):
        wow = root / "drivers/net/wireless/ath/ath11k/wow.c"
        body = function(wow, "ath11k_wow_wakeup")
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Werror", "-Wall",
                        "-Wextra", f"-DGAP={gap}", "-x", "c", "-", "-o", binary],
                       input=fixture.replace("@FUNCTION@", body), text=True, check=True)
        subprocess.run([binary], timeout=5, check=True)
