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
struct device_node { const char *compatible; struct device_node *parent; };
struct driver { const char *name; };
struct device { struct device *parent; void *data; struct device_node *of_node; struct driver *driver; };
struct list_head { struct list_head *entry; };
typedef int spinlock_t;
#define FIELD_GET(mask,value) (((value)&(mask)) >> __builtin_ctz(mask))
#define GENMASK(hi,lo) (((1U<<((hi)+1))-1U) & ~((1U<<(lo))-1U))
#define dev_get_drvdata(dev) ((dev)->data)
#define complete(done) assert(++(done)->calls == 1)
#define container_of(p,t,f) ((t *)((char *)(p) - offsetof(t,f)))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define PTR_ERR(p) ((int)(intptr_t)(p))
static int PTR_ERR_OR_ZERO(void *p) { return IS_ERR(p) ? PTR_ERR(p) : 0; }
#define cache_entry(h) container_of((h)->entry, struct cache_req, list)
#define list_for_each_entry(p,h,f) for ((p)=(h)->entry ? cache_entry(h) : NULL; (p); (p)=NULL)
#define list_add_tail(l,h) do { assert(!(h)->entry); \
    (h)->entry = (l); } while (0)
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
#define kzalloc(n,gfp) alloc(n)
#define init_completion(done) ((done)->calls=0)
#define RPMH_TIMEOUT_MS 1000
#define wait_for_completion_timeout(c,t) ((c)->calls ? (t) : 0)
#define WARN_ON(x) assert(!(x))
#define pr_err(...) abort()
#define DECLARE_COMPLETION_ONSTACK(name) struct completion name = {}
#define kzalloc_obj(obj,gfp) alloc(sizeof(obj))
static void kfree(void *p) { assert(live-- > 0); free(p); }
"""

FAKE_RSC = r"""
struct tcs_group {
    int type, offset, num_tcs;
    const struct tcs_request *req[1];
};
struct rsc_drv {
    int lock;
    struct rpmh_ctrlr client;
    struct tcs_group tcs[ACTIVE_TCS + 1];
    int id;
    const char *name;
    struct device *dev;
    bool busy;
    int regs[4];
};
enum { OFFSET = 0 };
static int claims, waits, triggers, blocked, group_error;
static bool immediate, legacy, machine = true;
static int refs;
static int slave = CMD_DB_HW_VRM;
static u32 base = 0x42900;
static struct driver clk_driver = { "clk-rpmh" }, rpmh_driver = { "rpmh" };
static struct device_node apps = { "qcom,rpmh-rsc" };
static struct device_node clock_node = { "qcom,sm8250-rpmh-clk", &apps };
static bool of_machine_is_compatible(const char *s)
{
    assert(!strcmp(s, "oneplus,instantnoodle"));
    return machine;
}
static bool of_device_is_compatible(struct device_node *d, const char *s)
{
    return !strcmp(d->compatible, s);
}
static struct device_node *of_find_node_by_path(const char *s)
{
    ++refs;
    if (!strcmp(s, "/soc@0/rsc@18200000"))
        return &apps;
    assert(!strcmp(s, "/soc@0/rsc@18200000/clock-controller"));
    return &clock_node;
}
static void of_node_put(struct device_node *n) { assert(n && --refs == 0); }
static u32 cmd_db_read_addr(const char *s) { assert(!strcmp(s,"lnbclka3")); return base; }
static int cmd_db_read_slave_id(const char *s) { assert(!strcmp(s,"lnbclka3")); return slave; }
#define ctrlr_to_drv(ctrlr) container_of(ctrlr, struct rsc_drv, client)
#define find_slots(t,m,id,index) (abort(), -1)
static struct completion done;
static struct rsc_drv drv = { .tcs[ACTIVE_TCS].num_tcs = 2, .name = "apps_rsc", .id = 2 };
static struct device parent = { .data = &drv, .of_node = &apps, .driver = &rpmh_driver };
static struct device dev = { .parent = &parent, .of_node = &clock_node, .driver = &clk_driver };

#define might_sleep() ((void)0)
#define get_tcs_for_msg(d,m) (group_error ? ERR_PTR(-EINVAL) : &(d)->tcs[ACTIVE_TCS])
#define set_bit(id,unused) do { assert((id)==OFFSET && !drv->busy); drv->busy=true; } while (0)
#define wait_event_lock_irq(queue,cond,lock) do { ++waits; assert(cond); } while (0)
#define write_tcs_reg_sync(...) abort()
#define enable_tcs_irq(...) abort()
static int claim_tcs_for_req(struct rsc_drv *d, struct tcs_group *t,
                             const struct tcs_request *msg)
{
    ++claims;
    assert(d->lock && !d->client.cache_lock && t == &d->tcs[ACTIVE_TCS]);
    return blocked || d->busy ? -EBUSY : OFFSET;
}
static void irq(void)
{
    assert(!drv.lock && drv.busy);
    drv.busy = false;
    rpmh_tx_done(drv.tcs[ACTIVE_TCS].req[0]);
    drv.tcs[ACTIVE_TCS].req[0] = NULL;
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
    const struct tcs_request *m = d->tcs[ACTIVE_TCS].req[0];
    assert(!d->lock && d->busy && id == OFFSET && !j && writes == 3);
    assert(state == RPMH_ACTIVE_ONLY_STATE && m->num_cmds == 1 && !m->is_read);
    if (legacy)
        return;
    assert(m->wait_for_compl && m->cmds == cmd && !cmd->wait);
    assert(cache_entry(&d->client.cache)->wake_val == cmd->data);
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
static void check_routing(void)
{
    struct device_node other = { .compatible = "qcom,rpmh-rsc" };
    struct tcs_cmd cmd = { .addr = 0x42904, .data = 1 };
    struct rpmh_ctrlr *client = &drv.client;

    drv.dev = &parent;
    assert(!rpmh_reserve_bb3(&drv, &other));
    assert(rpmh_reserve_bb3(&drv, &apps));
#define REJECT(change, restore) do { change; \
    assert(!rpmh_reserve_bb3(&drv, &apps)); restore; } while (0)
    REJECT(machine = false, machine = true);
    REJECT(drv.name = "other", drv.name = "apps_rsc");
    REJECT(drv.id = 1, drv.id = 2);
    REJECT(drv.tcs[ACTIVE_TCS].num_tcs = 0, drv.tcs[ACTIVE_TCS].num_tcs = 2);
    REJECT(drv.tcs[ACTIVE_TCS].offset = 1, drv.tcs[ACTIVE_TCS].offset = 0);
    REJECT(base = 0x42800, base = 0x42900);
    REJECT(slave = 0, slave = CMD_DB_HW_VRM);
#undef REJECT
    assert(rpmh_try_write_active(&dev, &cmd, &done) == -ENODEV);
    assert(!rpmh_bb3_conflict(client, &(struct tcs_request){.num_cmds = 1, .cmds = &cmd}));
    client->reserve_bb3 = rpmh_reserve_bb3(&drv, &apps);
    assert(client->reserve_bb3 && !refs);
#define REJECT(change, restore, error) do { change; \
    assert(rpmh_try_write_active(&dev, &cmd, &done) == error); restore; } while (0)
    REJECT(dev.of_node = &other, dev.of_node = &clock_node, -ENODEV);
    REJECT(dev.driver = NULL, dev.driver = &clk_driver, -ENODEV);
    REJECT(parent.driver = &clk_driver, parent.driver = &rpmh_driver, -ENODEV);
    REJECT(parent.of_node = &other, parent.of_node = &apps, -ENODEV);
    REJECT(drv.dev = &dev, drv.dev = &parent, -ENODEV);
    REJECT(cmd.addr = 0x42900, cmd.addr = 0x42904, -EINVAL);
    REJECT(cmd.addr = 0x42304, cmd.addr = 0x42904, -EINVAL);
    REJECT(cmd.data = 2, cmd.data = 1, -EINVAL);
    REJECT(cmd.wait = 1, cmd.wait = 0, -EINVAL);
#undef REJECT
    assert(!refs && !live && !claims && !triggers && !waits);
}
static void check_legacy(void)
{
    struct tcs_cmd cmd[] = { { .addr = 0x42304 }, { .addr = 0x42904 } };
    u32 batches[] = {1, 1, 0}, pair[] = {2, 0};
    struct rpmh_ctrlr *client = &drv.client;
    struct tcs_request msg = { .state = RPMH_ACTIVE_ONLY_STATE, .cmds = cmd, .num_cmds = 2 };
    for (int state = RPMH_SLEEP_STATE; state <= RPMH_ACTIVE_ONLY_STATE; state++) {
        for (int i = 0; i < 16; i++) {
            cmd[1].addr = 0x42900 + i;
            assert(rpmh_write(&dev, state, cmd, 2) == -EBUSY);
            assert(rpmh_write_async(&dev, state, cmd, 2) == -EBUSY);
            assert(rpmh_write_batch(&dev, state, cmd, batches) == -EBUSY);
            assert(rpmh_write_batch(&dev, state, cmd, pair) == -EBUSY);
            assert(rpmh_rsc_send_data(&drv, &msg, false) == -EBUSY);
            assert(rpmh_rsc_write_ctrl_data(&drv, &msg) == -EBUSY);
            assert(!client->cache.entry && !client->dirty && !client->batch_cache.entry);
            assert(!live && !claims && !triggers && !waits);
        }
    }
    u32 too_many[] = {1, MAX_RPMH_PAYLOAD + 1, 0};
    assert(rpmh_write_batch(&dev, RPMH_SLEEP_STATE, cmd, too_many) == -EINVAL);
    assert(!live && !client->dirty && !client->batch_cache.entry);
    for (u32 addr = 0x428ff; addr <= 0x42910; addr += 17) {
        cmd[1].addr = addr;
        assert(!rpmh_bb3_conflict(client, &msg));
    }
    cmd[1].addr = 0x42904;
    group_error = 1;
    /* Reads reach the transport and skip the cache even on the reserved clock. */
    assert(rpmh_read(&dev, cmd + 1) == -EINVAL);
    assert(!client->cache.entry);
    group_error = 0;
}
int main(void)
{
    struct tcs_cmd cmd = { .addr = 0x42904, .data = 1 };
    struct cache_req *cached;
    for (int reg = 0; reg < 4; reg++)
        drv.regs[reg] = reg;
    check_routing();
    check_legacy();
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
    drv.tcs[ACTIVE_TCS].type = ACTIVE_TCS + 1;
    assert(rpmh_try_write_active(&dev, &cmd, &done) == -EOPNOTSUPP);
    drv.tcs[ACTIVE_TCS].type = ACTIVE_TCS;
    assert(!claims && !live && !drv.lock && !drv.client.cache.entry);

    blocked = 1;
    assert(rpmh_try_write_active(&dev, &cmd, &done) == -EBUSY);
    blocked = 0;
    assert(claims == 1 && !live && !drv.client.cache.entry);
    fail_alloc = 2;
    assert(rpmh_try_write_active(&dev, &cmd, &done) == -ENOMEM);
    assert(claims == 2 && !live && !drv.client.cache.entry);
    assert(!drv.lock && !drv.client.cache_lock && !drv.busy && !drv.tcs[ACTIVE_TCS].req[0]);
    assert(!triggers && !done.calls && !waits);

    /* A late completion after the caller has stopped waiting. */
    assert(!rpmh_try_write_active(&dev, &cmd, &done));
    cmd.data = 0;
    assert(drv.tcs[ACTIVE_TCS].req[0]->cmds->data == 1);
    cached = cache_entry(&drv.client.cache);
    assert(live == 2 && cached->wake_val == 1 && cached->sleep_val == UINT_MAX);
    assert(!drv.client.dirty && !done.calls && triggers == 1 && claims == 3);
    /* A competing wake write cannot change an outstanding active vote. */
    assert(rpmh_write_async(&dev, RPMH_WAKE_ONLY_STATE, &cmd, 1) == -EBUSY);
    assert(cached->wake_val == 1 && !done.calls && claims == 3 && live == 2);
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

    /* Legacy paths on an unrelated resource and on an unreserved RSC. */
    kfree(cached);
    drv.client.cache.entry = NULL;
    legacy = true;
    u32 one[] = {1, 0};
    for (int target = 1; target >= 0; target--) {
        drv.client.reserve_bb3 = target;
        cmd.addr = target ? 0x42304 : 0x42904;
        assert(!rpmh_write(&dev, RPMH_ACTIVE_ONLY_STATE, &cmd, 1));
        assert(!rpmh_write_async(&dev, RPMH_ACTIVE_ONLY_STATE, &cmd, 1));
        assert(!rpmh_write_batch(&dev, RPMH_ACTIVE_ONLY_STATE, &cmd, one));
        assert(!rpmh_write_batch(&dev, RPMH_SLEEP_STATE, &cmd, one));
        assert(drv.client.batch_cache.entry && cache_entry(&drv.client.cache)->addr == cmd.addr);
        kfree(drv.client.batch_cache.entry);
        kfree(cache_entry(&drv.client.cache));
        drv.client.batch_cache.entry = NULL;
        drv.client.cache.entry = NULL;
    }
    assert(waits == 6 && triggers == 8 && !live && !refs && !drv.lock && !drv.client.cache_lock);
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
    db = (kernel / "drivers/soc/qcom/cmd-db.c").read_text()
    header = (kernel / "include/soc/qcom/cmd-db.h").read_text()
    groups = (kernel / "include/dt-bindings/soc/qcom,rpmh-rsc.h").read_text()
    probe = definition(rsc, "static int rpmh_rsc_probe(")
    assert (
        probe.index("drv->client.reserve_bb3 = rpmh_reserve_bb3(drv, dn);")
        < probe.index("dev_set_drvdata(")
        < probe.index("devm_of_platform_populate(")
    )
    pieces = [
        PREAMBLE,
        definition(header, "enum cmd_db_hw_type {"),
        *(
            line
            for line in db.splitlines()
            if line.startswith(("#define SLAVE_ID(", "#define VRM_ADDR("))
        ),
        definition(db, "bool cmd_db_match_resource_addr("),
        rpmh[
            rpmh.index("#define DEFINE_RPMH_MSG_ONSTACK") : rpmh.index(
                "#define ctrlr_to_drv"
            )
        ],
        definition(internal, "struct rpmh_ctrlr {"),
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
        next(
            line
            for line in groups.splitlines()
            if line.startswith("#define ACTIVE_TCS")
        ),
        FAKE_RSC,
        definition(rpmh, "static struct rpmh_ctrlr *get_rpmh_ctrlr("),
        definition(rpmh, "bool rpmh_bb3_conflict("),
        definition(rsc, "static bool rpmh_reserve_bb3("),
        *(line for line in rsc.splitlines() if line.startswith("#define CMD_MSGID_")),
        definition(rsc, "static void __tcs_buffer_write("),
        definition(rsc, "int rpmh_rsc_send_data("),
        definition(rpmh, "int rpmh_try_write_active("),
        definition(rsc, "int rpmh_rsc_write_ctrl_data("),
        definition(rpmh, "static int __rpmh_write("),
        definition(rpmh, "int rpmh_write_async("),
        definition(rpmh, "int rpmh_write("),
        definition(rpmh, "int rpmh_read("),
        definition(rpmh, "struct batch_cache_req {"),
        definition(rpmh, "static void cache_batch("),
        definition(rpmh, "int rpmh_write_batch("),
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
