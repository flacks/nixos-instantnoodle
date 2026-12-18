"""Compile the real station resume and wake paths with synchronous hardware fakes."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "wifi-recovery"))
from replay import function

if not __debug__:
    raise SystemExit("Assertions required")

fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#define HZ 250
enum { ATH11K_STATE_ON, ATH11K_STATE_OFF, ATH11K_STATE_RESTARTING,
       ATH11K_STATE_RESTARTED, ATH11K_STATE_WEDGED, ATH11K_STATE_FTM };
struct ath11k_base {
    bool wifi_wow_active, wifi_wow_blocked;
    struct { bool smp2p_wow_exit; } hw_params;
    struct { int wakeup_completed; } wow;
};
struct ath11k { struct ath11k_base *ab; int conf_mutex, state; };
struct ieee80211_hw { struct ath11k *priv; };
static struct ath11k radio;
static char steps[32], failure;
static int step(char code)
{
    assert(radio.conf_mutex == 1);
    size_t pos = strlen(steps);
    assert(pos+1 < sizeof(steps));
    steps[pos] = code;
    steps[pos+1] = 0;
    return failure == code ? -EIO : 0;
}
#define mutex_lock(l) assert(++*(l) == 1)
#define mutex_unlock(l) assert(--*(l) == 0)
#define WRITE_ONCE(a,b) ((a) = (b))
#define dev_info(...) ((void)0)
#define ath11k_warn(...) ((void)0)
#define ath11k_ab_to_ar(ab, index) (&radio)
#define ath11k_wow_defer_restart(ar) step('D')
#define ath11k_wow_wait_for_halt(ar) step('X')
#define ath11k_hif_resume(ab) step('H')
#define ath11k_hif_ce_irq_enable(ab) step('C')
#define ath11k_hif_irq_enable(ab) step('I')
#define ath11k_dp_rx_pktlog_start(ab) step('P')
#define ath11k_wow_nlo_cleanup(ar) step('N')
#define ath11k_wow_clear_hw_filter(ar) step('F')
#define ath11k_wow_protocol_offload(ar,b) step('O')
#define ath11k_wow_set_keepalive(ar,b,c) step('K')
static inline void msleep(int ms)
{
    assert(ms == 300 && radio.ab->wifi_wow_active);
    step('G');
    radio.ab->wow.wakeup_completed = 1;
}
static void reinit_completion(int *c)
{
    assert(c == &radio.ab->wow.wakeup_completed);
    *c = 0;
    step('R');
}
static int ath11k_wmi_wow_host_wakeup_ind(struct ath11k *ar)
{
    assert(ar == &radio && !ar->ab->wow.wakeup_completed);
    return step('W');
}
static int wait_for_completion_timeout(int *c, int timeout)
{
    assert(c == &radio.ab->wow.wakeup_completed && timeout == 3 * HZ);
    return step('T') == 0;
}
@BODY@
static void check(bool retained, char fail, const char *expect, int rc)
{
    struct ath11k_base ab = { .wifi_wow_active = retained, .wifi_wow_blocked = fail == 'B' };
    radio = (struct ath11k){ .ab = &ab, .state = fail == 'E' ? ATH11K_STATE_RESTARTING : ATH11K_STATE_ON };
    struct ieee80211_hw hw = { .priv = &radio };
    failure = fail;
    steps[0] = 0;
    assert(ath11k_wow_op_resume(&hw) == rc && !radio.conf_mutex);
    assert(!ab.wifi_wow_active);
    if (strcmp(steps, expect)) {
        fprintf(stderr, "Expected %s got %s\n", expect, steps);
        assert(false);
    }
}
#if GAP
#define GOOD "HG"
#else
#define GOOD "H"
#endif
int main(void)
{
    check(true, 0, GOOD "CIPRWTNFOK", 0);
    check(true, 'E', "D", 0);
    check(true, 'H', "HX", 0);
    check(true, 'P', GOOD "CIPX", 0);
    check(true, 'W', GOOD "CIPRWX", 0);
    check(true, 'T', GOOD "CIPRWTX", 0);
    check(true, 'O', GOOD "CIPRWTNFOX", 0);
    check(false, 0, "HCIPRWTNFOK", 0);
    check(false, 'B', "", -EIO);
    check(false, 'H', "H", 1);
    check(false, 'W', "HCIPRW", 1);
    check(false, 'T', "HCIPRWT", 1);
    puts(GAP ? "PASS 12 early delay cases" : "PASS 12 original IRQ cases");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "replay"
    baseline, candidate = map(Path, sys.argv[1:])
    for gap, tree in enumerate((baseline, candidate)):
        wow = tree / "drivers/net/wireless/ath/ath11k/wow.c"
        body = "\n".join(function(wow, name) for name in ("ath11k_wow_wakeup", "ath11k_wow_op_resume"))
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-DGAP=" + str(gap), "-x", "c", "-", "-o", binary],
                       input=fixture.replace("@BODY@", body), text=True, check=True)
        subprocess.run([binary], check=True, timeout=5)
