"""Mobile picker for the current Android communication session."""
import sys
from threading import Thread

import gi
gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
from gi.repository import Adw, GLib, Gtk
import router

ROWS = {
    "stereo": ("Bluetooth", "Phone microphone", "audio-headphones-symbolic"),
    "headset": ("Hands-free", "Bluetooth microphone", "audio-headset-symbolic"),
    "speaker": ("Speaker", "Phone microphone", "audio-speakers-symbolic"),
}


class Picker(Adw.Application):
    def __init__(self):
        super().__init__(application_id="org.mobilelinux.WaydroidCallRoute")
        self.rows = {}
        self.session = None
        self.busy = False

    def do_activate(self):
        if self.get_active_window():
            self.get_active_window().present()
            self.select()
            return
        win = Adw.ApplicationWindow(application=self, title="Android Call Audio",
                                    default_width=360, default_height=530)
        view = Adw.ToolbarView()
        header = Adw.HeaderBar()
        self.refresh = Gtk.Button(icon_name="view-refresh-symbolic", tooltip_text="Refresh devices")
        self.refresh.connect("clicked", lambda *_: self.select())
        header.pack_end(self.refresh)
        view.add_top_bar(header)
        page = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=16,
                       margin_start=16, margin_end=16, margin_top=12, margin_bottom=18)
        self.status = Gtk.Label(wrap=True, xalign=0, css_classes=["heading"])
        page.append(self.status)
        group = Adw.PreferencesGroup()
        for name, (title, sub, icon) in ROWS.items():
            row = Adw.ActionRow(title=title, subtitle=sub, activatable=True)
            row.add_prefix(Gtk.Image(icon_name=icon))
            marker = Gtk.Image(icon_name="object-select-symbolic", visible=False)
            row.add_suffix(marker)
            row.connect("activated", lambda _, key=name: self.select(key))
            self.rows[name] = row, marker
            group.add(row)
        page.append(group)
        page.append(Gtk.Label(label="Speaker plays the call aloud. Keep the phone away from your ear.",
                              wrap=True, xalign=0, css_classes=["dim-label"]))
        scroll = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER)
        scroll.set_child(page)
        view.set_content(scroll)
        win.set_content(view)
        win.present()
        self.select()

    def show_result(self, graph, message):
        if not self.get_active_window():
            return
        self.busy = False
        self.session = graph.session if graph else None
        active = graph.active() if graph else None
        for key, (row, marker) in self.rows.items():
            row.set_sensitive(graph is not None and key in graph.available())
            marker.set_visible(key == active)
        self.status.set_label(message or ("Using " + ROWS[active][0] if active else "Route unavailable"))
        self.refresh.set_sensitive(True)

    def select(self, choice=None):
        if self.busy:
            return
        self.busy = True
        self.refresh.set_sensitive(False)
        for row, marker in self.rows.values():
            row.set_sensitive(False)
            marker.set_visible(False)
        self.status.set_label("Switching audio…" if choice else "Checking call…")
        session = self.session

        def worker():
            try:
                if not router.communication():
                    GLib.idle_add(self.show_result, None, "Start an Android call, then tap Refresh.")
                    return
                if choice:
                    router.apply(choice, session, router.read_graph, router.write, router.communication)
                graph = router.read_graph()
                GLib.idle_add(self.show_result, graph, "")
            except router.RouteError as error:
                GLib.idle_add(self.show_result, None, str(error))
            except Exception:
                GLib.idle_add(self.show_result, None, "Can’t check call audio. Tap Refresh to retry.")

        Thread(target=worker, daemon=True).start()


if __name__ == "__main__":
    sys.exit(Picker().run(sys.argv))
