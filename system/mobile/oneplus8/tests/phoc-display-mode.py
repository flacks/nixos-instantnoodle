"""Exercise the patched Phoc output paths using a mock wlroots mode list."""

from pathlib import Path
import os
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]).read_text()


def section(before, after):
    start = source.index(before)
    return source[start:source.index(after, start)]


head = section("  if (head->state.mode", "  oc->transform = head->state.transform")
restore = section("    /* The phone config supplies", "\n  } else {\n    const char *identifier")
select = section("static void\nphoc_output_state_set_mode ", "\n/**")
code = r"""
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

struct wlr_output_mode {
    int width, height, refresh;
    bool preferred;
    struct wlr_output_mode *next;
};
struct output { const char *name; struct wlr_output_mode *modes; };
typedef struct { struct output *wlr_output; } PhocOutput;
struct wlr_output_state { struct wlr_output_mode *selected; };
struct head { struct { struct wlr_output_mode *mode, custom_mode; } state; };
typedef struct {
    bool enable;
    int scale;
    struct { int width, height; float refresh_rate; } mode;
} PhocOutputConfig;
#define g_str_equal(a,b) (!strcmp(a,b))
#define phoc_output_get_identifier(s) ((s)->wlr_output->name)
#define phoc_desktop_get_saved_outputs_state(d,id) (assert(g_str_equal(id, "DSI-1")), persisted)
#define wl_list_for_each(m, list, link) for (m = *(list); m; m = m->next)
#define wl_list_empty(list) (!*(list))
#define wlr_output_state_set_mode(p,m) ((p)->selected = (m))
#define wlr_output_state_set_custom_mode(...) assert(0)
#define g_debug(...) ((void)0)
#define g_warning(...) assert(0)
static void save(struct head *head, PhocOutputConfig *oc) {
    /* HEAD */
}
static PhocOutputConfig boot(PhocOutput *self, PhocOutputConfig *output_config, PhocOutputConfig *persisted) {
    PhocOutputConfig restored;
    /* RESTORE */
    return *output_config;
}
/* SELECT */
int main(void) {
    struct wlr_output_mode slow = {1080,2400,60000,false,NULL};
    struct wlr_output_mode fast = {1080,2400,90000,true,&slow};
    struct output output = {"DSI-1",&fast};
    PhocOutput panel = {&output};
    struct wlr_output_state pending = {0};
    struct head head = {0};
    PhocOutputConfig file = {.enable = true, .scale = 2};
    PhocOutputConfig saved = {.enable = true, .scale = 3};
    assert(!boot(&panel,&file,NULL).mode.width);
    struct wlr_output_mode *sequence[] = {&slow,&fast,&slow};
    for (int i = 0; i < 3; i++) {
        head.state.mode = sequence[i];
        save(&head, &saved);
        PhocOutputConfig current = boot(&panel,&file,&saved);
        assert(current.scale == 2 && !file.mode.width);
        phoc_output_state_set_mode(&panel,&pending,&current);
        assert(pending.selected == sequence[i]);
    }
    output.name = "HDMI-A-1";
    assert(!boot(&panel,&file,&saved).mode.width);
    output.name = "DSI-1";
    fast.next = NULL;
    assert(!boot(&panel,&file,&saved).mode.width);
    fast.next = &slow;
    saved.enable = false;
    assert(!boot(&panel,&file,&saved).mode.width);
    saved.enable = true;
    head.state.mode = NULL;
    head.state.custom_mode = slow;
    save(&head, &saved);
    assert(saved.mode.refresh_rate == 60);
    file.mode = saved.mode;
    file.mode.refresh_rate = 90;
    assert(boot(&panel,&file,&saved).mode.refresh_rate == 90);
}
"""
code = code.replace("/* HEAD */", head).replace("/* RESTORE */", restore).replace("/* SELECT */", select)
with tempfile.TemporaryDirectory() as td:
    exe = Path(td) / "test"
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    "-x", "c", "-", "-lm", "-o", exe], input=code, text=True, check=True)
    subprocess.run([exe], check=True)
