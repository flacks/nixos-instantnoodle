#!/usr/bin/env python3
"""Exercise the actual UCM volume parser and synthesized mixer path."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]) / "spa/plugins/alsa/acp/alsa-ucm.c"
text = source.read_text()


def function(name):
    start = text.index(name + "(")
    start = text.rfind("\nstatic ", 0, start) + 1
    body = text.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


program = r"""
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { long volume_limit; int switch_use, volume_use; } pa_alsa_element;
typedef struct { pa_alsa_element *elements; pa_alsa_element master; } pa_alsa_path;
typedef int pa_alsa_direction_t;
typedef struct {
    char *mixer_elem, *master_elem, *master_type;
    long volume_limit;
} pa_alsa_ucm_volume;
#define PA_ALSA_SWITCH_MUTE 1
#define PA_ALSA_VOLUME_MERGE 2
#define pa_log_warn(...) ((void)0)

static int pa_atol(const char *s, long *result) {
    char *end;
    errno = 0;
    long n = strtol(s, &end, 10);
    if (errno || end == s || *end) return -1;
    *result = n;
    return 0;
}
static pa_alsa_path *pa_alsa_path_synthesize(const char *element, int direction) {
    if (!element) return NULL;
    pa_alsa_path *p = calloc(1, sizeof(*p));
    p->elements = calloc(1, sizeof(*p->elements));
    p->elements->volume_limit = -1;
    p->master.volume_limit = -1;
    return p;
}
static pa_alsa_element *pa_alsa_element_get(pa_alsa_path *p, const char *name, int create) {
    return &p->master;
}
#define false 0
"""
program += function("ucm_parse_volume_limit") + "\n"
program += function("ucm_synthesize_volume_path") + "\n"
program += r"""
int main(void) {
    assert(ucm_parse_volume_limit(NULL) == -1);
    assert(ucm_parse_volume_limit("108") == 108);
    assert(ucm_parse_volume_limit("0") == 0);
    assert(ucm_parse_volume_limit("-1") == -1);
    assert(ucm_parse_volume_limit("bad") == -1);
    assert(ucm_parse_volume_limit("108x") == -1);
    assert(ucm_parse_volume_limit("999999999999999999999999") == -1);
    for (int direction = 0; direction < 2; direction++) {
        for (int limit = -1; limit <= 108; limit += 109) {
            pa_alsa_ucm_volume v = { "TX_DEC0", "VoiceMMode1", NULL, limit };
            pa_alsa_path *p = ucm_synthesize_volume_path(&v, direction);
            assert(p && p->elements->volume_limit == limit);
            assert(p->master.volume_limit == -1);
            assert(p->master.switch_use == PA_ALSA_SWITCH_MUTE);
            assert(p->master.volume_use == PA_ALSA_VOLUME_MERGE);
            free(p->elements);
            free(p);
        }
    }
    pa_alsa_ucm_volume missing = {0};
    assert(!ucm_synthesize_volume_path(&missing, 0));
    puts("PASS: UCM optional volume limits, invalid input, both directions and independent master mute");
}
"""

with tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR", "/dev/shm")) as scratch:
    root = Path(scratch)
    (root / "test.c").write_text(program)
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            str(root / "test.c"),
            "-o",
            str(root / "test"),
        ],
        check=True,
    )
    # Some host tmpfs mounts are noexec; the build directory need not be.
    subprocess.run([str(root / "test")], check=True)
