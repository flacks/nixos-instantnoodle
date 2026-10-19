"""Apply the same private route UI to GTK3 and GTK4 libcall-ui."""
from pathlib import Path
import sys
import re

root = Path(sys.argv[1])

def replace(path, old, new):
    source = path.read_text()
    if source.count(old) != 1:
        raise SystemExit(f"Expected one match in {path}: {old!r}")
    path.write_text(source.replace(old, new))

source = root / "src/cui-call-display.c"
replace(source, '#include "cui-call-display.h"',
        '#include "cui-call-display.h"\n#include "cui-audio-route-button.h"')
replace(source, "  CuiCall                *call;",
        "  CuiCall                *call;\n  CuiAudioRoutes         *audio_routes;")
replace(source, "  state = cui_call_get_state (call);",
        "  state = cui_call_get_state (call);\n"
        "  cui_audio_routes_set_active (self->audio_routes,\n"
        "                               state == CUI_CALL_STATE_ACTIVE ||\n"
        "                               state == CUI_CALL_STATE_CALLING ||\n"
        "                               state == CUI_CALL_STATE_HELD);")
replace(source, '  g_debug ("Resetting UI");',
        '  g_debug ("Resetting UI");\n'
        '  cui_audio_routes_set_active (self->audio_routes, FALSE);')
replace(source, "  G_OBJECT_CLASS (cui_call_display_parent_class)->dispose (object);",
        "  g_clear_object (&self->audio_routes);\n"
        "  G_OBJECT_CLASS (cui_call_display_parent_class)->dispose (object);")
replace(source, "  self->call = call;",
        "  cui_audio_routes_set_active (self->audio_routes, FALSE);\n"
        "  self->call = call;")
replace(source, "  gtk_widget_init_template (GTK_WIDGET (self));",
        "  gtk_widget_init_template (GTK_WIDGET (self));\n"
        "  self->audio_routes = cui_audio_routes_new ();\n"
        "  cui_audio_route_button_attach (self->audio_routes, self->speaker);\n"
        "  cui_audio_mute_button_attach (self->audio_routes, self->mute);")
replace(root / "src/meson.build", "call_ui_private_sources = files(",
        "call_ui_private_sources = files(\n"
        "  'cui-audio-routes.c',\n"
        "  'cui-audio-route-button.c',")
potfiles = root / "po/POTFILES.in"
with potfiles.open("a") as target:
    target.write("\nsrc/cui-audio-routes.c\nsrc/cui-audio-route-button.c\n")
with (root / "tests/meson.build").open("a") as target:
    target.write('''
# Private route checks also build when the embedding shell disables its suite.
executable('call-route-model', 'test-routes.c',
  dependencies: libcall_ui_dep,
  include_directories: [src_inc, tests_inc])
executable('call-route-menu', 'test-routes-menu.c',
  dependencies: libcall_ui_dep,
  include_directories: [src_inc, tests_inc])
executable('call-route-display', ['test-routes-display.c', 'dummy-call.c'],
  dependencies: libcall_ui_dep,
  include_directories: [src_inc, tests_inc])
''')

# Supply controlled timer ticks to the upstream UI test double. No modem or
# audio service is involved in checking that Held survives a duration update.
replace(root / "tests/dummy-call.c",
        "static void\ncui_dummy_cui_call_interface_init (CuiCallInterface *iface)\n{",
        "static gdouble\ncui_dummy_call_get_active_time (CuiCall *call)\n{\n"
        '  return GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (call), "test-active-time"));\n'
        "}\n\n\n"
        "static void\ncui_dummy_cui_call_interface_init (CuiCallInterface *iface)\n{\n"
        "  iface->get_active_time = cui_dummy_call_get_active_time;")

# The shared adapter observes MicState and owns the sole mute callback.
body = source.read_text()
body, count = re.subn(r"static void\nmute_toggled_cb \(.*?\n}\n", "", body, flags=re.S)
if count != 1:
    raise SystemExit("Expected exactly one legacy mute callback")
source.write_text(body)
replace(source,
        "  gtk_widget_class_bind_template_callback (widget_class, mute_toggled_cb);\n", "")
replace(root / "src/cui-call-display.ui",
        '                    <signal name="toggled" handler="mute_toggled_cb" swapped="no"/>\n', "")
with (root / "src/style.css").open("a") as target:
    target.write("""
/* Distinguish mute from the persistent keyboard/touch focus indication.
 * Specificity also protects checked state from Phosh's generic button rules. */
cui-call-display button.call-mute:not(:checked) {
  background: alpha(currentColor, 0.08);
}
cui-call-display button.call-mute:checked {
  background: @theme_selected_bg_color;
  color: @theme_selected_fg_color;
}
""")
