"""Exercise the built Experimental features panel with isolated settings."""

import os
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

src, schema = (Path(arg).resolve() for arg in sys.argv[1:])
build = Path.cwd() / "src"

# Use the actual panel, template and settings helper from the Meson build.
test = r"""
#include "ms-features-panel.h"
#include "mobile-settings-resources.h"

static AdwSwitchRow *
wake_row (MsFeaturesPanel *panel)
{
  GObject *row = gtk_widget_get_template_child (GTK_WIDGET (panel), MS_TYPE_FEATURES_PANEL,
                                              "modem_wake");
  g_assert_true (ADW_IS_SWITCH_ROW (row));
  return ADW_SWITCH_ROW (row);
}

int main (int argc, char **argv)
{
  adw_init ();
  mobile_settings_register_resource ();
  g_autoptr (MsFeaturesPanel) panel = g_object_ref_sink (ms_features_panel_new ());
  AdwSwitchRow *row = wake_row (panel);
  if (g_str_equal (argv[1], "absent")) {
    g_assert_false (gtk_widget_get_visible (GTK_WIDGET (row)));
    return 0;
  }

  g_autoptr (GSettings) settings = g_settings_new ("mobi.phosh.modem-wake");
  gboolean writable = g_str_equal (argv[1], "memory");
  int minimum_width;
  g_assert_true (gtk_widget_get_visible (GTK_WIDGET (row)));
  g_assert_true (g_settings_get_boolean (settings, "wake-on-modem"));
  g_assert_true (adw_switch_row_get_active (row));
  g_assert_cmpint (gtk_widget_get_sensitive (GTK_WIDGET (row)), ==, writable);
  /* Reserve 16 px on each side of a 360 px page. */
  gtk_widget_measure (GTK_WIDGET (row), GTK_ORIENTATION_HORIZONTAL, -1,
                      &minimum_width, NULL, NULL, NULL);
  g_assert_cmpint (minimum_width, <=, 328);
  if (!writable)
    return 0;

  adw_switch_row_set_active (row, FALSE);
  g_assert_false (g_settings_get_boolean (settings, "wake-on-modem"));
  g_clear_object (&panel);
  panel = g_object_ref_sink (ms_features_panel_new ());
  row = wake_row (panel);
  g_assert_false (adw_switch_row_get_active (row));
  g_assert_true (g_settings_set_boolean (settings, "wake-on-modem", TRUE));
  g_assert_true (adw_switch_row_get_active (row));
  return 0;
}
"""

# Provide only the two unrelated settings that this panel always uses.
base = """<schemalist>
  <schema id="sm.puri.phosh" path="/sm/puri/phosh/">
    <key type="b" name="enable-suspend"><default>false</default></key>
  </schema>
  <schema id="sm.puri.phosh.emergency-calls" path="/sm/puri/phosh/emergency-calls/">
    <key type="b" name="enabled"><default>false</default></key>
  </schema>
</schemalist>"""

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    (work / "test.c").write_text(test)
    flags = shlex.split(subprocess.check_output(
        ["pkg-config", "--cflags", "--libs", "libadwaita-1", "gio-unix-2.0", "libportal", "libportal-gtk4"],
        text=True))
    subprocess.run([os.environ.get("CC", "cc"), "-Wall", "-Werror", "-I", src, "-I", build,
                    "test.c", build / "libms.a", "-o", "test", *flags], cwd=work, check=True)
    (work / "panel.gschema.xml").write_text(base)
    for mode in ("absent", "memory", "null"):
        if mode != "absent":
            (work / schema.name).write_text(schema.read_text())
        subprocess.run(["glib-compile-schemas", "--strict", directory], check=True)
        env = dict(os.environ, G_DEBUG="fatal-warnings", XDG_DATA_DIRS=directory,
                   GSETTINGS_SCHEMA_DIR=directory, GSETTINGS_BACKEND="null" if mode == "null" else "memory")
        subprocess.run(["./test", mode], cwd=work, env=env, check=True)
