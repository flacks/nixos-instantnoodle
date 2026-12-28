# SPDX-License-Identifier: MIT
"""Synthetic traces only. No hardware, RF, power sequencing or tag access."""

import unittest

from startup import INIT, KEEP, MAX_WAIT_MS, Startup, decode


def packet(header, payload):
    return bytes.fromhex(header) + bytes([len(payload)]) + payload


RESET_OK = bytes.fromhex("40 00 01 00")
KEPT = packet("60 00", bytes.fromhex("02 00 20 04 04 a4 01 10 22"))
INITIALIZED = packet(
    "40 01", bytes.fromhex("00 00 00 00 00 01 00 01 ff 40 01 00 01 02 01 00 02 01 80")
)


# Synthetic setup only. A sampled high enable input cannot establish power.
READY = {
    "irq_asserted": False,
    "firmware_mode": False,
    "shared_owner": False,
    "power_ready": True,
    "clock_ready": True,
    "l12a_held": True,
}


class StartupTest(unittest.TestCase):
    def assert_spent(self, model):
        self.assertEqual(model.state, "closed")
        self.assertIsNone(model.deadline)
        model.close()
        model.close()
        self.assertEqual(model.state, "closed")
        self.assertIsNone(model.deadline)
        with self.assertRaises(ValueError):
            model.start(50000, **READY)
        with self.assertRaises(ValueError):
            model.finish(50000, **READY)

    def initialized(self):
        model = Startup()
        self.assertEqual(model.start(0, **READY), KEEP)
        model.receive(1, RESET_OK, **READY)
        self.assertEqual(model.receive(2, KEPT, **READY), INIT)
        self.assertIsNone(model.receive(3, INITIALIZED, **READY))
        return model

    def test_clock_supply_reference(self):
        # The PMIC may be ready solely because USB is awake. Neither its
        # ready flag nor a former USB vote can cover this session.
        for stage in range(7):
            for invalid in (False, None, 1, "usb", "missing"):
                with self.subTest(stage=stage, value=invalid):
                    model = Startup()
                    sequence = (
                        (model.start, ()),
                        (model.receive, (RESET_OK,)),
                        (model.receive, (KEPT,)),
                        (model.receive, (INITIALIZED,)),
                        (model.finish, ()),
                        (model.receive, (RESET_OK,)),
                        (model.receive, (KEPT,)),
                    )
                    for index, (operation, args) in enumerate(sequence):
                        sample = READY.copy()
                        if index != stage:
                            operation(index, *args, **sample)
                            continue
                        if invalid == "missing":
                            del sample["l12a_held"]
                        else:
                            sample["l12a_held"] = invalid
                        with self.assertRaises(ValueError):
                            operation(index, *args, **sample)
                        self.assert_spent(model)
                        break

    def test_reset_response_allows_only_boolean_irq(self):
        for value in (True, False, 1, 0, None, "high"):
            with self.subTest(level=value):
                model = Startup()
                model.start(0, **READY)
                sample = READY | {"irq_asserted": value}
                if type(value) is bool:
                    self.assertIsNone(model.receive(1, RESET_OK, **sample))
                    self.assertEqual(model.receive(2, KEPT, **READY), INIT)
                else:
                    with self.assertRaises(ValueError):
                        model.receive(1, RESET_OK, **sample)
                    self.assert_spent(model)

    def test_sn100_identity(self):
        for chip in (0xA3, 0xA4):
            for prefix in (b"", b"\x00"):
                info = prefix + bytes([chip, 1, 0x10, 0x22])
                reply = packet("60 00", KEPT[3:7] + bytes([len(info)]) + info)
                model = Startup()
                model.start(0, **READY)
                model.receive(1, RESET_OK, **READY)
                self.assertEqual(model.receive(2, reply, **READY), INIT)
                model.receive(3, INITIALIZED, **READY)
                model.finish(4, **READY)
                model.receive(5, RESET_OK, **READY)
                model.receive(6, reply, **READY)
                self.assertEqual(model.state, "reset_confirmed")

    def test_unknown_controller_stops_before_init(self):
        for info in ("", "a4 01 10", "61 01 10 22", "a4 12 01 22", "00 00 a4 01 10 22"):
            data = bytes.fromhex(info)
            reply = packet("60 00", KEPT[3:7] + bytes([len(data)]) + data)
            model = Startup()
            model.start(0, **READY)
            model.receive(1, RESET_OK, **READY)
            with self.subTest(info=info), self.assertRaises(ValueError):
                model.receive(2, reply, **READY)
            self.assert_spent(model)

    def test_different_valid_identity_cannot_confirm_finish(self):
        for reply in (
            KEPT[:-4] + b"\xa3" + KEPT[-3:],
            KEPT[:-1] + b"\x23",
            packet("60 00", KEPT[3:7] + b"\x05\x00" + KEPT[-4:]),
        ):
            model = self.initialized()
            model.finish(4, **READY)
            model.receive(5, RESET_OK, **READY)
            with self.assertRaises(ValueError):
                model.receive(6, reply, **READY)
            self.assert_spent(model)

    def test_explicit_finish(self):
        model = self.initialized()
        self.assertEqual(model.finish(4, **READY), KEEP)
        self.assertIsNone(model.receive(5, RESET_OK, **READY))
        self.assertIsNone(model.receive(6, KEPT, **READY))
        self.assertEqual(model.state, "reset_confirmed")
        self.assertIsNone(model.deadline)
        with self.assertRaises(ValueError):
            model.finish(7, **READY)
        self.assertIsNone(model.close())
        self.assert_spent(model)

    def test_failures_are_terminal(self):
        for stage in ("before", "after"):
            for key, value in READY.items():
                with self.subTest(stage=stage, key=key):
                    sample = READY | {key: not value}
                    model = self.initialized()
                    with self.assertRaises(ValueError):
                        if stage == "before":
                            model.finish(4, **sample)
                        else:
                            model.finish(4, **READY)
                            model.receive(5, RESET_OK, **READY)
                            model.receive(6, KEPT, **sample)
                    self.assertEqual(model.state, "closed")
                    self.assert_spent(model)
        model = self.initialized()
        with self.assertRaises(ValueError):
            model.finish(2, **READY)
        self.assert_spent(model)
        for prefix in ([], [RESET_OK]):
            model = self.initialized()
            model.finish(4, **READY)
            for frame in prefix:
                model.receive(4 + MAX_WAIT_MS - 1, frame, **READY)
            self.assertTrue(model.expire(4 + MAX_WAIT_MS))
            self.assert_spent(model)
            model = self.initialized()
            model.finish(4, **READY)
            for frame in prefix:
                model.receive(5, frame, **READY)
            with self.assertRaises(ValueError):
                model.receive(6, INITIALIZED, **READY)
            self.assert_spent(model)

    def test_finish_requires_init(self):
        model = Startup()
        with self.assertRaises(ValueError):
            model.finish(0, **READY)
        model.start(1, **READY)
        for now, reply in enumerate((RESET_OK, KEPT, INITIALIZED), 2):
            with self.assertRaises(ValueError):
                model.finish(now, **READY)
            model.receive(now, reply, **READY)
        self.assertEqual(model.state, "complete")
        with self.assertRaises(ValueError):
            model.finish(5)
        self.assert_spent(model)

    def test_close_during_finish(self):
        for acknowledged in (False, True):
            model = self.initialized()
            model.finish(4, **READY)
            if acknowledged:
                model.receive(5, RESET_OK, **READY)
            self.assertIsNone(model.close())
            self.assert_spent(model)
            with self.assertRaises(ValueError):
                model.receive(6, KEPT if acknowledged else RESET_OK, **READY)

    def test_finish_needs_retained_config_and_fresh_sample(self):
        changed = KEPT[:4] + b"\x01" + KEPT[5:]
        for reply, sample in ((changed, READY), (KEPT, {})):
            model = self.initialized()
            model.finish(4, **READY)
            model.receive(5, RESET_OK, **READY)
            with self.assertRaises(ValueError):
                model.receive(6, reply, **sample)
            self.assert_spent(model)

    def test_keep_only(self):
        model = Startup()
        self.assertEqual(model.start(5, **READY), bytes.fromhex("20 00 01 00"))
        self.assertIsNone(model.receive(25, RESET_OK, **READY))
        self.assertEqual(
            model.receive(31, KEPT, **READY), bytes.fromhex("20 01 02 00 00")
        )
        self.assertIsNone(model.receive(36, INITIALIZED, **READY))
        self.assertEqual(model.state, "complete")
        self.assertIsNone(model.deadline)
        self.assertIsNone(model.close())
        self.assert_spent(model)

    def test_recheck_after_each_command(self):
        for reply in (KEPT, INITIALIZED):
            for key, expected in READY.items():
                for invalid in (not expected, None, int(expected)):
                    with self.subTest(reply=reply, field=key, value=invalid):
                        m = Startup()
                        m.start(0, **READY)
                        m.receive(1, RESET_OK, **READY)
                        if reply == INITIALIZED:
                            m.receive(2, KEPT, **READY)
                        sample = READY.copy()
                        if invalid is None:
                            del sample[key]
                        else:
                            sample[key] = invalid
                        with self.assertRaises(ValueError):
                            m.receive(3, reply, **sample)
                        self.assertEqual(m.state, "closed")
                        self.assertIsNone(m.deadline)

    def test_no_takeover(self):
        for key, expected in READY.items():
            for value in (not expected, None, int(expected), ""):
                model = Startup()
                with (
                    self.subTest(field=key, value=value),
                    self.assertRaises(ValueError),
                ):
                    model.start(0, **(READY | {key: value}))
                self.assert_spent(model)

    def test_unknown_handoff(self):
        model = Startup()
        # Firmware select and IRQ look idle, but ownership and power remain unknown.
        with self.assertRaises(ValueError):
            model.start(0, irq_asserted=False, firmware_mode=False)
        self.assert_spent(model)
        for missing in READY:
            model = Startup()
            with self.subTest(missing=missing), self.assertRaises(ValueError):
                model.start(0, **{k: v for k, v in READY.items() if k != missing})
            self.assert_spent(model)

    def test_start_refusal_consumes_handoff(self):
        for now in (-1, None, False, 1.5):
            model = Startup()
            with self.subTest(now=now), self.assertRaises(ValueError):
                model.start(now, **READY)
            self.assert_spent(model)
        model = Startup()
        with self.assertRaises(ValueError):
            model.start(0, **(READY | {"irq_asserted": True}))
        # The line falling later cannot identify the earlier pending frame.
        with self.assertRaises(ValueError):
            model.start(1, **READY)
        self.assert_spent(model)

    def test_shared_reset_deadline_and_fresh_attempt(self):
        model = Startup()
        model.start(0, **READY)
        model.receive(MAX_WAIT_MS - 1, RESET_OK, **READY)
        with self.assertRaises(TimeoutError):
            model.receive(MAX_WAIT_MS, KEPT)
        self.assertEqual(model.state, "closed")
        self.assertIsNone(model.deadline)
        with self.assertRaises(ValueError):
            model.start(MAX_WAIT_MS + 1, **READY)
        model = Startup()
        self.assertEqual(model.start(MAX_WAIT_MS + 1, **READY), KEEP)
        model.receive(MAX_WAIT_MS + 2, RESET_OK, **READY)
        self.assertEqual(model.receive(MAX_WAIT_MS + 3, KEPT, **READY), INIT)
        self.assertFalse(model.expire(2 * MAX_WAIT_MS + 2))
        self.assertTrue(model.expire(2 * MAX_WAIT_MS + 3))
        self.assertEqual(model.state, "closed")

    def test_abort_at_each_step(self):
        for prefix in ([], [RESET_OK], [RESET_OK, KEPT]):
            for cause in ("timeout", "close", "clock", "mismatch"):
                with self.subTest(stage=len(prefix), cause=cause):
                    m = Startup()
                    m.start(10, **READY)
                    for t, frame in enumerate(prefix, 11):
                        m.receive(t, frame, **READY)
                    if cause == "timeout":
                        self.assertTrue(m.expire(m.deadline))
                    elif cause == "close":
                        self.assertIsNone(m.close())
                    else:
                        with self.assertRaises(ValueError):
                            m.receive(9 if cause == "clock" else 20, b"")
                    self.assertEqual(m.state, "closed")
                    self.assert_spent(m)
                    with self.assertRaises(ValueError):
                        m.receive(10000, RESET_OK, **READY)

    def test_reject_ambiguous_sequences(self):
        def change(frame, pos, value):
            return frame[:pos] + bytes([value]) + frame[pos + 1 :]

        for prefix, bad in [
            (
                [],
                [
                    KEPT,
                    INITIALIZED,
                    bytes.fromhex("40 00 01 01"),
                    bytes.fromhex("40 00 03 00 10 00"),
                ],
            ),
            (
                [RESET_OK],
                [
                    RESET_OK,
                    change(KEPT, 3, 1),
                    change(KEPT, 4, 1),
                    change(KEPT, 5, 0x10),
                    change(KEPT, 7, 255),
                    change(KEPT, 6, 0xFF),
                ],
            ),
            (
                [RESET_OK, KEPT],
                [
                    KEPT,
                    change(INITIALIZED, 3, 1),
                    change(INITIALIZED, 16, 3),
                    change(INITIALIZED, 16, 1),
                    change(INITIALIZED, 20, 6),
                ],
            ),
        ]:
            for frame in bad:
                with self.subTest(stage=len(prefix), frame=frame):
                    m = Startup()
                    m.start(0, **READY)
                    for n, good in enumerate(prefix):
                        m.receive(n, good, **READY)
                    with self.assertRaises(ValueError):
                        m.receive(20, frame, **READY)
                    self.assert_spent(m)

    def test_bad_framing(self):
        for frame in (RESET_OK, KEPT, INITIALIZED):
            for i in range(len(frame)):
                with self.assertRaises(ValueError):
                    decode(frame[:i])
            with self.assertRaises(ValueError):
                decode(frame + b"\x00")


if __name__ == "__main__":
    unittest.main()
