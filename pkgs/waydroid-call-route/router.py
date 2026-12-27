"""Choose routes for a single Waydroid communication stream pair."""
import json
import subprocess
import time

KEY = "waydroid.call.route"
ACK = "waydroid.call.accepted"
UNRESOLVED = "waydroid.call.unresolved"
TARGETS = ("target.object", "target.node", "node.target")
SPEAKER = "alsa_output.platform-sound.HiFi__Speaker__sink"
MIC = "alsa_input.platform-sound.HiFi__Mic1__source"
CHOICES = {"stereo": ("bluetooth", "phone"), "headset": ("bluetooth", "headset"),
           "speaker": ("speaker", "phone")}


class RouteError(Exception):
    pass


def check(condition, message="The call or audio devices changed. Refresh to check again."):
    if not condition:
        raise RouteError(message)


def only(values, empty_message=None):
    items = list(values)
    if empty_message and not items:
        raise RouteError(empty_message)
    check(len(items) == 1)
    return items[0]


class Graph:
    def __init__(self, objects):
        self.running = {o["id"] for o in objects if o["type"] == "PipeWire:Interface:Node"
                        and o["info"].get("state") == "running"}
        self.nodes = {o["id"]: o["info"]["props"] for o in objects
                      if o["type"] == "PipeWire:Interface:Node"}
        metadata = only(o for o in objects if o["type"] == "PipeWire:Interface:Metadata"
                        and o["props"].get("metadata.name") == "default")
        self.meta = {(m["subject"], m["key"]): m.get("value")
                     for m in metadata.get("metadata", [])}
        self.links = {(o["info"]["output-node-id"], o["info"]["input-node-id"])
                      for o in objects if o["type"] == "PipeWire:Interface:Link"
                      and o["info"]["state"] == "active"}
        pair = []
        for direction, media in (("Output", "Playback"), ("Input", "Capture")):
            streams = (i for i, p in self.nodes.items()
                       if p.get("media.class") == "Stream/" + direction + "/Audio"
                       and str(p.get("application.process.host")).lower() == "waydroid"
                       and p.get("media.name") == "ALSA " + media
                       and str(p.get("stream.monitor")).lower() != "true")
            stream = only(streams, "Waiting for an Android call.")
            for k in TARGETS:
                check((stream, k) not in self.meta and self.nodes[stream].get(k) is None)
            pair.append((stream, self.serial(stream)))
        self.session = tuple(pair)

    def serial(self, ident):
        number = self.nodes[ident].get("object.serial")
        check(type(number) is int and number > 0)
        return number

    def device(self, kind):
        def matches(p):
            name = p.get("node.name", "")
            if kind == "bluetooth":
                return (p.get("media.class") == "Audio/Sink" and name.startswith("bluez_output.")
                        and bool(p.get("api.bluez5.address")))
            if kind == "headset":
                return (p.get("media.class") in ("Audio/Source", "Audio/Source/Virtual")
                        and name.startswith("bluez_input.")
                        and str(p.get("bluez5.loopback")).lower() == "true")
            return name == {"speaker": SPEAKER, "phone": MIC}[kind]
        return only(i for i, p in self.nodes.items() if matches(p))

    def endpoints(self, choice):
        check(choice in CHOICES)
        out, mic = map(self.device, CHOICES[choice])
        if choice == "headset":
            card = self.nodes[out].get("device.id")
            check(card is not None and card == self.nodes[mic].get("device.id"))
        return out, mic

    def available(self):
        result = set()
        for route in CHOICES:
            try:
                self.endpoints(route)
            except RouteError:
                continue
            result.add(route)
        return result

    def peers(self, side):
        idx = self.session[side][0]
        return {pair[1-side] for pair in self.links if pair[side] == idx}

    def guarded(self, side):
        stream, serial = self.session[side]
        request = self.meta.get((stream, KEY))
        if not isinstance(request, str):
            return False
        parts = request.split(":")
        if (len(parts) != 3 or parts[0] != str(serial)
                or not any(parts[1] == route[side] for route in CHOICES.values())
                or not parts[2].isascii() or not parts[2].isdecimal() or parts[2].startswith("0")):
            return False
        # Neither a pending write nor contradictory replies prove isolation.
        replies = [self.meta[stream, key] for key in (ACK, UNRESOLVED) if (stream, key) in self.meta]
        return replies == [request]

    def can_switch(self):
        for side in (0, 1):
            peers = self.peers(side)
            if not peers and self.guarded(side):
                continue  # A guarded stream can be redirected after device loss.
            if len(peers) != 1:
                return False
        return True

    def microphone_ready(self, choice, node):
        if choice != "headset":
            return node in self.running
        return any(i in self.running and p.get("media.class") in ("Audio/Source/Internal", "Audio/Source")
                   and p.get("device.id") == self.nodes[node].get("device.id")
                   and p.get("node.name", "").startswith("bluez_input.")
                   and str(p.get("bluez5.loopback")).lower() != "true"
                   for i, p in self.nodes.items())

    def active(self):
        for choice in self.available():
            out, mic = self.endpoints(choice)
            if (self.peers(0) == {out} and self.peers(1) == {mic}
                    and out in self.running and self.microphone_ready(choice, mic)):
                return choice
        return None


def apply(choice, session, read, send, in_call, timeout=6):
    """Verify output before opening a headset mic. Release it before speaker."""
    def live():
        current = read()
        check(current.session == session)
        return current

    check(in_call(), "No active Android call.")
    start = live()
    endpoints = start.endpoints(choice)
    serials = tuple(start.serial(node) for node in endpoints)
    check(start.can_switch(), "Waiting for both call streams.")
    for side in ((0, 1) if choice != "speaker" else (1, 0)):
        check(in_call(), "Call ended.")
        current = live()
        target = current.endpoints(choice)[side]
        check(current.serial(target) == serials[side])
        stream, serial = session[side]
        request = f"{serial}:{CHOICES[choice][side]}:{serials[side]}"
        send(stream, request)
        deadline = time.monotonic() + timeout
        while True:
            current = live()
            if current.meta.get((stream, KEY)) == request:
                check(current.meta.get((stream, UNRESOLVED)) != request,
                      "Device unavailable. Choose a route again.")
                if current.meta.get((stream, ACK)) == request and current.peers(side) == {target}:
                    break
            check(time.monotonic() < deadline, "Route unconfirmed. Check the current devices.")
            time.sleep(0.12)
    check(in_call(), "Call ended.")
    deadline = time.monotonic() + timeout
    while live().active() != choice:
        check(time.monotonic() < deadline, "Audio is switching. Refresh to verify.")
        time.sleep(0.15)
    check(in_call(), "Call ended.")
    return choice


def run(*args):
    return subprocess.check_output(args, stderr=subprocess.DEVNULL, timeout=4, text=True)


def read_graph():
    return Graph(json.loads(run("pw-dump")))


def write(stream, value):
    run("pw-metadata", str(stream), KEY, value, "Spa:String")


def communication():
    # Same bounded check as the optional observer. No elevated audio clients.
    state = run("sudo", "-n", "timeout", "2", "lxc-info", "-P", "/var/lib/waydroid/lxc",
                "-n", "waydroid", "-sH")
    if state.strip() != "RUNNING":
        return False
    info = run("sudo", "-n", "timeout", "-k", "1", "2", "lxc-attach", "-P",
               "/var/lib/waydroid/lxc", "-n", "waydroid", "--clear-env",
               "--set-var", "PATH=/system/bin:/vendor/bin", "--", "/system/bin/dumpsys",
               "-t", "1", "audio")
    return any(line.strip() == "- Actual mode = MODE_IN_COMMUNICATION"
               for line in info.splitlines())
