#!/usr/bin/env python3
"""Exercise the actual RX control and wire format with an acknowledging DSP."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--source", type=Path, required=True)
parser.add_argument("--header", type=Path, required=True)
args = parser.parse_args()
source = args.source.read_text()
start = source.index("/* -1 means")
end = source.index("static int audio_reset(", start)
control = source[start:end]
shim = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint16_t __le16;
typedef uint32_t __le32;
#define __packed __attribute__((packed))
#define static_assert _Static_assert
#define cpu_to_le16(x) (x)
#define cpu_to_le32(x) (x)
#define READ_ONCE(x) (x)
#define module_param(...)
#define DIV_ROUND_CLOSEST(n, d) (((n) + (d) / 2) / (d))
#define APR_HDR_SIZE 20
struct apr_hdr { uint16_t hdr_field, pkt_size; uint8_t ports[12]; uint32_t opcode; } __packed;
struct q6voice_session { int unused; };
static struct q6voice_session session;
static struct q6voice_session *cvp = &session;
static bool active = true, registered = true, dynamic_registered = true, invalidated;
static unsigned int memory_handle;
static int stream_lock;
static void mutex_lock(int *lock) { assert(!*lock); *lock = 1; }
static void mutex_unlock(int *lock) { assert(*lock); *lock = 0; }
static unsigned int commands, fail_at, reset_at, lost_reply_at;
static bool dsp_muted;
static unsigned int dsp_step;
static uint32_t last_opcode;
static int q6voice_common_send(struct q6voice_session *s, struct apr_hdr *hdr) {
  const uint8_t *p = (const void *)(hdr + 1);
  assert(s == &session);
  ++commands;
  last_opcode = hdr->opcode;
  /* Both commands must target RX alone, with a 20 ms ramp. */
  assert(p[0] == 1 && p[1] == 0);
  if (hdr->opcode == 0x112c2) {
    assert(hdr->pkt_size == APR_HDR_SIZE + 8);
    assert(p[2] <= 8 && !p[3] && !p[4] && !p[5]);
    assert(p[6] == 20 && !p[7]);
  } else {
    assert(hdr->opcode == 0x1138b && hdr->pkt_size == APR_HDR_SIZE + 6);
    assert(p[2] <= 1 && !p[3] && p[4] == 20 && !p[5]);
  }
  if (commands == reset_at) invalidated = true;
  if (commands == fail_at) return -EIO;
  if (hdr->opcode == 0x112c2) dsp_step = p[2];
  else dsp_muted = p[2];
  if (commands == lost_reply_at) return -ETIMEDOUT;
  return 0;
}
"""
tests = r"""
static int set(unsigned int volume) {
  return stream_set_rx_volume(&memory_handle, volume);
}
int main(void) {
  /* Regression: the lowest calibrated gain still carries speech. */
  assert(!set(0));
  assert(dsp_muted);
  unsigned int before = commands;
  assert(!set(0) && commands == before);
  /* 1% rounds to the same gain step as the old 0%; it must unmute. */
  assert(!set(1) && !dsp_muted && dsp_step == 8);
  before = commands;
  assert(!set(1) && commands == before);
  assert(!set(100) && !dsp_muted && dsp_step == 0);
  assert(!set(0) && dsp_muted);
  /* A failed gain change must not unmute. Retry gain, then unmute. */
  fail_at = commands + 1;
  assert(set(50) == -EIO && dsp_muted && dsp_step == 0);
  fail_at = 0;
  assert(!set(50) && !dsp_muted && dsp_step == 4);
  assert(!set(0) && dsp_muted);
  /* Successful gain followed by failed unmute: retry only unmute. */
  fail_at = commands + 2;
  assert(set(100) == -EIO && dsp_muted && dsp_step == 0);
  before = commands;
  fail_at = 0;
  assert(!set(100) && !dsp_muted && commands == before + 1);
  assert(last_opcode == 0x1138b);
  fail_at = commands + 1;
  assert(set(0) == -EIO && !dsp_muted);
  fail_at = 0;
  assert(!set(0) && dsp_muted);
  /* An accepted command with a lost reply invalidates the old cache. */
  lost_reply_at = commands + 1;
  assert(set(100) == -ETIMEDOUT && !dsp_muted);
  lost_reply_at = 0;
  assert(!set(0) && dsp_muted);
  assert(!set(100) && !dsp_muted);
  lost_reply_at = commands + 1;
  assert(set(50) == -ETIMEDOUT && dsp_step == 4);
  lost_reply_at = 0;
  assert(!set(100) && dsp_step == 0);
  assert(!set(0) && dsp_muted);
  before = commands;
  assert(set(101) == -EINVAL && commands == before);
  assert(stream_set_rx_volume(NULL, 0) == -EINVAL && commands == before);
  invalidated = true;
  assert(set(0) == -ESHUTDOWN && commands == before);
  invalidated = false;
  registered = false;
  assert(set(0) == -ESHUTDOWN && commands == before);
  registered = true;
  /* Reset after a gain acknowledgment must not send unmute. */
  reset_at = commands + 1;
  assert(set(50) == -ESHUTDOWN && dsp_muted && commands == before + 1);
  assert(rx_volume_result == -ESHUTDOWN);
  puts("PASS: RX zero mute, positive gain/unmute order, coalescing, wire layout, failures and reset");
}
"""
with tempfile.TemporaryDirectory(
    prefix="voice-volume-", dir=os.environ.get("TMPDIR", "/dev/shm")
) as directory:
    root = Path(directory)
    cfile = root / "test.c"
    cfile.write_text(shim + args.header.read_text() + control + tests)
    subprocess.run(
        [
            "cc",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-sign-compare",
            "-fsanitize=address,undefined",
            "-g",
            str(cfile),
            "-o",
            str(root / "test"),
        ],
        check=True,
    )
    subprocess.run([str(root / "test")], check=True)
