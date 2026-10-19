"""Exercise the real GTK meter lifecycle with controlled Pulse/GVC boundaries.

Xvfb supplies a real widget tree. Only window activation (normally sent by the
compositor) and audio service calls are controlled; no microphone is opened.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]).resolve()
fixture = Path(sys.argv[2]) if len(sys.argv) > 2 else Path(__file__).with_name('test-sound-meter.c')
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    for name in ('cc-level-bar.c', 'cc-level-bar.h', 'cc-sound-enums.h'):
        shutil.copy(source / name, root / name)
    (root / 'gvc-mixer-stream.h').write_text('''#pragma once
#include <glib-object.h>
#include <pulse/pulseaudio.h>
typedef GObject GvcMixerStream;
guint gvc_mixer_stream_get_index (GvcMixerStream *stream);
pa_context *gvc_mixer_stream_get_pa_context (GvcMixerStream *stream);
''')
    (root / 'gvc-mixer-stream-private.h').write_text('#include "gvc-mixer-stream.h"\n')
    shutil.copy(fixture, root / 'test.c')
    flags = shlex.split(subprocess.check_output(
        ['pkg-config', '--cflags', '--libs', 'gtk4', 'libpulse'], text=True))
    subprocess.run([os.environ.get('CC', 'cc'), '-std=gnu11', '-Wall',
                    '-Werror=implicit-function-declaration', '-I', directory,
                    str(root / 'test.c'), '-o', str(root / 'test'), *flags], check=True)
    subprocess.run([str(root / 'test')], check=True)
