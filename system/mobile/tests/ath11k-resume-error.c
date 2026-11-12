/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/* Jean Lucas <jean@4ray.co>. Actual callbacks; no kernel or hardware simulation. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

#define __maybe_unused __attribute__((unused))
#define ATH11K_DBG_BOOT 0
#define ath11k_dbg(...) ((void)0)
#define ath11k_warn(...) ((void)0)
#define ATH11K_FLAG_QMI_FAIL 0
#define PM_SUSPEND_ON 0
#define PM_SUSPEND_TO_IDLE 1
#define PM_SUSPEND_MEM 3
#define PCI_D0 0
#define PCI_D3hot 3
#define PCI_D3cold 4
#define PCI_UNKNOWN 5
#define PCI_VENDOR_ID 0
#define PCI_COMMAND 4
#define PCI_COMMAND_MEMORY 2
#define PCI_COMMAND_MASTER 4
typedef uint32_t u32;
typedef uint16_t u16;
static int pm_suspend_target_state;
static unsigned assertions;
#define CHECK(expr, want) do { \
    long got_ = (long)(expr), want_ = (long)(want); \
    assertions++; \
    if (got_ != want_) { \
        fprintf(stderr, "%s:%d: %s: got %ld, expected %ld\n", \
                __FILE__, __LINE__, #expr, got_, want_); exit(1); \
    } \
} while (0)

struct ath11k_pci;
struct ath11k_base {
    bool strict_s2idle;
    unsigned long dev_flags;
    struct ath11k_pci *pci;
};
struct device { struct ath11k_base *data; };
struct pci_dev { u16 vendor, device; int current_state; struct device dev; };
struct ath11k_pci { struct pci_dev *pdev; int resume_error; };
static struct ath11k_base ab;
static struct pci_dev endpoint;
static struct ath11k_pci bus;
static u32 config_id;
static u16 config_command;
static int id_result, command_result;
static unsigned id_reads, command_reads;
static int suspend_result, late_result, resume_result, early_result;
static unsigned suspend_calls, late_calls, resume_calls, early_calls;

static struct ath11k_base *dev_get_drvdata(struct device *dev) { return dev->data; }
static __maybe_unused struct ath11k_pci *ath11k_pci_priv(struct ath11k_base *base) { return base->pci; }
static bool test_bit(int bit, const unsigned long *value) { return (*value >> bit) & 1; }
static int __maybe_unused pci_read_config_dword(struct pci_dev *pdev, int where, u32 *value)
{
    CHECK(pdev == &endpoint, true); CHECK(where, PCI_VENDOR_ID);
    id_reads++; *value = config_id; return id_result;
}
static int __maybe_unused pci_read_config_word(struct pci_dev *pdev, int where, u16 *value)
{
    CHECK(pdev == &endpoint, true); CHECK(where, PCI_COMMAND);
    command_reads++; *value = config_command; return command_result;
}
static int ath11k_core_suspend(struct ath11k_base *base)
{ CHECK(base == &ab, true); suspend_calls++; return suspend_result; }
static int ath11k_core_suspend_late(struct ath11k_base *base)
{ CHECK(base == &ab, true); late_calls++; return late_result; }
static int ath11k_core_resume(struct ath11k_base *base)
{ CHECK(base == &ab, true); resume_calls++; return resume_result; }
static int ath11k_core_resume_early(struct ath11k_base *base)
{ CHECK(base == &ab, true); early_calls++; return early_result; }

/* ACTUAL FUNCTIONS */

static void reset(bool strict, int target)
{
    ab = (struct ath11k_base){.strict_s2idle = strict, .pci = &bus};
    endpoint = (struct pci_dev){.vendor = 0x17cb, .device = 0x1101,
        .current_state = PCI_D0, .dev = {.data = &ab}};
    bus = (struct ath11k_pci){.pdev = &endpoint};
    pm_suspend_target_state = target;
    config_id = (u32)endpoint.device << 16 | endpoint.vendor;
    config_command = PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER;
    id_result = command_result = 0;
    id_reads = command_reads = 0;
    suspend_result = late_result = resume_result = early_result = 0;
    suspend_calls = late_calls = resume_calls = early_calls = 0;
}

static void test_readiness(void)
{
    reset(true, PM_SUSPEND_TO_IDLE);
    id_result = 0x86; /* Closed DWC config gate: PCIBIOS_DEVICE_NOT_FOUND. */
    CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), -EIO);
    CHECK(early_calls, 0); CHECK(id_reads, 1); CHECK(command_reads, 0);

    const int states[] = {1, 2, PCI_D3hot, PCI_D3cold, PCI_UNKNOWN};
    for (unsigned i = 0; i < sizeof(states) / sizeof(states[0]); i++) {
        reset(true, PM_SUSPEND_TO_IDLE);
        endpoint.current_state = states[i];
        CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), -EIO);
        CHECK(early_calls, 0); CHECK(id_reads, 0); CHECK(command_reads, 0);
    }
    const u32 identities[] = {0xffffffff, 0, 0x110117ca, 0x110217cb, 0x17cb1101};
    for (unsigned i = 0; i < sizeof(identities) / sizeof(identities[0]); i++) {
        reset(true, PM_SUSPEND_TO_IDLE);
        config_id = identities[i];
        CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), -ENODEV);
        CHECK(early_calls, 0); CHECK(id_reads, 1); CHECK(command_reads, 0);
    }
    reset(true, PM_SUSPEND_TO_IDLE);
    command_result = 0x88; /* Return code matters even if data appears ready. */
    CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), -EIO);
    CHECK(early_calls, 0); CHECK(command_reads, 1);
    const u16 commands[] = {0, 1, PCI_COMMAND_MEMORY, PCI_COMMAND_MASTER, 0xffff};
    for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        reset(true, PM_SUSPEND_TO_IDLE);
        config_command = commands[i];
        CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), -EIO);
        CHECK(early_calls, 0); CHECK(command_reads, 1);
    }
    reset(true, PM_SUSPEND_TO_IDLE);
    config_command |= 0x100; /* Unrelated command bits are permitted. */
    CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), 0);
    CHECK(early_calls, 1); CHECK(id_reads, 1); CHECK(command_reads, 1);

    const int targets[] = {PM_SUSPEND_ON, PM_SUSPEND_TO_IDLE, PM_SUSPEND_MEM};
    for (unsigned strict = 0; strict < 2; strict++) {
        for (unsigned t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
            if (strict && targets[t] == PM_SUSPEND_TO_IDLE)
                continue;
            reset(strict, targets[t]);
            id_result = command_result = 0x86;
            endpoint.current_state = PCI_D3cold;
            early_result = -ETIMEDOUT;
            CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), -ETIMEDOUT);
            CHECK(early_calls, 1); CHECK(id_reads, 0); CHECK(command_reads, 0);
            /* Ordinary failures do not become a strict permanent failure. */
            early_result = 0;
            CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), 0);
            CHECK(early_calls, 2);
        }
    }
}

static void check_latched_error(int error)
{
    unsigned before_id = id_reads, before_command = command_reads;
    unsigned before_early = early_calls;
    const int targets[] = {PM_SUSPEND_TO_IDLE, PM_SUSPEND_MEM, PM_SUSPEND_ON};

    /* Apparent recovery and changing the PM target cannot release the latch. */
    endpoint.current_state = PCI_D0;
    id_result = command_result = 0;
    config_id = (u32)endpoint.device << 16 | endpoint.vendor;
    config_command = PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER;
    suspend_result = late_result = resume_result = early_result = -EINVAL;
    for (unsigned t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        pm_suspend_target_state = targets[t];
        for (unsigned qmi_fail = 0; qmi_fail < 2; qmi_fail++) {
            ab.dev_flags = qmi_fail;
            CHECK(ath11k_pci_pm_resume(&endpoint.dev), error);
            CHECK(ath11k_pci_pm_suspend(&endpoint.dev), error);
            CHECK(ath11k_pci_pm_suspend_late(&endpoint.dev), error);
            CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), error);
            CHECK(suspend_calls, 0); CHECK(late_calls, 0); CHECK(resume_calls, 0);
            CHECK(early_calls, before_early);
            CHECK(id_reads, before_id); CHECK(command_reads, before_command);
        }
    }
}

static void test_latch(void)
{
    for (unsigned failure = 0; failure < 6; failure++) {
        reset(true, PM_SUSPEND_TO_IDLE);
        int expected = -EIO;
        switch (failure) {
        case 0: id_result = 0x86; break;
        case 1: endpoint.current_state = PCI_D3cold; break;
        case 2: config_id = 0xffffffff; expected = -ENODEV; break;
        case 3: command_result = 0x86; break;
        case 4: config_command = 0xffff; break;
        case 5: early_result = -ETIMEDOUT; expected = -ETIMEDOUT; break;
        }
        CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), expected);
        CHECK(early_calls, failure == 5 ? 1 : 0);
        check_latched_error(expected);
    }
}

static void test_success_and_abort(void)
{
    reset(true, PM_SUSPEND_TO_IDLE);
    CHECK(ath11k_pci_pm_suspend(&endpoint.dev), 0);
    CHECK(ath11k_pci_pm_suspend_late(&endpoint.dev), 0);
    CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), 0);
    CHECK(ath11k_pci_pm_resume(&endpoint.dev), 0);
    CHECK(suspend_calls, 1); CHECK(late_calls, 1);
    CHECK(early_calls, 1); CHECK(resume_calls, 1);

    /* Regular suspend succeeded, but the system aborted before our late phase. */
    reset(true, PM_SUSPEND_TO_IDLE);
    id_result = command_result = 0x86;
    CHECK(ath11k_pci_pm_suspend(&endpoint.dev), 0);
    CHECK(ath11k_pci_pm_resume(&endpoint.dev), 0);
    CHECK(suspend_calls, 1); CHECK(resume_calls, 1);
    CHECK(late_calls, 0); CHECK(early_calls, 0);
    CHECK(id_reads, 0); CHECK(command_reads, 0);

    /* Ordinary errors outside strict s2idle never poison subsequent callbacks. */
    const int targets[] = {PM_SUSPEND_ON, PM_SUSPEND_TO_IDLE, PM_SUSPEND_MEM};
    for (unsigned strict = 0; strict < 2; strict++) {
        for (unsigned t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
            if (strict && targets[t] == PM_SUSPEND_TO_IDLE)
                continue;
            reset(strict, targets[t]);
            early_result = -EIO;
            CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), -EIO);
            early_result = 0;
            CHECK(ath11k_pci_pm_resume(&endpoint.dev), 0);
            CHECK(ath11k_pci_pm_suspend(&endpoint.dev), 0);
            CHECK(ath11k_pci_pm_suspend_late(&endpoint.dev), 0);
            CHECK(ath11k_pci_pm_resume_early(&endpoint.dev), 0);
            CHECK(suspend_calls, 1); CHECK(late_calls, 1);
            CHECK(early_calls, 2); CHECK(resume_calls, 1);
        }
    }
}

int main(void)
{
    test_readiness();
    test_latch();
    test_success_and_abort();
    printf("PASS resume: %u assertions; actual callbacks, mocked PCI/core\n", assertions);
    return 0;
}
