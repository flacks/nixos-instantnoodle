#!/usr/bin/env python3
"""Check real owner/endpoint ordering when playback drain immediately closes."""

import argparse
import ast
import os
import re
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--source", required=True, type=Path)
parser.add_argument("--owner-fixture", required=True, type=Path)
parser.add_argument(
    "--alsa-fixture", type=Path, default=Path(__file__).with_name("alsa-test.py")
)
parser.add_argument("--endpoint", type=Path, default=Path(__file__).with_name("alsa.c"))
parser.add_argument("--work-dir", type=Path, default=Path("/dev/shm"))
args = parser.parse_args()


def literal(path, name):
    return next(
        ast.literal_eval(node.value)
        for node in ast.parse(path.read_text()).body
        if isinstance(node, ast.Assign)
        and any(isinstance(t, ast.Name) and t.id == name for t in node.targets)
    )


def strip_includes(body):
    return re.sub(r"^#include.*\n", "", body, flags=re.MULTILINE)


owner_shim = literal(args.owner_fixture, "shim")
owner_shim = re.sub(r"^enum q6voice_path_type.*\n", "", owner_shim, flags=re.MULTILINE)
alsa_shim = literal(args.alsa_fixture, "shim")
alsa_shim = (
    "typedef unsigned long snd_pcm_uframes_t;\ntypedef long snd_pcm_sframes_t;\n"
    "struct platform_device { struct device dev; };\n"
    "#define module_param(...)\n#define MODULE_PARM_DESC(...)\n"
    "#define min_t(type,a,b) ((type)(a) < (type)(b) ? (type)(a) : (type)(b))\n"
    "#undef spin_lock_init\n#undef spin_lock_irqsave\n#undef spin_unlock_irqrestore\n"
    "#undef container_of\n#define SNDRV_PCM_STREAM_PLAYBACK"
    + alsa_shim.split("#define SNDRV_PCM_STREAM_PLAYBACK", 1)[1].split(
        "struct q6voice_session {", 1
    )[0]
)
alsa_shim = alsa_shim.replace("struct work_struct { int unused; };\n", "")
alsa_shim = alsa_shim.replace(
    "  ++s->periods; s->runtime->available -= 320;",
    "  assert(consumed && !reported); reported = true;\n"
    "  ++s->periods; s->runtime->available -= 320;",
)
alsa_shim = alsa_shim.replace(
    "    assert(!voice_trigger(s, SNDRV_PCM_TRIGGER_STOP));",
    "    assert(!voice_trigger(s, SNDRV_PCM_TRIGGER_STOP));\n"
    "    assert(!pthread_create(&closer, NULL, close_after_drain, NULL));",
)
boundary = r"""
static bool consumed, reported;
static pthread_t closer;
static void *close_after_drain(void *unused);
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate_changed = PTHREAD_COND_INITIALIZER;
static bool cancel_entered;
static void cancel_gate(bool threaded) {
    if (!threaded) return;
    pthread_mutex_lock(&gate); cancel_entered = true;
    pthread_cond_broadcast(&gate_changed); pthread_mutex_unlock(&gate);
}
int q6cvp_host_pcm_start(struct q6voice_session *s, u32 handle,
    const struct q6cvp_host_pcm_tap *taps, unsigned count) {
    command_begin(); assert(s == &cvp && handle == 7 && count == 2);
    return 0;
}
int q6cvp_host_pcm_stop(struct q6voice_session *s) {
    command_begin(); assert(s == &cvp && !listener && cancels); return 0;
}
int q6cvp_host_pcm_push(struct q6voice_session *s,
    const struct q6cvp_host_pcm_buffer *b) {
    assert(s == &cvp && b->point == Q6CVP_HOST_PCM_TX && b->in_size == 640);
    assert(!consumed && !reported && !pushes);
    for (unsigned i = 0; i < 640; ++i)
        assert(pages[1]->bytes[2048+i] == (i < 200 ? 0x49 : 0));
    for (unsigned i = 16; i < 22; ++i) assert(!pages[1]->cpu[i]);
    ++pushes; return 0;
}
"""
cases = r"""
static struct voice_endpoint ep;
static struct platform_device audio;
static struct snd_pcm_runtime runtime;
static struct snd_pcm_substream stream;
static void *close_after_drain(void *unused) {
    assert(consumed && reported);
    assert(!voice_close(&stream)); return NULL;
}
static void handoff_playback(void *cookie, void *frame, size_t bytes) {
    voice_playback(cookie, frame, bytes);
    if (reported) {
        /* The application has closed before the owner could submit a new frame. */
        pthread_mutex_lock(&gate);
        while (!cancel_entered) pthread_cond_wait(&gate_changed, &gate);
        pthread_mutex_unlock(&gate);
    }
}
static const struct q6voice_pcm_ops integration_ops = {
    .owner = &endpoint_module, .capture = voice_capture,
    .playback = handoff_playback, .playback_done = voice_playback_done,
};
static void emit(u32 mask) {
    struct q6cvp_host_pcm_notify event = {
        .point = Q6CVP_HOST_PCM_TX, .mask = mask, .rate = 16000,
        .requested_size = 640, .in_address = ep.owner->dsp_address + 2048,
    };
    struct apr_resp_pkt packet = { .payload = &event };
    listener(listener_cookie, &packet);
}
static void *run_work(void *arg) {
    struct work_struct *work = arg;
    work->pending = false; work->fn(work); return NULL;
}
int main(void) {
    endpoint = &ep; ep.audio = &audio; ep.mvm = &mvm; ep.cvp = &cvp;
    ep.connected = true; ep.available = true; ep.running[0] = true;
    mutex_init(&ep.lock); spin_lock_init(&ep.buffer_lock);
    INIT_DELAYED_WORK(&ep.fault_work, voice_check_fault);
    audio.dev.driver = &audio;
    assert(!pthread_mutex_init(&audio.dev.lock, NULL));
    runtime.dma_area = calloc(1, 2560); assert(runtime.dma_area);
    memset(runtime.dma_area, 0x49, 2560);
    runtime.dma_bytes = 2560; runtime.available = 100;
    runtime.state = SNDRV_PCM_STATE_DRAINING;
    stream = (struct snd_pcm_substream){ .runtime = &runtime, .chip = &ep, .stream = 0 };
    assert(!pthread_mutex_init(&stream.lock, NULL)); ep.streams[0] = &stream;
    ep.owner = q6voice_pcm_create(&audio.dev, &mvm, &cvp, BIT_ULL(32), 16000,
                                &integration_ops, &ep);
    assert(!IS_ERR(ep.owner) && !q6voice_pcm_start(ep.owner));
    emit(Q6CVP_HOST_PCM_TICK); drain(&ep.owner->work);
    assert(pushes == 1 && ep.pending && !reported && !stream.periods);
    assert(runtime.state == SNDRV_PCM_STATE_DRAINING && !ep.position[0]);
    /* Only this DSP completion authorizes advancing the playback pointer. */
    consumed = true;
    emit(Q6CVP_HOST_PCM_TICK | Q6CVP_HOST_PCM_INPUT);
    struct work_struct *work = &ep.owner->work;
    work->threaded = true;
    assert(!pthread_create(&work->thread, NULL, run_work, work));
    pthread_mutex_lock(&gate);
    while (!cancel_entered) pthread_cond_wait(&gate_changed, &gate);
    pthread_mutex_unlock(&gate);
    assert(!pthread_join(closer, NULL));
    assert(consumed && reported && pushes == 1 && stream.periods == 1);
    assert(!stream.xruns && runtime.state == SNDRV_PCM_STATE_PREPARED);
    assert(!ep.owner && !ep.streams[0] && !ep.pending);
    assert(freed == 2 && unmaps == 2 && !audio.dev.refs);
    assert(!endpoint_module.refs && !pcm_module.refs && !listener && !notifier);
    free(runtime.dma_area);
}
"""

source = args.source / "sound/soc/qcom/qdsp6"
headers = "\n".join(
    strip_includes((source / name).read_text())
    for name in ("q6voice.h", "q6voice-pcm.h", "q6cvp.h")
)
owner = strip_includes((source / "q6voice-pcm.c").read_text())
endpoint = strip_includes(args.endpoint.read_text()).split(
    "static int __init voice_endpoint_init", 1
)[0]
with tempfile.TemporaryDirectory(
    prefix="voice-pcm-integration-", dir=args.work_dir
) as directory:
    root = Path(directory)
    cfile = root / "test.c"
    cfile.write_text(
        owner_shim
        + headers
        + boundary
        + owner
        + "\n#undef THIS_MODULE\n#define THIS_MODULE (&endpoint_module)\n"
        + alsa_shim
        + endpoint
        + cases
    )
    binary = root / "test"
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "-Wno-unused-variable",
            "-Wno-unused-const-variable",
            "-Wno-unused-function",
            "-fsanitize=address,undefined",
            "-g",
            "-pthread",
            str(cfile),
            "-o",
            str(binary),
        ],
        check=True,
    )
    subprocess.run([str(binary)], check=True, timeout=10)
    print(
        "PASS: DSP consumes the final playback tail before drain wakes immediate close"
    )
