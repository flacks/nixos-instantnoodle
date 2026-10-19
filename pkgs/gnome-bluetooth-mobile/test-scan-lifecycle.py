"""Drive the built Bluetooth widget/client against isolated synthetic services."""
import ctypes
import os
from pathlib import Path
import subprocess
import sys
import time
import unittest
import dbus
import dbusmock

LIBRARY, BUILDLIB, X11 = sys.argv[1:4]


def child(mode):
    import gi
    gi.require_version('Gtk', '4.0')
    gi.require_version('Adw', '1')
    gi.require_version('GdkX11', '4.0')
    from gi.repository import GLib, GObject, Gtk, Adw, GdkX11
    Adw.init()
    bus = dbus.SystemBus()
    adapter = bus.get_object('org.bluez', '/org/bluez/hci0')
    properties = dbus.Interface(adapter, 'org.freedesktop.DBus.Properties')
    mock = dbus.Interface(adapter, dbusmock.MOCK_IFACE)

    def spin(seconds=.08):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            while GLib.MainContext.default().iteration(False):
                pass
            time.sleep(.002)

    def wait(condition):
        end = time.monotonic() + 5
        while not condition():
            assert time.monotonic() < end, 'state did not converge'
            spin()

    def scanning():
        return bool(properties.Get('org.bluez.Adapter1', 'Discovering'))

    def expect_scan(expected):
        wait(lambda: scanning() == expected)
        spin(.15)
        assert scanning() == expected, 'discovery changed after settling'

    if mode == 'client':
        client_library = ctypes.CDLL(str(Path(BUILDLIB) / 'libgnome-bluetooth-3.0.so'))
        client_library.bluetooth_client_get_type.restype = ctypes.c_size_t
        client_library.bluetooth_client_get_type()
        client = GObject.new(GObject.type_from_name('BluetoothClient'))
        wait(lambda: client.props.default_adapter_powered)
        # Stop before the asynchronous filter reply can start discovery.
        client.props.default_adapter_setup_mode = True
        client.props.default_adapter_setup_mode = False
        spin(.6)
        assert not scanning(), 'late filter completion restarted a cancelled scan'
        # Earlier replies/errors must not clear ownership of a newer request.
        for _ in range(3):
            client.props.default_adapter_setup_mode = True
            client.props.default_adapter_setup_mode = False
            client.props.default_adapter_setup_mode = True
            expect_scan(True)
            client.props.default_adapter_setup_mode = False
            expect_scan(False)
        print('PASS: cancelled filter and rapid newer scan ownership')
        return

    library = ctypes.CDLL(LIBRARY)
    library.bluetooth_settings_widget_get_type.restype = ctypes.c_size_t
    library.bluetooth_settings_widget_get_type()
    if mode in ('connect', 'pair'):
        bluez = dbus.Interface(bus.get_object('org.bluez', '/'), 'org.bluez.Mock')
        path = bluez.AddDevice('hci0', '11:22:33:44:55:66', 'Fixture headphones')
        device = bus.get_object('org.bluez', path)
        device_mock = dbus.Interface(device, dbusmock.MOCK_IFACE)
        device_mock.UpdateProperties('org.bluez.Device1', {
            'Paired': dbus.Boolean(mode == 'connect'),
            'Trusted': dbus.Boolean(mode == 'connect'),
            'UUIDs': dbus.Array(['0000110b-0000-1000-8000-00805f9b34fb'], signature='s'),
        })
        # Leave the real client's asynchronous connection pending while focus moves.
        device_mock.AddMethod('org.bluez.Device1', 'Connect', '', '',
            "import time; time.sleep(.5); self.UpdateProperties('org.bluez.Device1', {'Connected': True})")
    widget = GObject.new(GObject.type_from_name('BluetoothSettingsWidget'))
    spin(.8)
    assert not scanning(), 'unrooted settings widget starts discovery'
    window = Gtk.Window(title='Bluetooth lifecycle fixture')
    other = Gtk.Window(title='Native fixture')
    window.set_child(widget)
    x11 = ctypes.CDLL(X11)
    x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
    x11.XOpenDisplay.restype = ctypes.c_void_p
    x11.XSetInputFocus.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_ulong]
    x11.XSync.argtypes = [ctypes.c_void_p, ctypes.c_bool]
    x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
    xdisplay = x11.XOpenDisplay(None)
    assert xdisplay

    def focus(target):
        target.present()
        spin(.1)
        xid = GdkX11.X11Surface.get_xid(target.get_surface())
        x11.XSetInputFocus(xdisplay, xid, 2, 0)
        x11.XSync(xdisplay, False)
        wait(target.is_active)

    try:
        focus(window)
        expect_scan(True)
        if mode == 'dispose':
            notifications = []
            widget.connect('adapter-status-changed', lambda *_: notifications.append(True))
            window.set_child(None)
            widget.run_dispose()
            notifications.clear()
            # Discovery completion can retain the client beyond widget disposal.
            # Its later adapter events must no longer call back into the widget.
            mock.UpdateProperties('org.bluez.Adapter1', {'Powered': dbus.Boolean(False)})
            spin(.4)
            assert not notifications, 'adapter event reached a disposed widget'
            assert not scanning(), 'disposed widget left discovery active'
            print('PASS: disposed widget ignores retained client events')
            return
        if mode in ('connect', 'pair'):
            def descendants(parent):
                yield parent
                child = parent.get_first_child()
                while child:
                    yield from descendants(child)
                    child = child.get_next_sibling()
            wait(lambda: any(type(w).__name__ == 'BluetoothSettingsRow' or
                             GObject.type_name(w) == 'BluetoothSettingsRow'
                             for w in descendants(widget)))
            row = next(w for w in descendants(widget)
                       if GObject.type_name(w) == 'BluetoothSettingsRow')
            row.get_parent().emit('row-activated', row)
            spin(.1)
            if mode == 'connect':
                roots = [window] + list(Gtk.Window.list_toplevels())
                switch = next(w for root in roots for w in descendants(root)
                              if isinstance(w, Gtk.Switch))
                switch.set_active(True)
            focus(other)
            spin(1.2)
            assert device_mock.GetMethodCalls('Connect'), 'fixture never requested a connection'
            assert not scanning(), 'connection completion restarted a hidden scan'
            print('PASS: hidden asynchronous ' + mode + ' completion')
            return
        focus(other)
        expect_scan(False)
        # Adapter rediscovery while hidden must still respect the window gate.
        mock.UpdateProperties('org.bluez.Adapter1', {'Powered': dbus.Boolean(False)})
        spin(.15)
        mock.UpdateProperties('org.bluez.Adapter1', {'Powered': dbus.Boolean(True)})
        spin(.5)
        assert not scanning(), 'adapter callback restarted a hidden scan'
        focus(window)
        expect_scan(True)
        window.set_visible(False)
        expect_scan(False)
        focus(window)
        expect_scan(True)
        window.set_child(None)
        expect_scan(False)
        other.set_child(widget)
        focus(other)
        expect_scan(True)
        window.destroy()
        expect_scan(True)  # The old root no longer controls the widget.
        other.set_child(None)
        expect_scan(False)
    finally:
        window.destroy()
        other.destroy()
        x11.XCloseDisplay(xdisplay)
    print('PASS: unrooted, focus, unmap, reparent, adapter recovery and release')


class Lifecycle(dbusmock.DBusTestCase):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.start_system_bus()
        cls.start_session_bus()
        cls.bluez_process, cls.bluez = cls.spawn_server_template('bluez5', {}, stdout=subprocess.DEVNULL)
        cls.upower_process, _ = cls.spawn_server_template('upower', {}, stdout=subprocess.DEVNULL)
        cls.session_process = cls.spawn_server('org.gnome.SessionManager', '/org/gnome/SessionManager',
                                               'org.gnome.SessionManager', stdout=subprocess.DEVNULL)
        session = dbus.SessionBus().get_object('org.gnome.SessionManager', '/org/gnome/SessionManager')
        dbus.Interface(session, dbusmock.MOCK_IFACE).AddProperty(
            'org.gnome.SessionManager', 'SessionIsActive', dbus.Boolean(False))

    @classmethod
    def tearDownClass(cls):
        for process in (cls.session_process, cls.upower_process, cls.bluez_process):
            process.terminate()
            process.wait(timeout=5)
        super().tearDownClass()

    def setUp(self):
        self.bluez.Reset()
        path = dbus.Interface(self.bluez, 'org.bluez.Mock').AddAdapter('hci0', 'fixture')
        adapter = dbus.SystemBus().get_object('org.bluez', path)
        dbus.Interface(adapter, dbusmock.MOCK_IFACE).UpdateProperties(
            'org.bluez.Adapter1', {'Powered': dbus.Boolean(True)})

    def run_child(self, mode):
        env = dict(os.environ, SCAN_TEST_MODE=mode)
        process = subprocess.run([sys.executable, __file__, LIBRARY, BUILDLIB, X11],
                                 env=env, capture_output=True, text=True, timeout=30)
        self.assertEqual(process.returncode, 0, process.stderr + process.stdout)
        print(process.stdout.strip())

    def test_widget_lifecycle(self):
        self.run_child('widget')

    def test_dispose_pending_discovery(self):
        self.run_child('dispose')

    def test_hidden_connect_completion(self):
        self.run_child('connect')

    def test_hidden_pair_completion(self):
        self.run_child('pair')

    def test_cancelled_discovery(self):
        self.run_child('client')


if os.environ.get('SCAN_TEST_MODE'):
    child(os.environ['SCAN_TEST_MODE'])
else:
    unittest.main(argv=[sys.argv[0]], verbosity=2)
