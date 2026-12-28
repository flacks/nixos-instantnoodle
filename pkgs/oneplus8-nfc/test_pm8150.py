"""Check the bounded PM8150 reader with a simulated 100 ms BB3 vote."""

import json
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

import pm8150 as m

# Independent fixture, including unrelated low bits in the status bytes.
IDS = {
    0x104: 81,
    0x105: 30,
    0x5104: 6,
    0x5105: 8,
    0x5204: 6,
    0x5205: 8,
    0x5304: 6,
    0x5305: 8,
    0x5404: 6,
    0x5405: 9,
}
PAD = {0xC204: 16, 0xC205: 16, 0xC246: 0x81, 0xC240: 0x80, 0xC244: 0x80}
FLAGS = [0x5346, 0x5308] * 5


class ClockTest(unittest.TestCase):
    def setUp(self):
        self.now = 0
        self.log = []
        self.ready = Mock()
        self.regs = IDS | PAD
        self.edit = lambda i, val: val
        for obj, key, fake in (
            (m, "monotonic_ns", lambda: self.now),
            (m, "sleep", self.pause),
            (m, "active", self.voted),
            (m.os, "pread", self.pread),
        ):
            self.enterContext(patch.object(obj, key, fake))

    def pause(self, seconds):
        self.now += round(seconds * 1e9)

    def voted(self):
        return 5_000_000 <= self.now < 105_000_000

    def pread(self, fd, size, offset):
        self.assertEqual((fd, size, offset % 9), (42, 9, 0))
        addr = offset // 9
        if addr in FLAGS:
            val = self.edit(len(self.log), 7 | (self.voted() << 7))
        else:
            val = self.regs[addr]
        self.log.append(addr)
        return f"{addr:04x}: {val:02x}\n".encode()

    def test_idle_active_idle(self):
        m.identify(42)
        results = m.observe(42, self.ready)
        self.assertEqual(self.log, [*IDS, *FLAGS])
        self.ready.assert_called_once_with()
        for field in ("enable", "settled"):
            self.assertEqual([row[field] for row in results], [0, 1, 1, 0, 0])
        self.assertEqual(self.now, 305_000_000)

    def test_identity_mismatch_stops_before_status(self):
        for addr in IDS:
            with self.subTest(addr=addr):
                self.log.clear()
                self.regs = IDS | {addr: 255}
                with self.assertRaises(ValueError):
                    m.identify(42)
                self.assertEqual(self.log, list(IDS)[: list(IDS).index(addr) + 1])

    def test_joint_samples(self):
        flags = {"software_enable": 1, "follow_hwen": 128, "ready": 1}
        with (
            patch.object(m, "l12a", return_value=flags) as supply,
            patch.object(m, "check_users") as users,
        ):
            rows = m.observe(42, self.ready, m.supply_sample)
            self.assertEqual([r["users"] for r in rows], [1, 2, 2, 1, 1])
            self.assertEqual([r["l12a"] for r in rows], [flags] * 5)
            self.assertEqual(
                [call.args[0] for call in users.call_args_list],
                [False] * 2 + [True] * 4 + [False] * 4,
            )
            self.assertEqual(
                [call.args for call in supply.call_args_list],
                [(42, s) for s in (False, True, True, False, False)],
            )
            for key in flags:
                supply.return_value = flags | {key: 0}
                with self.assertRaisesRegex(ValueError, "L12A"):
                    m.supply_sample(42, "idle", False)

    def test_consumer_links(self):
        import tempfile

        with tempfile.TemporaryDirectory() as name:
            base = Path(name)
            phy, consumer, ldo = base / "phy", base / "op8-nfc-supply", base / "ldo"
            phy.mkdir()
            ldo.mkdir()
            (ldo / "name").write_text("vreg_l12a_1p8\n")
            (ldo / "num_users").write_text("1\n")
            usb = ldo / "88e3000.phy-vdda18"
            usb.symlink_to(phy)
            own = ldo / "op8-nfc-supply-vdda18"
            with (
                patch.object(m, "find_l12a", return_value=ldo),
                patch.object(m, "USB_PHY", phy),
                patch.object(m, "CONSUMER", consumer),
            ):
                m.check_users(False)
                with self.assertRaises(ValueError):
                    m.check_users(True)
                (ldo / "num_users").write_text("2\n")
                consumer.mkdir()
                own.symlink_to(consumer)
                m.check_users(True)
                with self.assertRaises(ValueError):
                    m.check_users(False)
                usb.unlink()
                usb.symlink_to(consumer)
                with self.assertRaises(ValueError):
                    m.check_users(True)
                usb.unlink()
                usb.symlink_to(phy)
                own.unlink()
                with self.assertRaises(ValueError):
                    m.check_users(True)
                consumer.rmdir()
                own.symlink_to(consumer)
                (ldo / "num_users").write_text("1\n")
                with self.assertRaises(ValueError):
                    m.check_users(False)

    def test_only_permitted_registers(self):
        with patch.object(m.os, "pread") as read:
            for addr in (0x5004, 0x5208, 0x5347, 0x5348, 0x534C, 0x5408, 0xC208):
                with self.assertRaises(ValueError):
                    m.read_register(42, addr)
            read.assert_not_called()
            for line in (b"5308: XX\n", b"5346: ff\n", b"5308: 8\n", b"", b"5308: 80 "):
                read.return_value = line
                with self.assertRaises(ValueError):
                    m.read_register(42, 0x5308)

    def test_pin_control_uses_revision_and_masks_low_bit(self):
        for revision in (0, 3, 4, 5):
            for enabled in (0, 1):
                with self.subTest(revision=revision, enabled=enabled):
                    self.log.clear()
                    # Opposite values at the two possible control addresses.
                    old = enabled if revision < 4 else 1 - enabled
                    self.regs.update({0x5301: revision, 0x534A: 0xFE | (1 - old)})
                    self.edit = lambda i, v, old=old: (v & ~1) | old
                    with (
                        patch.object(m, "check_layout"),
                        patch.object(m.os, "open", return_value=42),
                        patch.object(m.os, "close"),
                    ):
                        self.assertEqual(
                            m.run("bb3-control"),
                            {"revision2": revision, "pin_control": enabled},
                        )
                    expected = [0x5301, 0x5346, 0x5308]
                    if revision >= 4:
                        expected.append(0x534A)
                    self.assertEqual(self.log, [*IDS, *expected, *expected])

    def test_pin_control_rejects_change_or_active_clock(self):
        for addr, mask in ((0x5301, 1), (0x534A, 1), (0x5346, 128), (0x5308, 128)):
            with self.subTest(addr=addr):
                self.log.clear()
                self.regs.update({0x5301: 4, 0x534A: 1})
                read = m.read_register

                def changed(fd, reg, read=read, mask=mask, addr=addr):
                    val = read(fd, reg)
                    return (
                        val ^ mask if self.log.count(reg) == 2 and reg == addr else val
                    )

                with (
                    patch.object(m, "read_register", changed),
                    self.assertRaises(ValueError),
                ):
                    m.bb3_control(42)
        with (
            patch.object(m, "active", return_value=True),
            self.assertRaises(ValueError),
        ):
            m.bb3_control(42)

    def test_control_checks_end_of_window(self):
        self.regs.update({0x5301: 4, 0x534A: 0})
        with (
            patch.object(m, "active", side_effect=[False, False, True]),
            self.assertRaisesRegex(ValueError, "Clock in use"),
        ):
            m.bb3_control(42)
        with (
            patch.object(m, "monotonic_ns", side_effect=[0, 20_000_000]),
            self.assertRaisesRegex(ValueError, "Slow"),
        ):
            m.bb3_control(42)

    def test_gpio3_layout(self):
        self.assertEqual(m.gpio3_mode(42), {"enabled": 1, "direction": 0, "source": 0})
        self.assertEqual(self.log, list(PAD))
        for addr in (0xC204, 0xC205):
            self.regs = PAD | {addr: 1}
            self.log.clear()
            with self.assertRaises(ValueError):
                m.gpio3_mode(42)
            self.assertEqual(self.log[-1], addr)

    def test_mismatched_status_or_residue(self):
        for bad in range(len(FLAGS)):
            with self.subTest(bad=bad):
                self.now = 0
                self.log.clear()
                self.ready.reset_mock()
                self.edit = lambda i, val, bad=bad: val ^ (0x80 if i == bad else 0)
                with self.assertRaisesRegex(ValueError, "flags"):
                    m.observe(42, self.ready)
                self.assertEqual(self.ready.called, bad >= 2)

    def test_no_or_stuck_vote(self):
        for stuck in (False, True):
            self.now = 0
            with (
                patch.object(
                    m, "active", lambda stuck=stuck: stuck and self.now >= 5_000_000
                ),
                self.assertRaisesRegex(ValueError, "transition"),
            ):
                m.observe(42, self.ready)
            self.assertLess(self.now, 1_600_000_000)

    def test_slow_or_crossed_sample(self):
        def delayed(i, val):
            self.pause(0.020)
            return val

        self.edit = delayed
        with self.assertRaisesRegex(ValueError, "changed"):
            m.sample(42, "idle", False)
        with self.assertRaisesRegex(ValueError, "Slow"):
            m.sample(42, "held", True)

    def test_descriptor_closed_on_error(self):
        self.regs[0x104] = 0
        with (
            patch.object(m, "check_layout"),
            patch.object(m.os, "open", return_value=42) as opened,
            patch.object(m.os, "close") as closed,
        ):
            with self.assertRaises(ValueError):
                m.run("idle")
            opened.assert_called_once_with(
                m.REGMAP / "registers", m.os.O_RDONLY | m.os.O_CLOEXEC
            )
            closed.assert_called_once_with(42)


class SupplyTest(unittest.TestCase):
    def setUp(self):
        self.reads = []
        self.regs = {0x4B04: 4, 0x4B05: 0x72, 0x4B46: 0x80, 0x4B47: 0x80, 0x4B08: 0x87}
        self.enterContext(patch.object(m, "check_supply_layout"))
        self.enterContext(patch.object(m.os, "open", return_value=43))
        self.closed = self.enterContext(patch.object(m.os, "close"))
        self.enterContext(patch.object(m.os, "pread", self.pread))
        self.enterContext(patch.object(m, "active", return_value=False))
        self.clock = self.enterContext(patch.object(m, "monotonic_ns", return_value=0))

    def pread(self, fd, size, offset):
        self.assertEqual((size, offset % 9), (9, 0))
        addr = offset // 9
        self.reads.append((fd, addr))
        if fd == 42:
            self.assertIn(addr, (0x5346, 0x5308))
            val = 0
        else:
            self.assertEqual(fd, 43)
            val = self.regs[addr]
        return f"{addr:04x}: {val:02x}\n".encode()

    def test_supply_and_clock_use_distinct_maps(self):
        self.assertEqual(
            m.l12a(42), {"software_enable": 1, "ready": 1, "follow_hwen": 128}
        )
        idle = [(42, 0x5346), (42, 0x5308)]
        flags = [(43, 0x4B46), (43, 0x4B47), (43, 0x4B08)]
        self.assertEqual(
            self.reads, idle + [(43, 0x4B04), (43, 0x4B05)] + flags * 2 + idle
        )
        self.closed.assert_called_once_with(43)
        self.regs.update({0x4B46: 0, 0x4B08: 0x87})
        self.assertEqual(
            m.l12a(42), {"software_enable": 0, "ready": 1, "follow_hwen": 128}
        )
        self.regs[0x4B08] = 7
        self.assertEqual(m.l12a(42)["ready"], 0)

    def test_active_clock_brackets_supply(self):
        with (
            patch.object(m, "active", return_value=True),
            patch.object(m, "sample", wraps=m.sample) as sample,
        ):
            with self.assertRaisesRegex(ValueError, "Unexpected BB3"):
                m.l12a(42, True)
            sample.assert_called_once_with(42, "before", True, private=False)
        with (
            patch.object(m, "active", side_effect=[True, True, True, False]),
            patch.object(
                m.os,
                "pread",
                lambda fd, size, off: (
                    b"%04x: 80\n" % (off // 9)
                    if fd == 42
                    else self.pread(fd, size, off)
                ),
            ),
        ):
            with self.assertRaisesRegex(ValueError, "Vote changed"):
                m.l12a(42, True)
            self.closed.assert_called_once_with(43)

    def test_supply_identity_and_failed_reads(self):
        for addr in self.regs:
            with self.subTest(addr=addr):
                self.reads.clear()
                self.closed.reset_mock()
                with (
                    patch.dict(
                        self.regs, {addr: 0 if addr in (0x4B04, 0x4B05) else 256}
                    ),
                    self.assertRaises(ValueError),
                ):
                    m.l12a(42)
                self.assertEqual(self.reads[-1], (43, addr))
                self.closed.assert_called_once_with(43)
        with self.assertRaises(ValueError):
            m.read_register(42, 0x4B08)

    def test_supply_changes_and_timeouts(self):
        def change(fd, size, offset):
            data = self.pread(fd, size, offset)
            if offset == 9 * 0x4B47:
                self.regs[0x4B47] = 1
            return data

        with (
            patch.object(m.os, "pread", change),
            self.assertRaisesRegex(ValueError, "changed"),
        ):
            m.l12a(42)
        self.clock.side_effect = [0, 0, 0, 0, 0, 20_000_000]
        with self.assertRaisesRegex(ValueError, "Slow"):
            m.l12a(42)
        self.clock.side_effect = None
        with (
            patch.object(m, "active", return_value=True),
            self.assertRaises(ValueError),
        ):
            m.l12a(42)
        self.assertEqual(self.closed.call_count, 2)


class ReleaseTest(unittest.TestCase):
    """A direct vote bypasses the common clock counts, even during the hold."""

    def setUp(self):
        import tempfile

        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.ldo = root / "regulator.1"
        self.ldo.mkdir()
        self.usb = root / "usb"
        self.usb.mkdir()
        self.own = root / "op8-nfc-release"
        self.link = self.ldo / "op8-nfc-release-vdda18"
        self.org = root / "op8-nfc-supply"
        self.users = self.ldo / "num_users"
        self.users.write_bytes(b"1\n")
        (self.ldo / "name").write_bytes(b"vreg_l12a_1p8\n")
        (self.ldo / "88e3000.phy-vdda18").symlink_to(self.usb)
        self.now = 0
        self.stuck = False
        self.lose = False
        self.late = False
        self.regs = IDS | {
            0x5301: 5,
            0x534A: 0,
            0x4B04: 4,
            0x4B05: 0x72,
            0x4B46: 128,
            0x4B47: 128,
            0x4B08: 128,
        }
        for obj, key, fake in (
            (m, "USB_PHY", self.usb),
            (m, "CONSUMER", self.org),
            (m, "RELEASE", self.own),
            (m, "find_l12a", lambda: self.ldo),
            (m, "check_layout", Mock()),
            (m, "check_supply_layout", Mock()),
            (m, "monotonic_ns", lambda: self.now),
            (m, "sleep", self.pause),
            (m.os, "pread", self.read),
        ):
            self.enterContext(patch.object(obj, key, fake))
        self.count = self.enterContext(patch.object(m, "active", return_value=False))
        self.ready = Mock()

    def pause(self, secs):
        self.now += round(secs * 1e9)
        if self.on() and not self.own.exists():
            self.own.mkdir()
            self.link.symlink_to(self.own)
            self.users.write_bytes(b"2\n")
        if not self.on() and self.own.exists() and not self.stuck:
            self.link.unlink()
            self.own.rmdir()
            self.users.write_bytes(b"1\n")

    def on(self):
        return 5_000_000 <= self.now < 105_000_000

    def read(self, fd, size, offset):
        addr = offset // 9
        self.assertEqual((size, offset % 9), (9, 0))
        self.assertEqual(fd, 43 if addr >> 8 == 0x4B else 42)
        self.now += 10_000
        value = 128 * self.on() if addr in (0x5346, 0x5308) else self.regs[addr]
        if self.on() and addr == 0x4B08:
            if self.lose:
                value = 0
            if self.late:
                self.now += 10_000_000
        return f"{addr:04x}: {value:02x}\n".encode()

    def observe(self):
        with (
            patch.object(m.os, "open", return_value=43) as opened,
            patch.object(m.os, "close") as close,
        ):
            result = m.observe_release(42, self.ready)
            self.assertEqual(opened.call_count, 5)
            for args in opened.call_args_list:
                self.assertEqual(
                    args.args,
                    (m.SUPPLY_MAP / "registers", m.os.O_RDONLY | m.os.O_CLOEXEC),
                )
            self.assertEqual(close.call_count, 5)
            for args in close.call_args_list:
                self.assertEqual(args.args, (43,))
            return result

    def test_measured_trace(self):
        from check_window import analyze
        from test_window import measured

        # The synthetic trace begins at 1 s. Our clock started 5 ms before it.
        samples = self.observe()
        for row in samples:
            for field in ("start_ns", "end_ns"):
                row[field] += 995_000_000
        self.assertEqual(
            analyze(measured(), confirmed_off=True, samples=samples),
            analyze(measured(), confirmed_off=True),
        )
        samples[1]["end_ns"] = samples[1]["start_ns"]
        with self.assertRaises(ValueError):
            analyze(measured(), confirmed_off=True, samples=samples)

    def test_rail_identity_lost_during_hold(self):
        original = self.pause

        def disconnect(seconds):
            original(seconds)
            if self.on():
                (self.ldo / "88e3000.phy-vdda18").unlink()
                (self.ldo / "88e3000.phy-vdda18").symlink_to(self.own)

        with (
            patch.object(m, "sleep", disconnect),
            self.assertRaisesRegex(ValueError, "USB supply link"),
        ):
            self.observe()

    def test_clock_changes_during_rail_read(self):
        def drop(fd, size, offset):
            data = self.read(fd, size, offset)
            if self.on() and offset == 9 * 0x4B04:
                self.now = 106_000_000
            return data

        with (
            patch.object(m.os, "pread", drop),
            self.assertRaisesRegex(ValueError, "BB3 flags"),
        ):
            self.observe()

    def test_private_vote(self):
        rows = self.observe()
        self.ready.assert_called_once_with()
        self.assertEqual(
            [r["phase"] for r in rows],
            ["idle", "requested", "held", "released", "idle-again"],
        )
        self.assertEqual([r["users"] for r in rows], [1, 2, 2, 1, 1])
        for row, v in zip(rows, [0, 1, 1, 0, 0], strict=True):
            self.assertEqual((row["enable"], row["settled"]), (v, v))
            self.assertEqual(
                row["l12a"], {"ready": 1, "software_enable": 1, "follow_hwen": 128}
            )
            self.assertTrue(0 < row["end_ns"] - row["start_ns"] < 20_000_000)
            self.assertEqual(
                5_000_000 <= row["start_ns"] <= row["end_ns"] < 105_000_000, bool(v)
            )

    def test_board_discovery_brackets_observation(self):
        with patch.object(m, "find_l12a", return_value=self.ldo) as discover:
            self.observe()
            self.assertEqual(discover.call_count, 2)

    def test_supply_changed_at_finish(self):
        with (
            patch.object(m, "find_l12a", side_effect=[self.ldo, self.usb]),
            self.assertRaisesRegex(ValueError, "L12A link changed"),
        ):
            self.observe()

    def test_slow_release_preserves_only_completed_rows(self):
        from check_window import analyze
        from test_window import measured

        check_users = m.check_users

        def delay(*args, **kwargs):
            check_users(*args, **kwargs)
            if self.now > 150_000_000:
                self.now += 10_000_000

        with (
            patch.object(m, "check_users", delay),
            self.assertRaisesRegex(ValueError, "Slow release sample") as problem,
        ):
            self.observe()
        self.ready.assert_called_once_with()
        reason, payload = str(problem.exception).split(" partial=", 1)
        self.assertRegex(reason, r"released .*elapsed_ns=20\d{6}")
        partial = json.loads(payload)
        self.assertEqual(
            [row["phase"] for row in partial], ["idle", "requested", "held"]
        )
        with self.assertRaisesRegex(ValueError, "five PMIC samples"):
            analyze(measured(), confirmed_off=True, samples=partial)

    def test_lost_usb_link_mid_sample(self):
        check_users = m.check_users

        def disconnect(*args, **kwargs):
            check_users(*args, **kwargs)
            if self.on():
                (self.ldo / "88e3000.phy-vdda18").unlink()

        with (
            patch.object(m, "check_users", disconnect),
            self.assertRaisesRegex(ValueError, "requested .*partial="),
        ):
            self.observe()

    def test_residue(self):
        self.stuck = True
        with self.assertRaises(ValueError):
            self.observe()

    def test_lost_rail(self):
        self.lose = True
        with self.assertRaisesRegex(ValueError, "L12A"):
            self.observe()

    def test_late(self):
        self.late = True
        with self.assertRaisesRegex(ValueError, "Slow"):
            self.observe()

    def test_wrong_owner(self):
        self.org.mkdir()
        with self.assertRaises(ValueError):
            self.observe()
        self.ready.assert_not_called()

    def test_no_ccf_vote_allowed(self):
        self.count.side_effect = self.on
        with self.assertRaises(ValueError):
            self.observe()

    def test_transition_missing(self):
        with (
            patch.object(self, "on", return_value=False),
            self.assertRaisesRegex(ValueError, "transition"),
        ):
            self.observe()
        self.assertLess(self.now, 1_510_000_000)

    def test_wrong_pmic(self):
        self.regs[0x5301] = 4
        with self.assertRaises(ValueError):
            self.observe()
        self.ready.assert_not_called()

    def test_non_idle(self):
        self.now = 25_000_000
        with self.assertRaises(ValueError):
            self.observe()
        self.ready.assert_not_called()


class CountTest(unittest.TestCase):
    def test_counts(self):
        with patch.object(Path, "read_bytes") as read:
            for bad in ([b"1\n"], [b"0\n", b"2\n"], [b"0\n", b""]):
                read.side_effect = bad
                with self.assertRaises(ValueError):
                    m.active()
            for cnt in (0, 1):
                read.side_effect = [b"0\n", f"{cnt}\n".encode()]
                self.assertEqual(m.active(), bool(cnt))


if __name__ == "__main__":
    unittest.main()
