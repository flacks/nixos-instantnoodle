"""Exercise the patched Mobile Settings rows and bindings in an isolated GTK session."""

import os
import shlex
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

src, schema = map(Path, sys.argv[1:])
panel = (src / "ms-lockscreen-panel.c").read_text()
begin = panel.index("static void\nupdate_fingerprint_limit (")
end = panel.index("\n}", panel.index("static void\nbind_fingerprint_settings (")) + 2
template = ET.parse(src / "ui/ms-lockscreen-panel.ui")
group = template.find(".//object[@id='fingerprint_group']")
assert "bind_fingerprint_settings (self->fingerprint_group," in panel
root = ET.Element("interface")
root.append(group)

# Only construct this group. No real settings session, sensor or unlock is involved.
test = r"""
int main (int argc, char **argv)
{
  adw_init ();
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_file ("fingerprint.ui");
  GtkWidget *group = GTK_WIDGET (gtk_builder_get_object (builder, "fingerprint_group"));
  AdwSwitchRow *unlimited = ADW_SWITCH_ROW (gtk_builder_get_object (builder, "fingerprint_unlimited"));
  AdwSpinRow *limit = ADW_SPIN_ROW (gtk_builder_get_object (builder, "fingerprint_limit"));
  GtkAdjustment *adj = adw_spin_row_get_adjustment (limit);
  gboolean writable = g_str_equal (argv[1], "memory");
  int minimum_width;

  bind_fingerprint_settings (group, unlimited, limit);
  if (g_str_equal (argv[1], "absent")) {
    g_assert_false (gtk_widget_get_visible (group));
    return 0;
  }

  g_autoptr (GSettings) settings = g_settings_new ("mobi.phosh.fingerprint");
  g_assert_true (gtk_widget_get_visible (group));
  g_assert_false (adw_switch_row_get_active (unlimited));
  g_assert_cmpfloat (adw_spin_row_get_value (limit), ==, 10);
  g_assert_cmpfloat (gtk_adjustment_get_lower (adj), ==, 1);
  g_assert_cmpfloat (gtk_adjustment_get_upper (adj), ==, 9999);
  g_assert_cmpint (gtk_widget_get_sensitive (GTK_WIDGET (limit)), ==, writable);
  g_assert_cmpint (gtk_widget_get_sensitive (GTK_WIDGET (unlimited)), ==, writable);
  if (!writable)
    return 0;

  adw_spin_row_set_value (limit, 9999);
  g_assert_cmpuint (g_settings_get_uint (settings, "max-attempts"), ==, 9999);
  /* Leave room for the page margins at 360 logical pixels. */
  gtk_widget_measure (group, GTK_ORIENTATION_HORIZONTAL, -1, &minimum_width, NULL, NULL, NULL);
  g_assert_cmpint (minimum_width, <=, 328);
  adw_switch_row_set_active (unlimited, TRUE);
  g_assert_true (g_settings_get_boolean (settings, "unlimited-attempts"));
  g_assert_false (gtk_widget_get_sensitive (GTK_WIDGET (limit)));
  g_assert_true (gtk_widget_get_visible (GTK_WIDGET (limit)));
  g_assert_cmpuint (g_settings_get_uint (settings, "max-attempts"), ==, 9999);
  g_assert_true (g_settings_set_boolean (settings, "unlimited-attempts", FALSE));
  g_assert_false (adw_switch_row_get_active (unlimited));
  g_assert_true (gtk_widget_get_sensitive (GTK_WIDGET (limit)));
  g_assert_cmpfloat (adw_spin_row_get_value (limit), ==, 9999);
  g_assert_true (g_settings_set_uint (settings, "max-attempts", 1));
  g_assert_cmpfloat (adw_spin_row_get_value (limit), ==, 1);
  return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    ET.ElementTree(root).write(work / "fingerprint.ui", encoding="utf-8")
    (work / "test.c").write_text("#include <adwaita.h>\n" + panel[begin:end] + "\n" + test)
    flags = shlex.split(subprocess.check_output(
        ["pkg-config", "--cflags", "--libs", "libadwaita-1"], text=True))
    subprocess.run([os.environ.get("CC", "cc"), "-Wall", "-Werror", "test.c", "-o", "test", *flags],
                   cwd=work, check=True)
    # Keep even schema discovery independent of the host's Phosh installation.
    # Adwaita needs a schema source even in the fingerprint-absent case.
    empty = '<schemalist><schema id="mobi.phosh.empty" path="/mobi/phosh/empty/"/></schemalist>'
    for mode in ("memory", "null", "absent"):
        (work / "fingerprint.gschema.xml").write_text(empty if mode == "absent" else schema.read_text())
        subprocess.run(["glib-compile-schemas", "--strict", directory], check=True)
        env = dict(os.environ, G_DEBUG="fatal-warnings", XDG_DATA_DIRS=directory,
                   GSETTINGS_SCHEMA_DIR=directory, GSETTINGS_BACKEND="null" if mode == "null" else "memory")
        subprocess.run(["./test", mode], cwd=work, env=env, check=True)
