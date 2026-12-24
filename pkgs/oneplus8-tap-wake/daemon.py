#!/usr/bin/env python3
"""Translate low-power touch gestures into proximity-gated Phosh screen wakes."""

import argparse
import fcntl
import json
import os
from pathlib import Path
import signal
import struct
import time

from gi.repository import Gio, GLib

from policy import Policy

SAVER = "org.gnome.ScreenSaver"
SAVER_PATH = "/org/gnome/ScreenSaver"
SENSOR = "net.hadess.SensorProxy"
READ_SENSOR = "org.freedesktop.DBus.Properties.GetAll"
SENSOR_PATH = "/net/hadess/SensorProxy"
EVENT = struct.Struct("llHHi")
EVIOCSCLOCKID = 0x400445A0


def log(event, **fields):
    print(json.dumps({"event": event, **fields}), flush=True)


class WakeService:
    def __init__(self, args):
        self.loop = GLib.MainLoop()
        self.policy = Policy(mode=args.mode, pocket=not args.no_pocket)
        self.mode_path = Path(args.mode_path)
        self.fd = os.open(args.input, os.O_RDONLY | os.O_NONBLOCK | os.O_CLOEXEC)
        # Event timestamps, including queued pairs, must share the sensor clock.
        fcntl.ioctl(self.fd, EVIOCSCLOCKID, struct.pack("i", time.CLOCK_MONOTONIC))
        self.buffer = b""
        self.claimed = False
        self.sensor_pending = False
        self.claim_failed = False
        self.sensor_retry = 0
        self.failed = False
        self.sleeping = False
        self.screen_epoch = 0
        self.settings = None
        self.system = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)
        self.session = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        self.sensor = Gio.DBusProxy.new_sync(
            self.system, Gio.DBusProxyFlags.DO_NOT_AUTO_START, None,
            SENSOR, SENSOR_PATH, SENSOR, None,
        )
        self.sensor.connect("g-properties-changed", self.sensor_changed)
        self.sensor.connect("notify::g-name-owner", self.sensor_owner_changed)
        self.session.signal_subscribe(
            SAVER, SAVER, "ActiveChanged", SAVER_PATH, None,
            Gio.DBusSignalFlags.NONE, self.screen_changed,
        )
        self.session.signal_subscribe(
            "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
            "/org/freedesktop/DBus", SAVER, Gio.DBusSignalFlags.NONE,
            self.screen_owner_changed,
        )
        self.system.signal_subscribe(
            "org.freedesktop.login1", "org.freedesktop.login1.Manager",
            "PrepareForSleep", "/org/freedesktop/login1", None,
            Gio.DBusSignalFlags.NONE, self.sleep_changed,
        )
        if args.settings:
            self.settings = Gio.Settings.new("mobi.phosh.touch-wake")
            self.settings.connect("changed", self.settings_changed)
            self.settings_changed()
        GLib.io_add_watch(self.fd, GLib.IO_IN | GLib.IO_HUP | GLib.IO_ERR, self.input_ready)
        for signum in (signal.SIGINT, signal.SIGTERM):
            GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signum, self.stop)
        self.set_mode(0)
        self.refresh_screen()

    def set_mode(self, mode):
        if int(self.mode_path.read_text()) != mode:
            self.mode_path.write_text(f"{mode}\n")
            if int(self.mode_path.read_text()) != mode:
                raise OSError("touch gesture mode was not acknowledged")
            log("driver-mode", mode=mode)

    def settings_changed(self, *_args):
        self.policy.reset_taps()
        self.policy.mode = self.settings.get_uint("mode")
        self.policy.pocket = self.settings.get_boolean("pocket-detection")
        self.reconcile()

    def screen_owner_changed(self, _bus, _sender, _path, _iface, _name, params):
        self.policy.reset_taps()
        self.screen_epoch += 1
        self.policy.blank = False
        self.reconcile()
        if params.unpack()[2]:
            self.refresh_screen()

    def screen_changed(self, _bus, _sender, _path, _iface, _name, params):
        self.policy.reset_taps()
        self.screen_epoch += 1
        self.policy.blank = params.unpack()[0]
        self.reconcile()

    def sleep_changed(self, _bus, _sender, _path, _iface, _name, params):
        sleeping = params.unpack()[0]
        self.policy.reset_taps()
        self.screen_epoch += 1
        self.policy.blank = False
        if sleeping:
            # Disarm once while the controller is still available. Queued
            # screen/sensor callbacks must not re-arm it during system sleep.
            if not self.sleeping:
                self.reconcile()
            self.sleeping = True
        else:
            self.sleeping = False
            self.reconcile()
            self.refresh_screen()

    def refresh_screen(self):
        self.session.call(
            SAVER, SAVER_PATH, SAVER, "GetActive", None, GLib.VariantType.new("(b)"),
            Gio.DBusCallFlags.NO_AUTO_START, 2000, None, self.screen_read, self.screen_epoch,
        )

    def screen_read(self, bus, result, epoch):
        try:
            blank = bus.call_finish(result).unpack()[0]
        except GLib.Error:
            blank = False
        if epoch != self.screen_epoch:
            return
        self.policy.reset_taps()
        self.policy.blank = blank
        self.reconcile()

    def sensor_owner_changed(self, *_args):
        # A new owner invalidates every prior claim and reading.
        self.claimed = False
        self.claim_failed = False
        self.policy.sensor(False, None, time.monotonic())
        self.reconcile()

    def sensor_changed(self, *_args):
        self.update_proximity()
        self.reconcile()

    def update_proximity(self):
        present = self.sensor.get_cached_property("HasProximity")
        near = self.sensor.get_cached_property("ProximityNear")
        valid = bool(self.policy.wants_sensor and not self.sleeping and
                     self.sensor.get_name_owner() and present and present.unpack()
                     and self.claimed and near is not None)
        self.policy.sensor(valid, near.unpack() if valid else None, time.monotonic())

    def reconcile(self):
        if self.sleeping:
            return
        try:
            self.set_mode(self.policy.driver_mode)
        except (OSError, ValueError) as error:
            log("driver-unavailable", reason=type(error).__name__,
                errno=getattr(error, "errno", None), mode=self.policy.driver_mode)
            self.failed = True
            self.loop.quit()
            return
        if not self.policy.wants_sensor:
            self.policy.sensor(False, None, time.monotonic())
        if self.sensor_pending or self.sensor_retry or not self.sensor.get_name_owner():
            return
        # An initial HasProximity=false can predate driver discovery. The
        # proxy only sends changes to claimants, so never gate the claim on it.
        wanted = self.policy.wants_sensor
        method = None
        if self.claim_failed or (self.claimed and not wanted):
            method = "ReleaseProximity"
        elif wanted and not self.claimed:
            method = "ClaimProximity"
        if method:
            self.sensor_pending = True
            owner = self.sensor.get_name_owner()
            self.sensor.call(
                method, None, Gio.DBusCallFlags.NO_AUTO_START, 3000, None,
                self.sensor_done, (method, owner),
            )

    def sensor_done(self, proxy, result, operation):
        method, owner = operation
        self.sensor_pending = False
        try:
            reply = proxy.call_finish(result)
            if proxy.get_name_owner() != owner:
                self.reconcile()
                return
            if method == "ClaimProximity" and self.policy.wants_sensor and not self.sleeping:
                # Read both values after Claim's first measurement. The last
                # cached near/far value may belong to a previous screen cycle.
                self.sensor_pending = True
                proxy.call(READ_SENSOR, GLib.Variant("(s)", (SENSOR,)),
                           Gio.DBusCallFlags.NO_AUTO_START, 3000, None,
                           self.sensor_done, (READ_SENSOR, owner))
                return
            if method == READ_SENSOR:
                properties, = reply.unpack()
                if (properties.get("HasProximity") is not True or
                        type(properties.get("ProximityNear")) is not bool):
                    raise ValueError("No valid proximity reading")
                for key in ("HasProximity", "ProximityNear"):
                    proxy.set_cached_property(key, GLib.Variant("b", properties[key]))
            self.claimed = method != "ReleaseProximity"
            self.claim_failed = False
            self.update_proximity()
        except (GLib.Error, ValueError):
            if proxy.get_name_owner() != owner:
                self.reconcile()
                return
            self.claimed = False
            self.claim_failed = method != "ReleaseProximity"
            self.policy.sensor(False, None, time.monotonic())
            self.sensor_retry = GLib.timeout_add_seconds(5, self.retry_sensor)
            log("proximity-unavailable")
        self.reconcile()

    def retry_sensor(self):
        self.sensor_retry = 0
        self.reconcile()
        return GLib.SOURCE_REMOVE

    def input_ready(self, _fd, condition):
        if condition & (GLib.IO_HUP | GLib.IO_ERR):
            self.failed = True
            self.loop.quit()
            return GLib.SOURCE_REMOVE
        try:
            chunk = os.read(self.fd, EVENT.size * 32)
            if not chunk:
                self.failed = True
                self.loop.quit()
                return GLib.SOURCE_REMOVE
            self.buffer += chunk
            while len(self.buffer) >= EVENT.size:
                sec, usec, kind, code, value = EVENT.unpack(self.buffer[:EVENT.size])
                self.buffer = self.buffer[EVENT.size:]
                if kind == 0 and code == 3:  # EV_SYN / SYN_DROPPED
                    self.policy.reset_taps()
                    continue
                if kind != 4 or code != 2:  # EV_MSC / MSC_GESTURE
                    continue
                if self.sleeping:
                    self.policy.reset_taps()
                    continue
                allowed = self.policy.tap(value, sec + usec / 1_000_000)
                log("gesture", mode=self.policy.mode, gesture=value,
                    allowed=allowed, near=self.policy.near)
                if allowed:
                    self.screen_epoch += 1
                    self.policy.blank = False
                    self.reconcile()
                    if self.failed:
                        break
                    self.session.call(
                        SAVER, SAVER_PATH, SAVER, "SetActive", GLib.Variant("(b)", (False,)),
                        None, Gio.DBusCallFlags.NO_AUTO_START, 2000, None, self.wake_done,
                    )
        except BlockingIOError:
            pass
        except OSError:
            self.failed = True
            self.loop.quit()
            return GLib.SOURCE_REMOVE
        return GLib.SOURCE_CONTINUE

    def wake_done(self, bus, result):
        try:
            bus.call_finish(result)
        except GLib.Error:
            log("screen-wake-failed")
            self.refresh_screen()

    def stop(self):
        self.loop.quit()
        return GLib.SOURCE_REMOVE

    def run(self):
        try:
            if not self.failed:
                self.loop.run()
        finally:
            self.set_mode(0)
            os.close(self.fd)
            # Closing this process's system-bus connection releases its claims.
        return int(self.failed)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--mode-path", required=True)
    parser.add_argument("--input", required=True)
    parser.add_argument("--mode", type=int, choices=(0, 1, 2), default=1)
    parser.add_argument("--no-pocket", action="store_true")
    parser.add_argument("--settings", action="store_true")
    return WakeService(parser.parse_args()).run()


if __name__ == "__main__":
    raise SystemExit(main())
