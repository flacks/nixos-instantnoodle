"""Mobile picker for the current Android communication session."""
import sys
from threading import Thread

import gi
gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
from gi.repository import Adw, GLib, Gtk
import router
import watch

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
        self.dirty = False
        self.monitor = self.request = self.timer = None
        self.connect("window-removed", self.stop)
        self.connect("shutdown", self.stop)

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
        self.overlay = Adw.ToastOverlay()
        self.overlay.set_child(scroll)
        view.set_content(self.overlay)
        win.set_content(view)
        win.present()
        self.select()

    def stop(self, *_):
        self.cancel_timer()
        self.request = None
        self.session = None
        self.busy = False
        self.dirty = False
        if self.monitor:
            self.monitor.kill()
            self.monitor = None

    def cancel_timer(self):
        if self.timer:
            GLib.source_remove(self.timer)
            self.timer = None

    def changed(self, process, alive):
        if process is not self.monitor:
            return
        if not alive:
            self.stop()
            self.render(None, "Live updates stopped. Tap Refresh to reconnect.")
            return
        # Never interrupt a user switch or replay it. A burst (e.g. a
        # headset profile change) needs just one fresh read after it settles.
        if not self.dirty:
            self.dirty = True
            if self.request is None:
                self.schedule(200)

    def schedule(self, delay):
        self.cancel_timer()
        self.timer = GLib.timeout_add(delay, self.recheck)

    def recheck(self):
        self.timer = None
        self.select(background=True)

    def render(self, graph, message):
        self.session = graph.session if graph else None
        active = graph.active() if graph else None
        available = graph.available() if graph and graph.can_switch() else set()
        for key, (row, marker) in self.rows.items():
            row.set_sensitive(key in available)
            marker.set_visible(key == active)
        self.status.set_label(message or ("Using " + ROWS[active][0] if active else "Route unavailable"))
        self.refresh.set_sensitive(True)

    def show_result(self, token, graph, message, paired, failure):
        if token is not self.request:
            return
        self.request = None
        self.busy = False
        if failure:
            self.overlay.add_toast(Adw.Toast.new(failure))
        if self.dirty:
            # Never resurrect a stale link or session during a profile swap.
            self.render(None, "Checking call…")
            self.schedule(200)
            return
        self.render(graph, message)
        # Android can leave communication mode without changing PipeWire.
        # Only query it while the exact pair exists. No idle guest polling.
        if paired:
            self.schedule(4000)

    def select(self, choice=None, background=False):
        if self.busy or (choice and self.session is None):
            return
        if not self.monitor:
            try:
                self.monitor = watch.start(lambda *args: GLib.idle_add(self.changed, *args))
            except OSError:
                self.render(None, "Live updates unavailable. Tap Refresh to retry.")
                return
        self.cancel_timer()
        self.dirty = False
        # A manual action can supersede a background read, never a write.
        token = self.request = object()
        session = self.session
        if not background:
            self.busy = True
            self.render(None, "Switching audio…" if choice else "Checking call…")
            self.refresh.set_sensitive(False)

        def send(stream, value):
            if token is not self.request:
                raise router.RouteError("Window closed.")
            router.write(stream, value)

        def worker():
            failure = None
            if choice:
                try:
                    router.apply(choice, session, router.read_graph, send, router.communication)
                except router.RouteError as error:
                    failure = str(error)
                except Exception:
                    failure = "Can’t switch audio. Check the current devices."

            if token is not self.request:
                return
            paired = False
            try:
                graph = router.read_graph()
                if token is not self.request:
                    return
                paired = True
                if not router.communication():
                    graph, message = None, "Waiting for an Android call."
                else:
                    message = "" if graph.can_switch() else "Waiting for both call streams."
            except router.RouteError as error:
                graph, message = None, str(error)
            except Exception:
                graph, message = None, "Can’t check call audio. Tap Refresh to retry."
            GLib.idle_add(self.show_result, token, graph, message, paired, failure)

        Thread(target=worker, daemon=True).start()


if __name__ == "__main__":
    sys.exit(Picker().run(sys.argv))
