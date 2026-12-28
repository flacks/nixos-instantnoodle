# SPDX-License-Identifier: MIT
"""Synthetic traces only. No hardware, RF, power sequencing or tag access."""

import unittest

from startup import INIT, KEEP, MAX_WAIT_MS, Startup, decode


def packet(header, payload):
    return bytes.fromhex(header) + bytes([len(payload)]) + payload


RESET_OK = bytes.fromhex("40 00 01 00")
KEPT = packet("60 00", bytes.fromhex("02 00 20 04 04 00 00 00 00"))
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
}


class StartupTest(unittest.TestCase):
    def test_keep_only(self):
        model = Startup()
        self.assertEqual(model.start(5, **READY), bytes.fromhex("20 00 01 00"))
        self.assertIsNone(model.receive(25, RESET_OK))
        self.assertEqual(
            model.receive(31, KEPT, **READY), bytes.fromhex("20 01 02 00 00")
        )
        self.assertIsNone(model.receive(36, INITIALIZED, **READY))
        self.assertEqual(model.state, "complete")
        self.assertIsNone(model.deadline)
        self.assertIsNone(model.close())
        self.assertIsNone(model.close())
        self.assertEqual(model.state, "closed")

    def test_recheck_after_each_command(self):
        for reply in (KEPT, INITIALIZED):
            for key, expected in READY.items():
                for invalid in (not expected, None, int(expected)):
                    with self.subTest(reply=reply, field=key, value=invalid):
                        m = Startup()
                        m.start(0, **READY)
                        m.receive(1, RESET_OK)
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
                self.assertEqual(model.state, "closed")
                self.assertIsNone(model.deadline)

    def test_unknown_handoff(self):
        model = Startup()
        # Firmware select and IRQ look idle, but ownership and power remain unknown.
        with self.assertRaises(ValueError):
            model.start(0, irq_asserted=False, firmware_mode=False)
        for missing in READY:
            with self.subTest(missing=missing), self.assertRaises(ValueError):
                model.start(0, **{k: v for k, v in READY.items() if k != missing})
        self.assertEqual(model.start(1, **READY), KEEP)
        model.close()
        with self.assertRaises(ValueError):
            model.start(2)
        self.assertEqual(model.state, "closed")

    def test_shared_reset_deadline_and_recovery(self):
        model = Startup()
        model.start(0, **READY)
        model.receive(MAX_WAIT_MS - 1, RESET_OK)
        with self.assertRaises(TimeoutError):
            model.receive(MAX_WAIT_MS, KEPT)
        self.assertEqual(model.state, "closed")
        self.assertIsNone(model.deadline)
        self.assertEqual(model.start(MAX_WAIT_MS + 1, **READY), KEEP)
        model.receive(MAX_WAIT_MS + 2, RESET_OK)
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
                        m.receive(t, frame, **(READY if frame == KEPT else {}))
                    if cause == "timeout":
                        self.assertTrue(m.expire(m.deadline))
                    elif cause == "close":
                        self.assertIsNone(m.close())
                    else:
                        with self.assertRaises(ValueError):
                            m.receive(9 if cause == "clock" else 20, b"")
                    self.assertEqual(m.state, "closed")
                    self.assertIsNone(m.deadline)
                    with self.assertRaises(ValueError):
                        m.receive(10000, RESET_OK)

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
                        m.receive(n, good, **(READY if good == KEPT else {}))
                    with self.assertRaises(ValueError):
                        m.receive(20, frame, **READY)
                    self.assertEqual(m.state, "closed")

    def test_bad_framing(self):
        for frame in (RESET_OK, KEPT, INITIALIZED):
            for i in range(len(frame)):
                with self.assertRaises(ValueError):
                    decode(frame[:i])
            with self.assertRaises(ValueError):
                decode(frame + b"\x00")


if __name__ == "__main__":
    unittest.main()
