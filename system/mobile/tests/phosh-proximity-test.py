#!/usr/bin/env python3
"""Exercise Phosh's actual proximity callbacks with delayed sensor replies.

The transport queue and fader drawing are stubs. These checks cover callback
ordering and ownership; they do not replace the native build or physical UAT.
"""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


def function(source, name):
    start = source.index("\n" + name + " (") + 1
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return "static void\n" + source[start:end] + "\n"


TYPES = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
typedef bool gboolean;
typedef void *gpointer;
typedef int GObject;
typedef int GCancellable;
typedef int GError;
typedef struct { bool success; } GAsyncResult;
typedef void GParamSpec;
typedef unsigned guint;
typedef int PhoshAudioManager;
typedef struct { const char *port; } GvcMixerStreamPort;
typedef struct { GvcMixerStreamPort port; } GvcMixerStream;
typedef struct { bool ready; GvcMixerStream *sink; } GvcMixerControl;
typedef void PhoshShell;
typedef void PhoshMonitor;
typedef void PhoshFader;
typedef struct { bool near, available; } PhoshSensorProxyManager;
typedef struct { bool active; } PhoshCallsManager;
"""

STUBS = r"""
typedef void (*GAsyncReadyCallback)(PhoshSensorProxyManager *, GAsyncResult *, gpointer);
static struct {
  GAsyncReadyCallback callback;
  PhoshProximity *self;
  bool claim;
} requests[32];
static unsigned head, tail, releases, claims, refs;
static GvcMixerStream output;
static GvcMixerControl mixer;
#define GVC_STATE_READY 1
#define G_CALLBACK(f) (f)
#define g_strcmp0(a, b) strcmp((a) ? (a) : "", (b) ? (b) : "")
#define g_set_object(p, v) (*(p) = (v))
static void g_signal_handlers_disconnect_by_data(void *object, void *data) {}
#define g_signal_connect_object(...) ((void) 0)
static int gvc_mixer_control_get_state(GvcMixerControl *m) { return m->ready; }
static GvcMixerStream *gvc_mixer_control_get_default_sink(GvcMixerControl *m) { return m->sink; }
static const GvcMixerStreamPort *gvc_mixer_stream_get_port(GvcMixerStream *s) { return s->port.port ? &s->port : NULL; }
static bool sensor_claimed;
#define TRUE true
#define FALSE false
#define g_autoptr(T) __attribute__((cleanup(cleanup_##T))) T *
#define g_return_if_fail(condition) assert(condition)
#define PHOSH_IS_SENSOR_PROXY_MANAGER(p) ((p) != NULL)
#define PHOSH_IS_PROXIMITY(p) ((p) != NULL && refs > 0)
#define PHOSH_IS_CALLS_MANAGER(p) ((p) != NULL)
#define PHOSH_DBUS_SENSOR_PROXY(p) (p)
static void g_debug(const char *format, ...) {}
static void cleanup_GError(GError **error) {}
static void cleanup_PhoshProximity(PhoshProximity **self) {
  if (*self) { assert(refs); refs--; }
}
static PhoshProximity *g_object_ref(PhoshProximity *self) { assert(refs); refs++; return self; }
static bool phosh_async_error_warn(void *error, const char *message) { return false; }
static bool phosh_dbus_sensor_proxy_call_claim_proximity_finish(void *sensor, GAsyncResult *result, void *error) { return result->success; }
static bool phosh_dbus_sensor_proxy_call_release_proximity_finish(void *sensor, GAsyncResult *result, void *error) { return result->success; }
static void enqueue(bool claim, GAsyncReadyCallback callback, PhoshProximity *self) {
  assert(tail < 32);
  requests[tail].callback = callback;
  requests[tail].self = self;
  requests[tail++].claim = claim;
  if (claim) claims++; else releases++;
}
static void phosh_dbus_sensor_proxy_call_claim_proximity(void *sensor, void *cancel, GAsyncReadyCallback callback, PhoshProximity *self) { enqueue(true, callback, self); }
static void phosh_dbus_sensor_proxy_call_release_proximity(void *sensor, void *cancel, GAsyncReadyCallback callback, PhoshProximity *self) { enqueue(false, callback, self); }
static const char *phosh_calls_manager_get_active_call_handle(PhoshCallsManager *calls) { return calls->active ? "test-call" : NULL; }
static bool phosh_dbus_sensor_proxy_get_proximity_near(PhoshSensorProxyManager *sensor) { return sensor->near; }
static bool phosh_dbus_sensor_proxy_get_has_proximity(PhoshSensorProxyManager *sensor) { return sensor->available; }
static PhoshShell *phosh_shell_get_default(void) { return (void *) 1; }
static PhoshMonitor *phosh_shell_get_builtin_monitor(void *shell) { return (void *) 1; }
static void show_fader(PhoshProximity *self, void *monitor) { self->fader = (void *) 1; }
static void hide_fader(PhoshProximity *self) { self->fader = NULL; }
static void phosh_proximity_claim_proximity(PhoshProximity *self, gboolean claim);
static void on_proximity_near_changed(PhoshProximity *self, GParamSpec *pspec, PhoshSensorProxyManager *sensor);
"""

CASES = r"""
static PhoshSensorProxyManager sensor;
static PhoshCallsManager calls;
static PhoshProximity proximity;
static unsigned checks;
#define CHECK(condition) do { checks++; if (!(condition)) { \
  fprintf(stderr, "%s:%d: FAIL: %s\n", __func__, __LINE__, #condition); return 1; } } while (0)
static void reset(void) {
  sensor = (PhoshSensorProxyManager) {.available = true};
  calls = (PhoshCallsManager) {0};
  proximity = (PhoshProximity) {.sensor_proxy_manager = &sensor, .calls_manager = &calls};
  output = (GvcMixerStream) {.port = {.port = "[Out] Earpiece"}};
  mixer = (GvcMixerControl) {.ready = true, .sink = &output};
#ifdef ROUTE_AWARE
  proximity.mixer = &mixer;
  proximity.output = &output;
#endif
  head = tail = releases = claims = 0;
  refs = 1;
  sensor_claimed = false;
}
static void call(bool active) {
  calls.active = active;
  on_calls_manager_active_call_changed(&proximity, NULL, &calls);
}
static void near(bool value) {
  sensor.near = value;
  on_proximity_near_changed(&proximity, NULL, &sensor);
}
static void available(bool value) {
  sensor.available = value;
  on_has_proximity_changed(&proximity, NULL, &sensor);
}
static void reply(bool success) {
  assert(head < tail);
  unsigned i = head++;
  if (success) sensor_claimed = requests[i].claim;
  GAsyncResult result = {.success = success};
  requests[i].callback(&sensor, &result, requests[i].self);
}
static void drain(void) { while (head < tail) reply(true); }
static int failed_call(void) {
  reset(); call(true); call(false); drain(); near(true);
  CHECK(!sensor_claimed);
  CHECK(!proximity.claimed);
  CHECK(!proximity.fader);
  CHECK(releases == 1);
  CHECK(refs == 1);
  return 0;
}
static int active_call(void) {
  reset(); call(true); drain(); near(true);
  CHECK(proximity.fader);
  near(false); CHECK(!proximity.fader);
  call(false); drain(); CHECK(!sensor_claimed); CHECK(refs == 1);
  return 0;
}
static int already_near(void) {
  reset(); near(true); call(true); drain();
  CHECK(proximity.fader);
  call(false); drain(); CHECK(!proximity.fader); CHECK(refs == 1);
  return 0;
}
static int immediate_unblank(void) {
  reset(); call(true); drain(); near(true); call(false);
  CHECK(!proximity.fader);
  near(false); near(true); CHECK(!proximity.fader);
  drain(); CHECK(!sensor_claimed); CHECK(refs == 1);
  return 0;
}
static int call_during_release(void) {
  reset(); call(true); drain(); call(false); call(true); drain(); near(true);
  CHECK(sensor_claimed);
  CHECK(proximity.fader);
  call(false); drain(); CHECK(!sensor_claimed); CHECK(refs == 1);
  return 0;
}
static int coalesced_claim(void) {
  reset(); call(true); call(false); call(true);
  CHECK(tail - head == 1);
  drain(); CHECK(claims == 1); CHECK(sensor_claimed);
  call(false); drain(); CHECK(!sensor_claimed); CHECK(refs == 1);
  return 0;
}
static int sensor_disappears(void) {
  reset(); call(true); available(false); drain(); near(true);
  CHECK(!sensor_claimed); CHECK(!proximity.fader);
  available(true); drain(); CHECK(sensor_claimed); CHECK(proximity.fader);
  call(false); drain(); CHECK(refs == 1);
  return 0;
}
static int missing_sensor(void) {
  reset(); available(false); call(true);
  CHECK(tail == head);
  available(true); drain(); CHECK(sensor_claimed);
  call(false); drain(); CHECK(!sensor_claimed); CHECK(refs == 1);
  return 0;
}
static int claim_failure(void) {
  reset(); call(true); reply(false);
  CHECK(tail == head); CHECK(!sensor_claimed); CHECK(refs == 1);
  call(false); call(true); drain(); CHECK(sensor_claimed);
  call(false); drain(); CHECK(!sensor_claimed); CHECK(refs == 1);
  return 0;
}
static int release_failure(void) {
  reset(); call(true); drain(); near(true); call(false); reply(false); near(true);
  CHECK(!proximity.fader); CHECK(tail == head); CHECK(refs == 1);
  call(false); drain(); CHECK(!sensor_claimed);
  call(true); drain(); CHECK(proximity.fader);
  call(false); drain(); CHECK(refs == 1);
  return 0;
}
static int pending_ownership(void) {
  reset(); call(true);
  CHECK(refs == 2);
  refs--; reply(true); CHECK(refs == 0);
  return 0;
}
static void route(const char *port) {
  output.port.port = port;
#ifdef ROUTE_AWARE
  on_output_changed(&mixer, 0, &proximity);
#else
  /* Reconcile the existing call after the simulated route change. */
  call(calls.active);
#endif
}
static int speaker_call(void) {
  reset(); route("[Out] Speaker"); near(true); call(true); drain();
  CHECK(!sensor_claimed); CHECK(!proximity.fader);
  return 0;
}
static int route_transitions(void) {
  reset(); call(true); drain(); near(true); CHECK(proximity.fader);
  route("[Out] Speaker"); CHECK(!proximity.fader); drain();
  CHECK(!sensor_claimed);
  route("analog-output-earpiece"); drain(); CHECK(proximity.fader);
  route("[Out] Headphones"); drain(); CHECK(!proximity.fader);
  route("headset-output"); drain(); CHECK(!sensor_claimed);
  route(NULL); drain(); CHECK(!proximity.fader);
  route("unknown"); drain(); CHECK(!sensor_claimed);
  route("[Out] Earpiece"); drain(); CHECK(proximity.fader);
  call(false); drain(); CHECK(refs == 1);
  return 0;
}
static int route_during_claim(void) {
  reset(); near(true); call(true); route("[Out] Speaker");
  reply(true); CHECK(!proximity.fader); drain(); CHECK(!sensor_claimed);
  route("[Out] Earpiece"); drain(); CHECK(proximity.fader);
  route("[Out] Speaker"); route("[Out] Earpiece"); drain();
  CHECK(sensor_claimed); CHECK(proximity.fader);
  call(false); drain(); CHECK(refs == 1);
  return 0;
}
static int audio_disconnect(void) {
  reset(); call(true); drain(); near(true);
  mixer.ready = false; route("[Out] Earpiece"); drain();
  CHECK(!proximity.fader); CHECK(!sensor_claimed);
  mixer.ready = true; mixer.sink = NULL; route("[Out] Earpiece"); drain();
  CHECK(!proximity.fader); CHECK(!sensor_claimed);
  mixer.sink = &output; route("[Out] Earpiece"); drain();
  CHECK(proximity.fader);
  call(false); drain(); CHECK(refs == 1);
  return 0;
}
int main(void) {
  int failed = 0;
  failed += failed_call();
  failed += active_call();
  failed += already_near();
  failed += immediate_unblank();
  failed += call_during_release();
  failed += coalesced_claim();
  failed += sensor_disappears();
  failed += missing_sensor();
  failed += claim_failure();
  failed += release_failure();
  failed += pending_ownership();
  failed += speaker_call();
  failed += route_transitions();
  failed += route_during_claim();
  failed += audio_disconnect();
  printf("Phosh proximity: %u checks, %d failed scenarios\n", checks, failed);
  return failed ? 1 : 0;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    args = parser.parse_args()
    source = args.source.read_text()
    start = source.index("typedef struct _PhoshProximity {")
    end = source.index("} PhoshProximity;", start) + len("} PhoshProximity;")
    structure = source[start:end]
    routing = (
        "\n".join(
            function(source, name)
            for name in ("update_claim", "on_output_port_changed", "on_output_changed")
        )
        if "\nupdate_claim (" in source
        else ""
    )
    callbacks = "\n".join(
        function(source, name)
        for name in (
            "on_proximity_claimed",
            "on_proximity_released",
            "phosh_proximity_claim_proximity",
            "on_has_proximity_changed",
            "on_calls_manager_active_call_changed",
            "on_proximity_near_changed",
        )
    )
    with tempfile.TemporaryDirectory(
        prefix="phosh-proximity-", dir=os.environ.get("TMPDIR", "/dev/shm")
    ) as scratch:
        root = Path(scratch)
        (root / "check.c").write_text(
            TYPES
            + structure
            + STUBS
            + ("#define ROUTE_AWARE\n" + routing if routing else "")
            + callbacks
            + CASES
        )
        subprocess.run(
            [
                *shlex.split(os.environ.get("CC", "cc")),
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-parameter",
                "-Wno-unused-function",
                str(root / "check.c"),
                "-o",
                str(root / "check"),
            ],
            check=True,
        )
        return subprocess.run([str(root / "check")], check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main())
