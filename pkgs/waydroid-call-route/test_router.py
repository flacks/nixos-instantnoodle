import unittest
from router import Graph, RouteError, ACK, KEY, UNRESOLVED, SPEAKER, MIC, apply


def fixture():
    objects = []
    def node(index, kind, name, **extra):
        props = {"media.class": kind, "node.name": name, "object.serial": index * 10, **extra}
        objects.append(dict(type="PipeWire:Interface:Node", id=index,
                            info={"props": props, "state": "running"}))
    node(1, "Audio/Sink", SPEAKER)
    node(2, "Audio/Source", MIC)
    node(3, "Audio/Sink", "bluez_output.one", **{"device.id": 8, "api.bluez5.address": "private"})
    node(4, "Audio/Source", "bluez_input.one", **{"device.id": 8, "bluez5.loopback": True})
    node(5, "Stream/Output/Audio", "guest", **{"application.process.host": "Waydroid", "media.name": "ALSA Playback"})
    node(6, "Stream/Input/Audio", "guest", **{"application.process.host": "waydroid", "media.name": "ALSA Capture"})
    for a, b in [(5, 3), (2, 6)]:
        objects.append(dict(type="PipeWire:Interface:Link",
                            info={"state": "active", "output-node-id": a, "input-node-id": b}))
    node(9, "Audio/Source/Internal", "bluez_input.one.0", **{"device.id": 8})
    objects.append(dict(type="PipeWire:Interface:Metadata", props={"metadata.name": "default"}, metadata=[]))
    return objects


class Routes(unittest.TestCase):
    def setUp(self):
        self.objects = fixture()
        self.calls = []
        self.pair = Graph(self.objects).session

    def send(self, idx, value):
        self.calls.append((idx, value))
        kind = value.split(":")[1]
        if idx == 5:
            self.objects[6]["info"]["input-node-id"] = 3 if kind == "bluetooth" else 1
        else:
            self.objects[7]["info"]["output-node-id"] = 4 if kind == "headset" else 2
        self.objects[-1]["metadata"].append(dict(subject=idx, key=KEY, value=value))
        self.objects[-1]["metadata"].append(dict(subject=idx, key=ACK, value=value))

    def choose(self, route):
        return apply(route, self.pair, lambda: Graph(self.objects), self.send, lambda: True, timeout=0.1)

    def test_route_order(self):
        self.assertEqual(self.choose("headset"), "headset")
        self.assertEqual(self.calls, [(5, "50:bluetooth:30"), (6, "60:headset:40")])
        self.assertEqual(self.choose("speaker"), "speaker")
        self.assertEqual(self.calls[-2:], [(6, "60:phone:20"), (5, "50:speaker:10")])
        self.assertEqual(self.choose("stereo"), "stereo")

    def test_ambiguous_or_foreign_stream(self):
        for prop in ("media.name", "application.process.host", "target.object"):
            with self.subTest(prop=prop):
                data = fixture()
                data[4]["info"]["props"][prop] = "other"
                with self.assertRaises(RouteError):
                    Graph(data)
        with self.assertRaises(RouteError):
            Graph(self.objects + [self.objects[5] | {"id": 15}])

    def test_changed_call(self):
        self.objects[5]["info"]["props"]["object.serial"] = 101
        with self.assertRaises(RouteError):
            self.choose("speaker")
        self.assertEqual(self.calls, [])

    def test_other_headset(self):
        self.objects[3]["info"]["props"]["device.id"] = 99
        with self.assertRaises(RouteError):
            self.choose("headset")
        self.assertFalse(self.calls)

    def test_absent_guard(self):
        with self.assertRaises(RouteError):
            apply("headset", self.pair, lambda: Graph(self.objects),
                  lambda i, v: self.calls.append(i), lambda: True, timeout=0.02)
        self.assertEqual(self.calls, [5])

    def test_no_call(self):
        with self.assertRaises(RouteError):
            apply("speaker", self.pair, lambda: Graph(self.objects), self.send, lambda: False)
        self.assertFalse(self.calls)

    def test_end_during_switch(self):
        with self.assertRaises(RouteError):
            apply("headset", self.pair, lambda: Graph(self.objects), self.send, lambda: not self.calls)
        self.assertEqual(self.calls, [(5, "50:bluetooth:30")])

    def test_invalid_selection(self):
        with self.assertRaises(RouteError):
            self.choose("earpiece")
        self.assertFalse(self.calls)

    def test_headset_loopback_is_not_hardware(self):
        self.objects[7]["info"]["output-node-id"] = 4
        self.assertEqual(Graph(self.objects).active(), "headset")
        self.objects[8]["info"]["state"] = "idle"
        self.assertIsNone(Graph(self.objects).active())
        self.objects[8]["info"]["state"] = "running"
        self.objects[8]["info"]["props"]["device.id"] = 22
        self.assertIsNone(Graph(self.objects).active())

    def test_missing_device_never_chooses_speaker(self):
        self.objects[2]["info"]["props"]["node.name"] = "other"
        with self.assertRaises(RouteError):
            self.choose("headset")
        self.assertFalse(self.calls)

    def test_speaker_requires_confirmed_phone_microphone(self):
        self.choose("headset")
        self.calls.clear()
        with self.assertRaises(RouteError):
            apply("speaker", self.pair, lambda: Graph(self.objects),
                  lambda i, v: self.calls.append(i), lambda: True, timeout=0)
        self.assertEqual(self.calls, [6])

    def test_reused_endpoint_between_mic_and_speaker(self):
        def replaced(idx, value):
            self.send(idx, value)
            self.objects[0]["info"]["props"]["object.serial"] += 1

        with self.assertRaises(RouteError):
            apply("speaker", self.pair, lambda: Graph(self.objects), replaced, lambda: True)
        self.assertEqual(self.calls, [(6, "60:phone:20")])

    def test_no_unverified_unlinked_stream(self):
        self.objects[6]["info"]["state"] = "paused"
        self.objects[-1]["metadata"] = [
            dict(subject=5, key=KEY, value="50:bluetooth:30"),
            dict(subject=5, key=ACK, value="50:speaker:10"),
        ]
        self.assertFalse(Graph(self.objects).can_switch())
        with self.assertRaises(RouteError):
            self.choose("speaker")
        self.assertFalse(self.calls)
        self.objects[-1]["metadata"][1]["value"] = "50:bluetooth:30"
        self.assertTrue(Graph(self.objects).can_switch())
        def relink(idx, value):
            self.send(idx, value)
            if idx == 5:
                self.objects[6]["info"]["state"] = "active"

        result = apply("speaker", self.pair, lambda: Graph(self.objects), relink, lambda: True)
        self.assertEqual(result, "speaker")

    def test_simultaneous_playback_links(self):
        self.objects.insert(-1, dict(type="PipeWire:Interface:Link", info={
            "state": "active", "output-node-id": 5, "input-node-id": 1}))
        self.assertIsNone(Graph(self.objects).active())
        with self.assertRaises(RouteError):
            self.choose("headset")
        self.assertFalse(self.calls)

    def test_lost_target_before_first_ack_can_be_replaced_explicitly(self):
        # The headset disappeared after selection but before WirePlumber
        # looked up its serial. A new profile has since replaced it.
        self.objects[6]["info"]["state"] = "paused"
        self.objects[2]["info"]["props"]["object.serial"] = 70
        self.objects[-1]["metadata"] = [
            dict(subject=5, key=KEY, value="50:bluetooth:30"),
            dict(subject=5, key=UNRESOLVED, value="50:bluetooth:30"),
        ]
        graph = Graph(self.objects)
        self.assertIsNone(graph.active())
        self.assertTrue(graph.can_switch())
        self.assertFalse(self.calls)

        def relink(idx, value):
            self.send(idx, value)
            if idx == 5:
                self.objects[6]["info"]["state"] = "active"

        self.assertEqual(apply("stereo", self.pair, lambda: Graph(self.objects),
                               relink, lambda: True), "stereo")
        self.assertEqual(self.calls, [(5, "50:bluetooth:70"), (6, "60:phone:20")])

    def test_unresolved_target_reports_loss_without_waiting_or_changing_other_side(self):
        def lost(stream, request):
            self.calls.append((stream, request))
            self.objects[6]["info"]["state"] = "paused"
            self.objects[-1]["metadata"] = [
                dict(subject=stream, key=key, value=request) for key in (KEY, UNRESOLVED)
            ]

        with self.assertRaisesRegex(RouteError, "Device unavailable"):
            apply("headset", self.pair, lambda: Graph(self.objects), lost, lambda: True, timeout=0)
        self.assertEqual(self.calls, [(5, "50:bluetooth:30")])

    def test_unlinked_stream_requires_a_valid_current_guard(self):
        self.objects[6]["info"]["state"] = "paused"
        for value in ("51:bluetooth:30", "50:headset:30", "50:speaker:0",
                      "50:bluetooth:", "bad", 55):
            with self.subTest(value=value):
                self.objects[-1]["metadata"] = [
                    dict(subject=5, key=KEY, value=value),
                    dict(subject=5, key=UNRESOLVED, value=value),
                ]
                self.assertFalse(Graph(self.objects).can_switch())
        for stale in ([(ACK, "50:bluetooth:30"), (UNRESOLVED, "50:bluetooth:30")],
                      [(UNRESOLVED, "50:speaker:10")], []):
            self.objects[-1]["metadata"] = [
                dict(subject=5, key=k, value=v) for k, v in [(KEY, "50:bluetooth:30"), *stale]
            ]
            with self.assertRaises(RouteError):
                self.choose("speaker")
        self.assertFalse(self.calls)
