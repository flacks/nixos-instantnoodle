#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint64_t u64;

struct mutex {
    bool held;
};

struct rw_semaphore {
    unsigned int readers;
    bool writer;
};

struct tag_set {
    bool quiesced;
};

struct Scsi_Host {
    struct mutex scan_mutex;
    struct tag_set tag_set;
};

struct ufs_hba {
    struct Scsi_Host* host;
    struct mutex wb_mutex;
    struct rw_semaphore clk_scaling_lock;
    struct {
        struct mutex lock;
    } dev_cmd;
    struct {
        bool is_allowed;
        unsigned int wb_gear;
    } clk_scaling;
    struct {
        unsigned int gear_rx;
    } pwr_info;
    unsigned int holds;
};

static struct ufs_hba hba;
static struct Scsi_Host host;
static bool query_pending, query_owns_wb;
static unsigned int query_completions;
static int pending_result;
static void ufshcd_dev_man_unlock(struct ufs_hba* hba);

/* A queued device command cannot complete on a quiesced request queue.
 * Advancing that command at a contended lock reproduces the live wait cycle
 * without leaving a permanently blocked test thread behind.
 */
static void complete_query(void) {
    assert(query_pending);
    assert(!host.tag_set.quiesced && "query blocked behind the paused queue");
    ufshcd_dev_man_unlock(&hba);
    if (query_owns_wb)
        hba.wb_mutex.held = false;
    query_pending = false;
    query_completions++;
}

static void mutex_lock(struct mutex* lock) {
    if (lock->held) {
        assert(lock == &hba.wb_mutex && query_owns_wb);
        complete_query();
    }
    assert(!lock->held);
    lock->held = true;
}

static void mutex_unlock(struct mutex* lock) {
    assert(lock->held);
    lock->held = false;
}

static void down_read(struct rw_semaphore* lock) {
    assert(!lock->writer);
    lock->readers++;
}

static void up_read(struct rw_semaphore* lock) {
    assert(lock->readers);
    lock->readers--;
}

static void down_write(struct rw_semaphore* lock) {
    if (lock->readers)
        complete_query();
    assert(!lock->readers && !lock->writer);
    lock->writer = true;
}

static void up_write(struct rw_semaphore* lock) {
    assert(lock->writer);
    lock->writer = false;
}

static void blk_mq_quiesce_tagset(struct tag_set* set) {
    assert(!set->quiesced);
    set->quiesced = true;
}

static void blk_mq_unquiesce_tagset(struct tag_set* set) {
    assert(set->quiesced);
    set->quiesced = false;
}

static int ufshcd_wait_for_pending_cmds(struct ufs_hba* hba, u64 timeout) {
    assert(hba->host->tag_set.quiesced && hba->clk_scaling_lock.writer);
    assert(!query_pending && timeout == 123);
    return pending_result;
}

static void ufshcd_hold(struct ufs_hba* hba) {
    hba->holds++;
}

static void ufshcd_release(struct ufs_hba* hba) {
    assert(hba->holds);
    hba->holds--;
}

static bool ufshcd_enable_wb_if_scaling_up(struct ufs_hba* hba) {
    return true;
}

static void ufshcd_wb_toggle(struct ufs_hba* hba, bool enable) {
    assert(!hba->host->tag_set.quiesced);
    assert(!hba->wb_mutex.held && !hba->clk_scaling_lock.writer);
}

/* DRIVER FUNCTIONS */

static void reset(bool query, bool wb, bool allowed, int result) {
    memset(&hba, 0, sizeof(hba));
    memset(&host, 0, sizeof(host));
    hba.host = &host;
    hba.clk_scaling.is_allowed = allowed;
    query_pending = query;
    query_owns_wb = wb;
    query_completions = 0;
    pending_result = result;
    if (query) {
        if (wb)
            mutex_lock(&hba.wb_mutex);
        ufshcd_dev_man_lock(&hba);
    }
}

static void assert_idle(void) {
    assert(!host.scan_mutex.held && !host.tag_set.quiesced);
    assert(!hba.wb_mutex.held && !hba.dev_cmd.lock.held);
    assert(!hba.clk_scaling_lock.writer && !hba.clk_scaling_lock.readers);
    assert(!hba.holds && !query_pending);
}

int main(void) {
    for (unsigned int mode = 0; mode < 2; mode++) {
        for (unsigned int query = 0; query < 3; query++) {
            for (unsigned int fail = 0; fail < 2; fail++) {
                reset(query != 0, query == 2, true, fail ? -EBUSY : 0);
                int ret = mode ? ufshcd_clock_scaling_prepare(&hba, 123)
                               : ufshcd_pause_command_processing(&hba, 123);
                assert(ret == (fail ? -EBUSY : 0));
                assert(query_completions == (query != 0));
                if (!ret) {
                    assert(host.tag_set.quiesced && hba.clk_scaling_lock.writer);
                    if (mode)
                        ufshcd_clock_scaling_unprepare(&hba, 0);
                    else
                        ufshcd_resume_command_processing(&hba);
                    /* Generic pause does not serialize WB operations. */
                    if (!mode && query == 2)
                        assert(!hba.wb_mutex.held);
                }
                assert_idle();
            }
        }
    }
    reset(true, false, false, 0);
    assert(ufshcd_clock_scaling_prepare(&hba, 123) == -EBUSY);
    assert(query_completions == 1);
    assert_idle();
    puts("PASS: 13 UFS command-pause and clock-scaling cases");
    return 0;
}
