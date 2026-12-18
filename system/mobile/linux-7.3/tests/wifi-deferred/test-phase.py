"""Synthetic Wi-Fi controller traces. Negative times precede the wake command."""
from pathlib import Path
import tempfile
import unittest

import phase
import wake


class PhaseTest(unittest.TestCase):
    def setUp(self):
        self.mapping = "160: wifi-bhi\n161: wifi-mhi\n162: wifi-mhi\n165: wifi-ce2\n166: wifi-ce3\n224: bhi"
        self.functions = [wake.COMMAND, wake.PARSER, "ath11k_core_reset",
                          "ath11k_mhi_op_status_cb", "ath11k_wow_wakeup"]
        self.sample = ("mhi_intvec_states: mhi0: Local EE: MISSION MODE State: M0 "
                       "Device EE: RAMDUMP DOWNLOAD MODE Dev State: ")
        self.callback = "ath11k_mhi_op_status_cb <-mhi_intvec_threaded_handler"
        self.events = [
            (-310_000, 1, "suspend_resume: machine_suspend[1] end"),
            (-300_440, 1, "irq_handler_entry: irq=161 name=mhi"),
            (-300_335, 2, "mhi_tryset_pm_state: mhi0: PM state: M0"),
            (-300_100, 2, "ath11k_wow_wakeup <-ath11k_wow_op_resume"),
            (-134_000, 1, "irq_handler_entry: irq=160 name=bhi"),
            (-133_000, 9, self.sample + "M0"),
            (0, 2, wake.COMMAND + " <-ath11k_wow_wakeup"),
            (3_215_000, 4, "irq_handler_entry: irq=160 name=bhi"),
            (3_215_010, 9, self.sample + "SYS ERROR"),
            (3_215_015, 9, self.callback),
            (3_215_100, 6, "ath11k_core_reset <-worker"),
            (3_250_100, 6, "irq_handler_entry: irq=160 name=bhi"),
            (3_250_102, 9, self.sample + "RESET"),
        ]

    def replay(self):
        with tempfile.TemporaryDirectory() as directory:
            control = Path(directory, "control")
            control.mkdir()
            n = len(self.events)
            lines = [f"# entries-in-buffer/entries-written: {n}/{n}"]
            for offset, pid, event in self.events:
                sec, us = divmod(1_000_000 + offset, 1_000_000)
                lines.append(f"worker-{pid} [000] ..... {sec}.{us:06d}: {event}")
            (control / "pm.trace").write_text("\n".join(lines))
            (control / "irqs").write_text(self.mapping)
            (control / "pm.trace-loss").write_text("0")
            (control / "functions").write_text(" ".join(self.functions))
            return phase.analyze(control.parent)

    def test_early_dump(self):
        r = self.replay()
        a, b = r["interrupts"]
        self.assertEqual(r["wifi_mhi_irq_us"], [-300_440])
        self.assertEqual(r["wow_entry_us"], -300_100)
        self.assertEqual(r["pm"], [{"us": -300_335, "state": "M0"}])
        self.assertEqual(a["sample"]["us"], -133_000)
        self.assertEqual(a["callback_us"], [])
        self.assertEqual(b["callback_us"], [3_215_015])
        self.assertEqual(b["irq_to_sample_us"], 10)
        self.assertEqual(r["gaps_us"], [3_349_000])

    def test_later_dump(self):
        self.events[4:7] = [self.events[6], (166_000, *self.events[4][1:]),
                            (167_000, *self.events[5][1:])]
        self.assertEqual(self.replay()["interrupts"][0]["sample"]["us"], 167_000)

    def test_early_event(self):
        self.events.insert(4, (-210_000, 5, wake.PARSER + " <-iter"))
        self.events.insert(4, (-222_000, 7, "irq_handler_entry: irq=224 name=bhi"))
        r = self.replay()
        self.assertEqual(len(r["interrupts"]), 2)
        self.assertEqual(r["wow_parse_us"], [-210_000])

    def test_absent(self):
        self.events.pop(5)
        a, b = self.replay()["interrupts"]
        self.assertFalse(a["matched"])
        self.assertTrue(b["matched"])

    def test_ambiguous(self):
        self.events.insert(5, self.events[5])
        self.assertFalse(self.replay()["interrupts"][0]["matched"])

    def test_wrong_thread(self):
        self.events[9] = (3_215_015, 10, self.callback)
        self.assertEqual(self.replay()["interrupts"][1]["callback_us"], [])

    def test_unobserved_callback(self):
        self.functions.remove("ath11k_mhi_op_status_cb")
        self.assertIsNone(self.replay()["interrupts"][0]["callback_us"])

    def test_wrong_controller(self):
        self.events[2] = (-300_335, 2, "mhi_tryset_pm_state: mhi1: PM state: M0")
        with self.assertRaises(ValueError):
            self.replay()

    def test_earlier_reset(self):
        self.events.insert(5, (-133_950, 6, "ath11k_core_reset <-worker"))
        with self.assertRaises(ValueError):
            self.replay()

    def instrument(self):
        self.functions += [phase.RESUME, *phase.IRQ_PROBES]
        self.mapping += ("\n163: wifi-ce0\n164: wifi-ce1\n167: wifi-ce5"
                         "\n168: wifi-ce7\n169: wifi-ce8\n174: wifi-DP_EXT_IRQ")
        self.events.pop(3)
        self.events.extend([
            (-300_500, 2, phase.RESUME + " <-ieee80211_reconfig"),
            (-90, 2, phase.CE + " <-wrapper"),
            (-70, 2, phase.EXT + " <-wrapper"),
            (-50, 2, phase.TIMER + " <-wrapper"),
            (-40, 2, "ath11k_wow_wakeup <-ath11k_wow_op_resume"),
        ])
        self.events.sort()

    def test_irq_gap(self):
        self.instrument()
        r = self.replay()
        gap = r["irq_phase"]
        self.assertLess(r["interrupts"][0]["sample"]["us"], gap["calls_us"][phase.CE])
        self.assertEqual(gap["m0_to_ce_us"], 300245)
        self.assertEqual(gap["early_data_or_timer_us"], [])

    def test_activity_in_gap(self):
        self.instrument()
        self.events.extend([(-3000, 7, "irq_handler_entry: irq=167 name=ce5"),
                            (-2800, 9, "irq_handler_entry: irq=195 name=ce5"),
                            (-2600, 7, "irq_handler_entry: irq=174 name=DP_EXT_IRQ"),
                            (-2500, 0, phase.MONITOR + " <-call_timer_fn"),
                            (-60, 7, "irq_handler_entry: irq=167 name=ce5")])
        self.events.sort()
        self.assertEqual(self.replay()["irq_phase"]["early_data_or_timer_us"],
                         [-3000, -2600, -2500])

    def test_other_worker(self):
        self.instrument()
        self.events.remove((-90, 2, phase.CE + " <-wrapper"))
        self.events.append((-90, 3, phase.CE + " <-wrapper"))
        self.events.sort()
        with self.assertRaises(ValueError):
            self.replay()

    def test_partial_irq_probes(self):
        self.instrument()
        self.functions.remove(phase.MONITOR)
        with self.assertRaises(ValueError):
            self.replay()

    def test_missing_data_irq(self):
        self.instrument()
        self.mapping = self.mapping.replace("wifi-ce5", "ce5")
        with self.assertRaises(ValueError):
            self.replay()

    def test_duplicate_data_irq(self):
        self.instrument()
        for extra in ("310: wifi-ce5", "167: mhi"):
            with self.subTest(extra=extra), self.assertRaises(ValueError):
                self.mapping += "\n" + extra
                try:
                    self.replay()
                finally:
                    self.mapping = self.mapping.rsplit("\n", 1)[0]

    def test_reordered_callbacks(self):
        self.instrument()
        self.events.remove((-70, 2, phase.EXT + " <-wrapper"))
        self.events.append((-100, 2, phase.EXT + " <-wrapper"))
        self.events.sort()
        with self.assertRaises(ValueError):
            self.replay()


if __name__ == "__main__":
    unittest.main()
