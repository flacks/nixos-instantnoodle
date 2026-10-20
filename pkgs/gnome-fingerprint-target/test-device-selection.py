"""Compile the actual Settings device row against a controlled GVC boundary.

The real AdwComboRow, template and GListStore deliver selection notifications.
Only audio-device discovery and preference writes are replaced; no live audio
server, Bluetooth device or microphone is used.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]).resolve()
fixture = Path(sys.argv[2]) if len(sys.argv) > 2 else Path(__file__).with_suffix('.c')
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    for name in ('cc-device-combo-row.c', 'cc-device-combo-row.h', 'cc-device-combo-row.blp'):
        shutil.copy(source / name, root / name)
    shutil.copy(fixture, root / 'test.c')
    (root / 'gvc-mixer-control.h').write_text(r'''#pragma once
#include <glib-object.h>
typedef GObject GvcMixerControl;
typedef GObject GvcMixerStream;
typedef struct _GvcMixerUIDevice GvcMixerUIDevice;
GvcMixerUIDevice *gvc_mixer_control_lookup_output_id (GvcMixerControl *, guint);
GvcMixerUIDevice *gvc_mixer_control_lookup_input_id (GvcMixerControl *, guint);
GvcMixerStream *gvc_mixer_control_lookup_stream_id (GvcMixerControl *, guint);
guint gvc_mixer_ui_device_get_stream_id (GvcMixerUIDevice *);
const char *gvc_mixer_ui_device_get_icon_name (GvcMixerUIDevice *);
const char *gvc_mixer_ui_device_get_origin (GvcMixerUIDevice *);
const char *gvc_mixer_ui_device_get_description (GvcMixerUIDevice *);
const char *gvc_mixer_stream_get_name (GvcMixerStream *);
void gvc_mixer_control_change_output (GvcMixerControl *, GvcMixerUIDevice *);
void gvc_mixer_control_change_input (GvcMixerControl *, GvcMixerUIDevice *);
''')
    subprocess.run(['blueprint-compiler', 'compile', '--output', str(root / 'row.ui'),
                    str(root / 'cc-device-combo-row.blp')], check=True)
    (root / 'sound.xml').write_text('''<gresources><gresource prefix="/org/gnome/control-center/sound">
<file alias="cc-device-combo-row.ui">row.ui</file>
</gresource></gresources>''')
    for mode, suffix in [('generate-source', 'c'), ('generate-header', 'h')]:
        subprocess.run(['glib-compile-resources', '--' + mode, '--manual-register',
                        '--c-name=cc_sound', '--sourcedir=' + directory,
                        '--target=' + str(root / ('cc-sound-resources.' + suffix)),
                        str(root / 'sound.xml')], check=True)
    flags = shlex.split(subprocess.check_output(
        ['pkg-config', '--cflags', '--libs', 'libadwaita-1'], text=True))
    subprocess.run([os.environ.get('CC', 'cc'), '-std=gnu11', '-Wall',
                    '-Werror=implicit-function-declaration', '-I', directory,
                    str(root / 'test.c'), str(root / 'cc-sound-resources.c'),
                    '-o', str(root / 'test'), *flags], check=True)
    subprocess.run([str(root / 'test')], check=True)
