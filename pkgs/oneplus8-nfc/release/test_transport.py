"""Replay the release patches against a supplied 7.3.7 tree with hardware doubles."""

import os
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def definition(text, prefix):
    """Extract a file-scope function or struct, including its closing line."""
    start = text.index("\n" + prefix) + 1
    end = text.index("\n}", start) + 2
    return text[start : text.index("\n", end)] + "\n"


PREAMBLE = r"""
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32;
struct completion { int calls; };
struct device { struct device *parent; void *data; };
struct list_head { struct cache_req *entry; };
struct rpmh_ctrlr { struct list_head cache; int cache_lock; bool dirty; };
#define dev_get_drvdata(dev) ((dev)->data)
#define complete(done) assert(++(done)->calls == 1)
#define container_of(p,t,f) ((t *)((char *)(p) - offsetof(t,f)))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define PTR_ERR(p) ((int)(intptr_t)(p))
static int PTR_ERR_OR_ZERO(void *p) { return IS_ERR(p) ? PTR_ERR(p) : 0; }
#define list_for_each_entry(p,h,f) for ((p)=(h)->entry; (p); (p)=NULL)
#define list_add_tail(l,h) do { assert(!(h)->entry); \
    (h)->entry = container_of(l, struct cache_req, list); } while (0)
#define spin_lock_irq(l) assert(!(*(l))++)
#define spin_unlock_irq(l) assert((*(l))-- == 1)
#define spin_lock_irqsave(l,f) do { (f)=1; spin_lock_irq(l); } while (0)
#define spin_unlock_irqrestore(l,f) do { assert(f); spin_unlock_irq(l); } while (0)

static int fail_alloc, live;
static void *alloc(size_t size)
{
    if (fail_alloc && !--fail_alloc)
        return NULL;
    ++live;
    return calloc(1, size);
}
#define kzalloc_obj(obj,gfp) alloc(sizeof(obj))
static void kfree(void *p) { assert(live-- > 0); free(p); }
"""

FAKE_RSC = r"""
struct tcs_group {
    int type, offset;
    const struct tcs_request *req[1];
};
struct rsc_drv {
    int lock;
    struct rpmh_ctrlr client;
    struct tcs_group tcs;
    bool busy;
    int regs[4];
};
enum { ACTIVE_TCS, OFFSET = 2 };
static int claims, waits, triggers, blocked, group_error;
static bool immediate;
static struct completion done;
static struct rsc_drv drv = { .tcs.offset = OFFSET };
static struct device parent = { .data = &drv }, dev = { .parent = &parent };

#define might_sleep() ((void)0)
#define get_tcs_for_msg(d,m) (group_error ? ERR_PTR(-EINVAL) : &(d)->tcs)
#define set_bit(id,unused) do { assert((id)==OFFSET && !drv->busy); drv->busy=true; } while (0)
#define wait_event_lock_irq(queue,cond,lock) do { ++waits; assert(cond); } while (0)
#define write_tcs_reg_sync(...) abort()
#define enable_tcs_irq(...) abort()
static int claim_tcs_for_req(struct rsc_drv *d, struct tcs_group *t,
                             const struct tcs_request *msg)
{
    ++claims;
    assert(d->lock && !d->client.cache_lock && t == &d->tcs);
    return blocked || d->busy ? -EBUSY : OFFSET;
}
static void irq(void)
{
    assert(!drv.lock && drv.busy);
    drv.busy = false;
    rpmh_tx_done(drv.tcs.req[0]);
    drv.tcs.req[0] = NULL;
}
#define BIT(x) (1U << (x))
enum { RSC_DRV_CMD_MSGID, RSC_DRV_CMD_ADDR, RSC_DRV_CMD_DATA, RSC_DRV_CMD_ENABLE };
static unsigned int words[4];
static unsigned int writes;
static void write_tcs_cmd(struct rsc_drv *d, int reg, int id, int j, u32 value)
{
    assert(d == &drv && !d->lock && d->busy && id == OFFSET && !j);
    assert(reg == (int)writes && writes < 3);
    words[writes++] = value;
}
static u32 read_tcs_reg(struct rsc_drv *d, int reg, int id)
{
    assert(d == &drv && id == OFFSET && reg == RSC_DRV_CMD_ENABLE);
    return 0;
}
static void write_tcs_reg(struct rsc_drv *d, int reg, int id, u32 bits)
{
    assert(d == &drv && id == OFFSET && reg == RSC_DRV_CMD_ENABLE && bits == 1);
    assert(writes == 3);
    words[writes++] = bits;
}
static void trace_rpmh_send_msg(struct rsc_drv *d, int id, int state, int j,
                                u32 msgid, const struct tcs_cmd *cmd)
{
    const struct tcs_request *m = d->tcs.req[0];
    assert(!d->lock && d->busy && id == OFFSET && !j && writes == 3);
    assert(state == RPMH_ACTIVE_ONLY_STATE && m->num_cmds == 1 && !m->is_read);
    assert(m->wait_for_compl && m->cmds == cmd && !cmd->wait);
    assert(d->client.cache.entry->wake_val == cmd->data);
    assert(msgid == 0x10108 && words[0] == msgid && words[1] == 0x42904);
    assert(words[2] == (triggers == 0 ? 1 : 0));
}
static void __tcs_set_trigger(struct rsc_drv *d, int id, bool send)
{
    assert(send && id == OFFSET && !d->lock);
    assert(writes == 4 && words[3] == 1);
    writes = 0;
    ++triggers;
    if (immediate)
        irq();
}
"""

CASES = r"""
int main(void)
{
    struct tcs_cmd cmd = { .addr = 0x42904, .data = 1 };
    struct cache_req *cached;
    for (int reg = 0; reg < 4; reg++)
        drv.regs[reg] = reg;
    assert(rpmh_try_write_active(NULL, &cmd, &done) == -EINVAL);
    assert(rpmh_try_write_active(&parent, &cmd, &done) == -EINVAL);
    assert(rpmh_try_write_active(&dev, NULL, &done) == -EINVAL);
    assert(rpmh_try_write_active(&dev, &cmd, NULL) == -EINVAL);
    parent.data = NULL;
    assert(rpmh_try_write_active(&dev, &cmd, &done) == -ENODEV);
    parent.data = &drv;
    fail_alloc = 1;
    assert(rpmh_try_write_active(&dev, &cmd, &done) == -ENOMEM);
    group_error = 1;
    assert(rpmh_try_write_active(&dev, &cmd, &done) == -EINVAL);
    group_error = 0;
    drv.tcs.type = ACTIVE_TCS + 1;
    assert(rpmh_try_write_active(&dev, &cmd, &done) == -EOPNOTSUPP);
    drv.tcs.type = ACTIVE_TCS;
    assert(!claims && !live && !drv.lock && !drv.client.cache.entry);

    blocked = 1;
    assert(rpmh_try_write_active(&dev, &cmd, &done) == -EBUSY);
    blocked = 0;
    assert(claims == 1 && !live && !drv.client.cache.entry);
    fail_alloc = 2;
    assert(rpmh_try_write_active(&dev, &cmd, &done) == -ENOMEM);
    assert(claims == 2 && !live && !drv.client.cache.entry);
    assert(!drv.lock && !drv.client.cache_lock && !drv.busy && !drv.tcs.req[0]);
    assert(!triggers && !done.calls && !waits);

    /* A late completion after the caller has stopped waiting. */
    assert(!rpmh_try_write_active(&dev, &cmd, &done));
    cmd.data = 0;
    assert(drv.tcs.req[0]->cmds->data == 1);
    cached = drv.client.cache.entry;
    assert(live == 2 && cached->wake_val == 1 && cached->sleep_val == UINT_MAX);
    assert(!drv.client.dirty && !done.calls && triggers == 1 && claims == 3);
    irq();
    assert(done.calls == 1 && live == 1);

    cached->sleep_val = 0;
    done.calls = 0;
    blocked = 1;
    assert(rpmh_try_write_active(&dev, &cmd, &done) == -EBUSY);
    assert(cached->wake_val == 1 && !drv.client.dirty && !done.calls && live == 1);
    blocked = 0;
    immediate = true;
    assert(!rpmh_try_write_active(&dev, &cmd, &done));
    assert(done.calls == 1 && live == 1 && triggers == 2 && !waits && claims == 5);
    assert(cached->wake_val == 0 && cached->sleep_val == 0 && drv.client.dirty);

    /* Existing callers still go through the wait queue. */
    struct rpmh_request old = { .msg.wait_for_compl = true };
    assert(!__fill_rpmh_msg(&old, RPMH_ACTIVE_ONLY_STATE, &cmd, 1, false));
    assert(!rpmh_rsc_send_data(&drv, &old.msg, false));
    assert(waits == 1 && triggers == 3 && !drv.lock && !drv.client.cache_lock);
    kfree(cached);
    assert(!live);
    return 0;
}
"""


PROVIDER = r"""
#include <stddef.h>
#define main owner_checks
#include "test_owner.c"
#undef main
#define to_clk_rpmh(hwptr) ((struct clk_rpmh *)((char *)(hwptr) - offsetof(struct clk_rpmh, hw)))
static int updates, clk_rpmh_sm8250, other;
static bool target;
static bool of_machine_is_compatible(const char *name)
{
    assert(!strcmp(name, "oneplus,instantnoodle"));
    return target;
}
static int clk_rpmh_aggregate_state_send_command(struct clk_rpmh *c, bool on)
{
    assert(c && rpmh_clk_lock.locked);
    ++updates;
    return on ? -EAGAIN : 0;
}
"""

PROVIDER_CASES = r"""
static void check_clk(struct clk_rpmh *c, bool blocked)
{
    int before = updates;
    assert(clk_rpmh_prepare(&c->hw) == (blocked ? -EBUSY : -EAGAIN));
    assert(!rpmh_clk_lock.locked);
    clk_rpmh_unprepare(&c->hw);
    assert(!rpmh_clk_lock.locked && updates == before + (blocked ? 0 : 2));
}
int main(void)
{
    struct clk_rpmh extra = {};
    bind(&clk_rpmh_sm8250, RPMH_LN_BB_CLK3, &regular);
    bind(&clk_rpmh_sm8250, RPMH_LN_BB_CLK3_A, &ao);
    check_clk(&regular, false);
    check_clk(&ao, false);
    target = true;
    bind(&other, RPMH_LN_BB_CLK3, &regular);
    bind(&other, RPMH_LN_BB_CLK3_A, &ao);
    check_clk(&regular, false);
    check_clk(&ao, false);
    bind(&clk_rpmh_sm8250, RPMH_LN_BB_CLK3, &regular);
    check_clk(&regular, true);
    bind(&clk_rpmh_sm8250, RPMH_LN_BB_CLK3_A, &ao);
    bind(&clk_rpmh_sm8250, RPMH_LN_BB_CLK2_A, &extra);
    assert(op8_regular == &regular && op8_ao == &ao);
    check_clk(&regular, true);
    check_clk(&ao, true);
    check_clk(&extra, false);
    return owner_checks();
}
"""


def provider(kernel, tmp, cc):
    here = Path(__file__).resolve().parent
    path = tmp / "drivers/clk/qcom/clk-rpmh.c"
    path.parent.mkdir(parents=True)
    shutil.copyfile(kernel / path.relative_to(tmp), path)
    subprocess.run(
        ["patch", "-s", "-f", "--fuzz=0", "-p1", "-i", str(here / "provider.patch")],
        cwd=tmp,
        check=True,
    )
    driver = path.read_text()
    ids = (kernel / "include/dt-bindings/clock/qcom,rpmh.h").read_text().splitlines()
    # Preserve the actual branch and its position before clock registration.
    registration = driver.split("rpmh_clk->dev = &pdev->dev;", 1)[1].split(
        "ret = devm_clk_hw_register(", 1
    )[0]
    pieces = [
        PROVIDER,
        *(line for line in ids if line.startswith("#define RPMH_LN_BB_CLK")),
        "static void bind(int *desc, int i, struct clk_rpmh *rpmh_clk) {",
        registration,
        "}",
        definition(driver, "static int clk_rpmh_prepare("),
        definition(driver, "static void clk_rpmh_unprepare("),
        PROVIDER_CASES,
    ]
    source = tmp / "provider.c"
    source.write_text("\n".join(pieces))
    subprocess.run(
        [
            *cc,
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "-UNDEBUG",
            "-I",
            str(here),
            str(source),
            "-o",
            str(tmp / "provider"),
        ],
        check=True,
    )
    subprocess.run([str(tmp / "provider")], check=True)


def replay(kernel, tmp):
    here = Path(__file__).resolve().parent
    qcom = tmp / "drivers/soc/qcom"
    qcom.mkdir(parents=True)
    public = tmp / "include/soc/qcom/rpmh.h"
    public.parent.mkdir(parents=True)
    for file in (
        public,
        qcom / "rpmh.c",
        qcom / "rpmh-internal.h",
        qcom / "rpmh-rsc.c",
    ):
        shutil.copyfile(kernel / file.relative_to(tmp), file)
    subprocess.run(
        ["patch", "-s", "-f", "--fuzz=0", "-p1", "-i", str(here / "transport.patch")],
        cwd=tmp,
        check=True,
    )
    rpmh = (qcom / "rpmh.c").read_text()
    rsc = (qcom / "rpmh-rsc.c").read_text()
    internal = (qcom / "rpmh-internal.h").read_text()
    tcs = (kernel / "include/soc/qcom/tcs.h").read_text()
    assert "EXPORT_SYMBOL_GPL(rpmh_try_write_active)" not in rpmh
    assert "EXPORT_SYMBOL(rpmh_try_write_active)" not in rpmh
    pieces = [
        PREAMBLE,
        next(
            line
            for line in tcs.splitlines()
            if line.startswith("#define MAX_RPMH_PAYLOAD")
        ),
        definition(tcs, "enum rpmh_state {"),
        definition(tcs, "struct tcs_cmd {"),
        definition(tcs, "struct tcs_request {"),
        definition(internal, "struct rpmh_request {"),
        definition(rpmh, "struct cache_req {"),
        definition(rpmh, "void rpmh_tx_done("),
        definition(rpmh, "static struct cache_req *__find_req("),
        definition(rpmh, "static struct cache_req *cache_rpm_request("),
        definition(rpmh, "static int __fill_rpmh_msg("),
        definition(rpmh, "int rpmh_cache_active("),
        FAKE_RSC,
        *(line for line in rsc.splitlines() if line.startswith("#define CMD_MSGID_")),
        definition(rsc, "static void __tcs_buffer_write("),
        definition(rsc, "int rpmh_rsc_send_data("),
        definition(rpmh, "int rpmh_try_write_active("),
        CASES,
    ]
    source = tmp / "replay.c"
    source.write_text("\n".join(pieces))
    cc = shlex.split(os.environ.get("CC", "cc"))
    subprocess.run(
        [
            *cc,
            "-std=c11",
            "-Wall",
            "-Werror",
            "-UNDEBUG",
            str(source),
            "-o",
            str(tmp / "test"),
        ],
        check=True,
    )
    subprocess.run([str(tmp / "test")], check=True)
    provider(kernel, tmp, cc)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="rpmh-") as directory:
        replay(Path(sys.argv[1]), Path(directory))
    print("RPMh transport and clock provider replays passed")
