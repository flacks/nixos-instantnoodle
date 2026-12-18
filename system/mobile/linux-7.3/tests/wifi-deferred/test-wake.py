"""Synthetic MHI state and interrupt mapping controls."""
import unittest
from wake import COMMAND, PARSER, inspect


class WakeTest(unittest.TestCase):
    def setUp(self):
        self.irqs = "81: wifi-ce2\n82: wifi-ce3\n83: wifi-bhi\n225: bhi"
        self.events = [(1, "suspend_resume: machine_suspend[1] end"), (2, COMMAND + " <-wow"),
                       (55, "irq_handler_entry: irq=82 name=ce3"),
                       (900, "irq_handler_entry: irq=225 name=bhi"),
                       (1000, "irq_handler_entry: irq=83 name=bhi"),
                       (1003, "mhi_intvec_states: mhi0: Local EE: MISSION MODE State: M0 Device EE: RAMDUMP DOWNLOAD MODE Dev State: SYS ERROR"),
                       (3_900_000, "irq_handler_entry: irq=81 name=ce2")]

    def check(self):
        n = len(self.events)
        rows = [f"# entries-in-buffer/entries-written: {n}/{n}"]
        rows.extend(f"worker-1 [001] ..... {us//1000000}.{us%1000000:06d}: {ev}"
                    for us, ev in sorted(self.events))
        return inspect("\n".join(rows), self.irqs, COMMAND + " " + PARSER)

    def test_after_window(self):
        r = self.check()
        self.assertEqual(r["first_two_bhi_us"], [998])
        self.assertEqual(r["first_ce3_us"], 53)
        self.assertEqual(r["ce2_in_first_3s"], 0)
        self.assertIsNone(r["first_wow_parser_us"])
        self.assertEqual(r["mhi0_state_samples"][0]["device_state"], "SYS ERROR")

    def test_receive(self):
        self.events.extend([(800, "irq_handler_entry: irq=81 name=ce2"),
                            (900, PARSER + " <-iter")])
        r = self.check()
        self.assertEqual(r["first_ce2_us"], 798)
        self.assertEqual(r["ce2_in_first_3s"], 1)
        self.assertEqual(r["first_wow_parser_us"], 898)

    def test_short(self):
        self.events.pop()
        with self.assertRaises(ValueError):
            self.check()

    def test_wrong_mhi(self):
        self.events[-2] = (1003, self.events[-2][1].replace("mhi0:", "mhi1:"))
        with self.assertRaises(ValueError):
            self.check()

    def test_ambiguous(self):
        self.irqs += "\n91: wifi-ce2"
        with self.assertRaises(ValueError):
            self.check()


if __name__ == "__main__":
    unittest.main()
