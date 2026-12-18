// SPDX-License-Identifier: GPL-2.0
/* A deterministic best case: instant IPCR registration and firmware, no traffic. */
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>

#define EPROBE_DEFER 517
#define HZ 1000
#define ATH11K_RECONFIGURE_TIMEOUT_HZ deadline
#define wait_for_device_probe() ((void)0)
#define dev_dbg(...) ((void)0)
#define pm_restore_gfp_mask() ((void)0)
#define ath11k_dbg(...) ((void)0)
#define atomic_inc_return(v) (++*(v))
#define complete(v) (++*(v))

typedef int pm_message_t;
struct ath11k_base {
    bool is_reset;
    int recovery_start, recovery_start_count, reconfigure_complete, num_radios;
};
static struct ath11k_base ab;
static bool defer_all_probes, new_client, after_thaw, pending, returned;
static int result, deferrals, restarted, deadline;
static void dpm_resume(pm_message_t state);
static void dpm_complete(pm_message_t state);
static void driver_deferred_probe_trigger(void);
static int wait_for_completion_timeout(int *completion, int timeout);

/* CALLBACKS */

static void try_client(void)
{
    if (new_client && probe() == -EPROBE_DEFER) {
        ++deferrals;
        pending = true;
        return;
    }
    pending = false;
    assert(++restarted == 1);
    complete(&ab.reconfigure_complete);
}

static void driver_deferred_probe_trigger(void)
{
    assert(!defer_all_probes && returned);
    if (pending)
        try_client();
}

static int wait_for_completion_timeout(int *completion, int timeout)
{
    assert(completion == &ab.reconfigure_complete);
    assert(timeout == ATH11K_RECONFIGURE_TIMEOUT_HZ && ab.recovery_start == 1);
    assert(returned == after_thaw);
    /* Recovery has the start signal. The scheduler immediately runs the
     * reset worker and allows a retry even before the simulated deadline. */
    try_client();
    if (pending && timeout > 10 * HZ)
        try_client();
    return *completion;
}

static void dpm_resume(pm_message_t state)
{
    assert(state && defer_all_probes);
    if (!after_thaw)
        result = ath11k_mac_wait_reconfigure(&ab);
    returned = true;
}

static void dpm_complete(pm_message_t state)
{
    assert(state && returned);
    device_unblock_probing();
}

static void run(bool needs_probe, bool delayed, int budget, int expected)
{
    ab = (struct ath11k_base){.is_reset = true, .num_radios = 1};
    pending = returned = false;
    new_client = needs_probe;
    after_thaw = delayed;
    deadline = budget;
    deferrals = restarted = result = 0;
    device_block_probing();
    dpm_resume_end(1);
    if (delayed) {
        assert(!restarted && !pending && !defer_all_probes);
        result = ath11k_mac_wait_reconfigure(&ab);
    }
    assert(!pending && restarted == 1 && ab.recovery_start_count == 1);
    assert(result == expected);
    assert(deferrals == (expected ? 1 + (budget > 10 * HZ) : 0));
}

int main(void)
{
    run(true, false, 10 * HZ, -ETIMEDOUT);
    run(true, false, 60 * HZ, -ETIMEDOUT);
    puts("REPRODUCED synchronous timeout with a fresh client and blocked probing, including retry");
    run(false, false, 10 * HZ, 0);
    run(true, true, 10 * HZ, 0);
    puts("PASS controls with existing transport or with a fresh client after probing resumes");
}
