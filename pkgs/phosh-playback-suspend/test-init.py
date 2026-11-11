#!/usr/bin/env python3
"""Compile the real initialization callback against the actual shared-audio API."""
from pathlib import Path
import os
import re
import shlex
import subprocess
import sys
import tempfile
root=Path(sys.argv[1]);source=(root/"src/suspend-manager.c").read_text();header=(root/"src/audio-manager.h").read_text()
start=source.index("static void\nphosh_suspend_manager_idle_init (")
callback=source[start:source.index("\n}",start)+2]
api="\n".join(line for line in header.splitlines() if re.match(r"(?:PhoshAudioManager|GvcMixerControl)\s*\*\s*phosh_audio_manager_",line))
assert api,"Missing shared audio declarations"
preamble=r"""
#include <gio/gio.h>
typedef struct _PhoshAudioManager PhoshAudioManager;
typedef struct _GvcMixerControl GvcMixerControl;
typedef GObject PhoshManager;
typedef struct { GCancellable *cancel; GvcMixerControl *mixer_control; } PhoshSuspendManager;
#define PHOSH_SUSPEND_MANAGER(m) ((PhoshSuspendManager *)(m))
#define LOGIN_BUS_NAME "org.freedesktop.login1"
#define LOGIN_OBJECT_PATH "/org/freedesktop/login1"
void on_playback_changed(PhoshSuspendManager *, GParamSpec *, GvcMixerControl *);
void on_capture_changed(PhoshSuspendManager *, GParamSpec *, GvcMixerControl *);
void on_logind_manager_proxy_new_for_bus_finish(GObject *,GAsyncResult *,gpointer);
void phosh_dbus_login_manager_proxy_new_for_bus(GBusType,GDBusProxyFlags,const char *,const char *,GCancellable *,GAsyncReadyCallback,gpointer);
"""
flags=os.environ.get("GIO_TEST_CFLAGS")
if flags is None:flags=subprocess.check_output(["pkg-config","--cflags","gio-2.0"],text=True)
with tempfile.TemporaryDirectory(prefix="phosh-audio-init-") as tmp:
    path=Path(tmp)/"init.c";path.write_text(preamble+api+callback+"\nvoid test_init_entry(PhoshManager *m) { phosh_suspend_manager_idle_init(m); }\n")
    subprocess.run([*shlex.split(os.environ.get("CC","cc")),"-std=c11","-Wall","-Wextra","-Werror",*shlex.split(flags),"-fsyntax-only",str(path)],check=True)
print("Initialization uses the declared shared-audio API")
