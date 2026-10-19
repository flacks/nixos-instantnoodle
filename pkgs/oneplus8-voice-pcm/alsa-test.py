#!/usr/bin/env python3
"""Exercise the endpoint's actual C against ALSA and DSP boundary faults."""

import argparse
import os
import re
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--source", type=Path, default=Path(__file__).with_name("alsa.c"))
parser.add_argument("--headers", required=True, type=Path)
parser.add_argument("--work-dir", type=Path, default=Path("/dev/shm"))
args = parser.parse_args()

shim = r"""
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned long snd_pcm_uframes_t;
typedef long snd_pcm_sframes_t;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
struct device { int unused; };
struct platform_device { struct device dev; };
struct module { int unused; };
static struct module this_module;
#define THIS_MODULE (&this_module)
#define module_param(...)
#define MODULE_PARM_DESC(...)
#define BIT_ULL(n) (1ULL << (n))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define ERR_PTR(n) ((void *)(intptr_t)(n))
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define min_t(type, a, b) ((type)(a) < (type)(b) ? (type)(a) : (type)(b))
#define SNDRV_PCM_STREAM_PLAYBACK 0
#define SNDRV_PCM_STREAM_CAPTURE 1
#define SNDRV_PCM_INFO_INTERLEAVED 1
#define SNDRV_PCM_INFO_MMAP 2
#define SNDRV_PCM_INFO_MMAP_VALID 4
#define SNDRV_PCM_INFO_BLOCK_TRANSFER 8
#define SNDRV_PCM_FMTBIT_S16_LE 1
#define SNDRV_PCM_RATE_16000 1
#define SNDRV_PCM_HW_PARAM_PERIODS 1
#define SNDRV_PCM_STATE_RUNNING 1
#define SNDRV_PCM_STATE_XRUN 2
#define SNDRV_PCM_STATE_PREPARED 3
#define SNDRV_PCM_STATE_DRAINING 4
#define SNDRV_PCM_TRIGGER_START 1
#define SNDRV_PCM_TRIGGER_STOP 2
#define SNDRV_PCM_TRIGGER_SUSPEND 3
typedef pthread_mutex_t spinlock_t;
struct mutex { pthread_mutex_t lock; };
static _Thread_local int stream_depth, buffer_depth;
static void mutex_init(struct mutex *m) { assert(!pthread_mutex_init(&m->lock, NULL)); }
static void mutex_lock(struct mutex *m) { assert(!pthread_mutex_lock(&m->lock)); }
static void mutex_unlock(struct mutex *m) { assert(!pthread_mutex_unlock(&m->lock)); }
static void spin_lock_init(spinlock_t *m) { assert(!pthread_mutex_init(m, NULL)); }
#define spin_lock_irqsave(m, f) do { (f) = 0; assert(!pthread_mutex_lock(m)); ++buffer_depth; } while (0)
#define spin_unlock_irqrestore(m, f) do { (void)(f); --buffer_depth; assert(!pthread_mutex_unlock(m)); } while (0)
struct work_struct { int unused; };
struct delayed_work { struct work_struct work; bool pending; void (*fn)(struct work_struct *); };
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - __builtin_offsetof(type, member)))
#define to_delayed_work(w) container_of(w, struct delayed_work, work)
#define INIT_DELAYED_WORK(w, f) do { (w)->pending = false; (w)->fn = (f); } while (0)
#define msecs_to_jiffies(n) (n)
static void schedule_delayed_work(struct delayed_work *w, int delay) {
  assert(delay == 20); w->pending = true;
}
static void cancel_delayed_work(struct delayed_work *w) { w->pending = false; }
struct snd_pcm_hardware {
  unsigned info, formats, rates, rate_min, rate_max, channels_min, channels_max;
  unsigned buffer_bytes_max, period_bytes_min, period_bytes_max, periods_min, periods_max;
};
struct snd_pcm_runtime {
  struct snd_pcm_hardware hw;
  unsigned char *dma_area;
  unsigned dma_bytes;
  int state;
  snd_pcm_sframes_t available;
};
struct snd_pcm_substream {
  struct snd_pcm_runtime *runtime;
  void *chip;
  int stream, periods, xruns;
  pthread_mutex_t lock;
};
struct snd_card { int unused; };
struct snd_pcm_ops {
  int (*open)(struct snd_pcm_substream *);
  int (*close)(struct snd_pcm_substream *);
  int (*hw_free)(struct snd_pcm_substream *);
  int (*prepare)(struct snd_pcm_substream *);
  int (*trigger)(struct snd_pcm_substream *, int);
  int (*sync_stop)(struct snd_pcm_substream *);
  snd_pcm_uframes_t (*pointer)(struct snd_pcm_substream *);
};
#define snd_pcm_substream_chip(s) ((s)->chip)
#define snd_pcm_lib_buffer_bytes(s) ((s)->runtime->dma_bytes)
#define bytes_to_frames(r, n) ((void)(r), (n) / 2)
#define frames_to_bytes(r, n) ((void)(r), (n) * 2)
#define snd_pcm_running(s) ((s)->runtime->state == SNDRV_PCM_STATE_RUNNING || \
  ((s)->stream == SNDRV_PCM_STREAM_PLAYBACK && (s)->runtime->state == SNDRV_PCM_STATE_DRAINING))
static snd_pcm_sframes_t snd_pcm_capture_hw_avail(struct snd_pcm_runtime *r) { return r->available; }
static snd_pcm_sframes_t snd_pcm_playback_hw_avail(struct snd_pcm_runtime *r) { return r->available; }
#define snd_pcm_stream_lock_irqsave(s, f) do { (f) = 0; assert(!buffer_depth && !stream_depth); assert(!pthread_mutex_lock(&(s)->lock)); ++stream_depth; } while (0)
#define snd_pcm_stream_unlock_irqrestore(s, f) do { (void)(f); --stream_depth; assert(!pthread_mutex_unlock(&(s)->lock)); } while (0)
/* ALSA reports 1 when applying the integer constraint changes the interval. */
static int constraint_error = 1;
static int snd_pcm_hw_constraint_integer(struct snd_pcm_runtime *r, int param) {
  assert(param == SNDRV_PCM_HW_PARAM_PERIODS); return constraint_error;
}
static int voice_trigger(struct snd_pcm_substream *s, int command);
static snd_pcm_uframes_t voice_pointer(struct snd_pcm_substream *s);
static void snd_pcm_stop(struct snd_pcm_substream *s, int state) {
  assert(stream_depth == 1 && !buffer_depth);
  s->runtime->state = state; ++s->xruns;
  assert(!voice_trigger(s, SNDRV_PCM_TRIGGER_STOP));
}
static void snd_pcm_stop_xrun(struct snd_pcm_substream *s) {
  unsigned long flags;
  snd_pcm_stream_lock_irqsave(s, flags);
  if (snd_pcm_running(s)) snd_pcm_stop(s, SNDRV_PCM_STATE_XRUN);
  snd_pcm_stream_unlock_irqrestore(s, flags);
}
static void snd_pcm_period_elapsed_under_stream_lock(struct snd_pcm_substream *s) {
  assert(stream_depth == 1 && !buffer_depth);
  assert(voice_pointer(s) < s->runtime->dma_bytes / 2);
  ++s->periods; s->runtime->available -= 320;
  if (s->runtime->state == SNDRV_PCM_STATE_DRAINING && s->runtime->available <= 0) {
    s->runtime->state = SNDRV_PCM_STATE_PREPARED;
    assert(!voice_trigger(s, SNDRV_PCM_TRIGGER_STOP));
  }
}
struct q6voice_session { int unused; };
struct q6voice_pcm {
  const struct q6voice_pcm_ops *ops;
  void *cookie;
  int error;
};
static int creates, starts, destroys, start_error, destroy_error, create_error;
static pthread_mutex_t worker_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t worker_cond = PTHREAD_COND_INITIALIZER;
static bool worker_active, worker_release, destroy_waiting;
static struct q6voice_pcm *q6voice_pcm_create(struct device *dev,
  struct q6voice_session *mvm, struct q6voice_session *cvp, u64 tag,
  unsigned rate, const struct q6voice_pcm_ops *ops, void *cookie);
static int q6voice_pcm_start(struct q6voice_pcm *p);
static int q6voice_pcm_destroy(struct q6voice_pcm *p);
static int q6voice_pcm_error(struct q6voice_pcm *p);
"""

boundary = r"""
static struct q6voice_pcm *q6voice_pcm_create(struct device *dev,
  struct q6voice_session *mvm, struct q6voice_session *cvp, u64 tag,
  unsigned rate, const struct q6voice_pcm_ops *ops, void *cookie) {
  assert(dev && mvm && cvp && tag == BIT_ULL(32) && rate == 16000);
  if (create_error) return ERR_PTR(create_error);
  struct q6voice_pcm *p = calloc(1, sizeof(*p)); assert(p);
  p->ops = ops; p->cookie = cookie; ++creates; return p;
}
static int q6voice_pcm_start(struct q6voice_pcm *p) {
  assert(p && p->ops); ++starts; return start_error;
}
static int q6voice_pcm_destroy(struct q6voice_pcm *p) {
  assert(!stream_depth && !buffer_depth);
  pthread_mutex_lock(&worker_lock);
  destroy_waiting = true; pthread_cond_broadcast(&worker_cond);
  while (worker_active) pthread_cond_wait(&worker_cond, &worker_lock);
  pthread_mutex_unlock(&worker_lock);
  ++destroys; p->ops = NULL; p->cookie = NULL;
  if (destroy_error) return destroy_error;
  free(p); return 0;
}
static int q6voice_pcm_error(struct q6voice_pcm *p) { return p->error; }
static struct voice_endpoint ep;
static struct platform_device audio;
static struct q6voice_session mvm, cvp;
static struct snd_pcm_runtime runtime[2];
static struct snd_pcm_substream stream[2];
static void setup(void) {
  endpoint = &ep; ep.audio = &audio;
  mutex_init(&ep.lock); spin_lock_init(&ep.buffer_lock);
  INIT_DELAYED_WORK(&ep.fault_work, voice_check_fault);
  for (int d = 0; d < 2; ++d) {
    runtime[d].dma_bytes = 2560; runtime[d].dma_area = calloc(1, 2560);
    assert(runtime[d].dma_area); runtime[d].available = 1280;
    runtime[d].state = SNDRV_PCM_STATE_PREPARED;
    stream[d] = (struct snd_pcm_substream){ .runtime = &runtime[d], .chip = &ep, .stream = d };
    assert(!pthread_mutex_init(&stream[d].lock, NULL));
  }
}
static void connect_call(void) {
  void *cookie = NULL;
  assert(!voice_connect(&audio.dev, &mvm, &cvp, &cookie));
  assert(cookie == &ep && ep.connected && !ep.owner);
}
static void begin(void) {
  connect_call();
  for (int d = 0; d < 2; ++d) {
    assert(!voice_pcm_ops.open(&stream[d]));
    assert(!voice_pcm_ops.prepare(&stream[d]));
    runtime[d].state = SNDRV_PCM_STATE_RUNNING;
    assert(!voice_pcm_ops.trigger(&stream[d], SNDRV_PCM_TRIGGER_START));
  }
  assert(creates == 1 && starts == 1 && ep.owner && ep.fault_work.pending);
}
static void cleanup(void) {
  destroy_error = 0;
  assert(!voice_disconnect(&ep));
  for (int d = 0; d < 2; ++d) {
    assert(!voice_pcm_ops.close(&stream[d]));
    free(runtime[d].dma_area);
    assert(!pthread_mutex_destroy(&stream[d].lock));
  }
  assert(!pthread_mutex_destroy(&ep.lock.lock));
  assert(!pthread_mutex_destroy(&ep.buffer_lock));
}
static void *held_capture(void *unused) {
  const struct q6voice_pcm_ops *ops = ep.owner->ops;
  void *cookie = ep.owner->cookie;
  unsigned char frame[640] = {};
  pthread_mutex_lock(&worker_lock);
  worker_active = true; pthread_cond_broadcast(&worker_cond);
  while (!worker_release) pthread_cond_wait(&worker_cond, &worker_lock);
  pthread_mutex_unlock(&worker_lock);
  ops->capture(cookie, frame, sizeof(frame));
  pthread_mutex_lock(&worker_lock);
  worker_active = false; pthread_cond_broadcast(&worker_cond);
  pthread_mutex_unlock(&worker_lock);
  return NULL;
}
static void *close_capture(void *unused) {
  assert(!voice_close(&stream[1])); return NULL;
}
int main(int argc, char **argv) {
  assert(argc == 2); int mode = atoi(argv[1]);
  setup();
  if (mode == 0) {
    assert(voice_open(&stream[0]) == -ENOTCONN && !ep.streams[0]);
    connect_call(); constraint_error = -EINVAL;
    assert(voice_open(&stream[0]) == -EINVAL && !ep.streams[0]);
    constraint_error = 0; cleanup(); return 0;
  }
  if (mode == 6 || mode == 7 || mode == 18) {
    connect_call(); assert(!voice_open(&stream[0]));
    if (mode == 6) create_error = -ENOMEM; else start_error = -EPROTO;
    if (mode == 18) destroy_error = -ETIMEDOUT;
    assert(voice_prepare(&stream[0]) == (mode == 6 ? -ENOMEM : -EPROTO));
    if (mode == 18) {
      assert(!ep.available && ep.retained && ep.owner && ep.mvm && ep.cvp);
      assert(!ep.owner->ops && !ep.owner->cookie);
      assert(voice_prepare(&stream[0]) == -ENOTCONN);
      assert(voice_close(&stream[0]) == -ETIMEDOUT && !ep.streams[0]);
      cleanup(); return 0;
    }
    assert(!ep.available && !ep.owner && destroys == (mode == 7));
    cleanup(); return 0;
  }
  begin();
  unsigned char frame[640], copy[640];
  memset(frame, 0xa5, sizeof(frame));
  if (mode == 1) {
    voice_capture(&ep, frame, 640);
    assert(!memcmp(runtime[1].dma_area, frame, 640) && stream[1].periods == 1);
    assert(voice_pointer(&stream[1]) == 320);
    memset(runtime[0].dma_area, 0x23, 2560); memset(copy, 0, sizeof(copy));
    voice_playback(&ep, copy, 640);
    for (unsigned i = 0; i < sizeof(copy); ++i) assert(copy[i] == 0x23);
    assert(!stream[0].periods && ep.pending && !ep.position[0]);
    voice_playback_done(&ep, 640);
    assert(stream[0].periods == 1 && !ep.pending && ep.position[0] == 640);
    ep.position[1] = 2400; runtime[1].available = 1280;
    voice_capture(&ep, frame, 640);
    assert(!memcmp(runtime[1].dma_area + 2400, frame, 160));
    assert(!memcmp(runtime[1].dma_area, frame + 160, 480));
    assert(ep.position[1] == 480);
  } else if (mode == 2 || mode == 3 || mode == 4) {
    runtime[0].available = mode == 2 ? 0 : mode == 3 ? -1 : 319;
    memset(copy, 0, sizeof(copy)); voice_playback(&ep, copy, 640);
    assert(stream[0].xruns == 1 && !ep.running[0] && !stream[0].periods);
    for (unsigned i = 0; i < sizeof(copy); ++i) assert(!copy[i]);
    runtime[1].available = 319; voice_capture(&ep, frame, 640);
    assert(stream[1].xruns == 1 && !ep.running[1]);
  } else if (mode == 5) {
    voice_capture(&ep, frame, 639);
    assert(stream[1].xruns == 1 && !stream[1].periods);
  } else if (mode == 8 || mode == 9 || mode == 10) {
    ep.owner->error = mode == 8 ? -ESHUTDOWN : mode == 9 ? -EPROTO : -EIO;
    if (mode == 10) destroy_error = -ETIMEDOUT;
    ep.fault_work.pending = false; ep.fault_work.fn(&ep.fault_work.work);
    assert(stream[0].xruns == 1 && stream[1].xruns == 1 && !ep.available);
    assert(!ep.fault_work.pending && destroys == 1);
    if (mode == 10) {
      assert(ep.retained && ep.owner && !ep.owner->ops && !ep.owner->cookie);
      assert(voice_prepare(&stream[0]) == -ENOTCONN);
    } else {
      assert(!ep.retained && !ep.owner);
      assert(!voice_prepare(&stream[0]) && creates == 2);
    }
  } else if (mode == 11) {
    pthread_t producer, closer;
    assert(!pthread_create(&producer, NULL, held_capture, NULL));
    pthread_mutex_lock(&worker_lock);
    while (!worker_active) pthread_cond_wait(&worker_cond, &worker_lock);
    pthread_mutex_unlock(&worker_lock);
    assert(!pthread_create(&closer, NULL, close_capture, NULL));
    pthread_mutex_lock(&worker_lock);
    while (!destroy_waiting) pthread_cond_wait(&worker_cond, &worker_lock);
    assert(ep.streams[1] == &stream[1] && runtime[1].dma_area);
    worker_release = true; pthread_cond_broadcast(&worker_cond);
    pthread_mutex_unlock(&worker_lock);
    assert(!pthread_join(closer, NULL) && !pthread_join(producer, NULL));
    assert(!ep.streams[1] && !ep.owner && !stream[1].periods);
    assert(stream[0].xruns == 1 && stream[1].xruns == 1);
  } else if (mode == 12) {
    destroy_error = -ETIMEDOUT;
    assert(voice_disconnect(&ep) == -ETIMEDOUT);
    assert(!ep.connected && ep.retained && ep.owner && ep.mvm && ep.cvp);
    assert(voice_close(&stream[0]) == -ETIMEDOUT && !ep.streams[0]);
    assert(voice_close(&stream[1]) == -ETIMEDOUT && !ep.streams[1]);
    assert(!ep.owner->ops && !ep.owner->cookie);
    assert(voice_open(&stream[0]) == -ENOTCONN);
    void *cookie = (void *)1;
    assert(voice_connect(&audio.dev, &mvm, &cvp, &cookie) == -EBUSY && !cookie);
  } else if (mode == 13) {
    assert(voice_trigger(&stream[0], -1) == -EINVAL);
    assert(!voice_trigger(&stream[0], SNDRV_PCM_TRIGGER_STOP));
    memset(copy, 0, sizeof(copy)); voice_playback(&ep, copy, 640);
    assert(!stream[0].periods);
    assert(!voice_pcm_ops.sync_stop(&stream[0]) && !ep.owner);
    assert(!ep.fault_work.pending && !ep.available);
    assert(voice_trigger(&stream[1], SNDRV_PCM_TRIGGER_START) == -ENOTCONN);
  } else if (mode == 14) {
    ep.fault_work.pending = false; ep.fault_work.fn(&ep.fault_work.work);
    assert(ep.fault_work.pending && ep.owner && !destroys);
    assert(!voice_pcm_ops.hw_free(&stream[0]) && !ep.owner);
    /* A fault watcher already dispatched before cancellation is harmless. */
    ep.fault_work.fn(&ep.fault_work.work);
    assert(!ep.fault_work.pending && destroys == 1);
  } else {
    assert(mode >= 15 && mode <= 17);
    runtime[0].state = SNDRV_PCM_STATE_DRAINING;
    runtime[0].available = mode == 15 ? 170 : mode == 16 ? 100 : 0;
    unsigned tail = runtime[0].available * 2;
    ep.queued = mode == 16 ? 2480 : 0;
    unsigned position = ep.queued;
    memset(runtime[0].dma_area, 0x49, 2560); memset(copy, 0, sizeof(copy));
    voice_playback(&ep, copy, 640);
    for (unsigned i = 0; i < sizeof(copy); ++i) assert(copy[i] == (i < tail ? 0x49 : 0));
    assert(!stream[0].periods && ep.pending && ep.position[0] == 0);
    assert(runtime[0].state == SNDRV_PCM_STATE_DRAINING);
    voice_playback_done(&ep, 640);
    assert(ep.position[0] == (position + 640) % 2560);
    assert(stream[0].periods == 1 && !stream[0].xruns && !ep.running[0]);
    assert(runtime[0].state == SNDRV_PCM_STATE_PREPARED);
  }
  cleanup();
}
"""

headers = "\n".join(
    re.sub(r"^#include.*\n", "", (args.headers / name).read_text(), flags=re.MULTILINE)
    for name in ("q6voice.h", "q6voice-pcm.h")
)
# Platform discovery and module registration are compiled by the native Kbuild check.
body = args.source.read_text().split("static int __init voice_endpoint_init", 1)[0]
body = re.sub(r"^#include.*\n", "", body, flags=re.MULTILINE)
with tempfile.TemporaryDirectory(prefix="voice-alsa-", dir=args.work_dir) as directory:
    root = Path(directory)
    cfile = root / "test.c"
    cfile.write_text(shim + headers + body + boundary)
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
            "-fsanitize=address,undefined",
            "-g",
            "-pthread",
            str(cfile),
            "-o",
            str(binary),
        ],
        check=True,
    )
    for mode in range(19):
        subprocess.run([str(binary), str(mode)], check=True, timeout=10)
    print(
        "PASS: 19 ALSA ring, drain, XRUN, fault, session and callback-drain scenarios"
    )
