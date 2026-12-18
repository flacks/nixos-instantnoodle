"""Synthetic controls for the one-sleep after-thaw classifier."""
import unittest
from verdict import classify, merge_warnings


class RecoveryTests(unittest.TestCase):
    def setUp(self):
        self.result = dict(trace_lost=0, phy_errno=0, carrier_after="1", carrier_changes=0,
                           faults=[], station_resume=[0], recorder_exit=0, timer_s=80,
                           machine_sleep_s=79.5, first_handler="pm8xxx_rtc_alarm")
        self.log = "PM: suspend entry (s2idle)\nWi-Fi retention: station suspended\n"
        self.events = ["ath11k_wow_op_resume <-ieee80211_reconfig",
                       "device_pm_callback_end: ieee80211 phy0, err=0",
                       "device_unblock_probing <-dpm_complete",
                       "suspend_resume: thaw_processes[0] begin"]
        self.samples = [f"{t}.01 1 2 associated" for t in range(101,119)]

    def check(self):
        trace = "\n".join(f"task-1 [001] ..... 100.{i+1:06d}: {name}"
                          for i, name in enumerate(self.events))
        self.result["trace_entries"] = len(self.events)
        return classify(self.result, trace, self.log, "\n".join(self.samples), 2)

    def restart(self):
        self.events.insert(1, "ieee80211_resume_restart_hw <-ath11k_wow_op_resume")
        self.events += [s + " <-worker" for s in ("ieee80211_restart_work",
                        "ath11k_mac_op_start", "ath11k_qmi_msg_fw_init_done_cb",
                        "ath11k_core_restart", "ath11k_mac_op_reconfig_complete")]
        self.log += "firmware crashed\npdev 0 successfully recovered\n"
        self.result.update(carrier_changes=2, station_resume=[-110], recorder_exit=78)

    def test_clean(self):
        v = self.check()
        self.assertTrue(v["retention_evidence"])
        self.assertFalse(v["deferred_restart_finished"] or v["packet_wake_tested"])

    def test_handoff_is_not_retention(self):
        self.restart()
        v = self.check()
        self.assertTrue(v["deferred_restart_finished"] and v["associated_at_end"])
        self.assertFalse(v["retention_evidence"])

    def test_no_reconnect(self):
        self.restart()
        self.samples[-1] = "118.01 0 3 disconnected"
        v = self.check()
        self.assertTrue(v["deferred_restart_finished"])
        self.assertFalse(v["associated_at_end"])

    def test_pm_success_only(self):
        self.restart()
        del self.events[-1]
        self.assertFalse(self.check()["deferred_restart_finished"])

    def test_early_worker(self):
        self.restart()
        self.events.insert(3,self.events.pop(5))
        self.assertFalse(self.check()["deferred_restart_finished"])

    def test_duplicate_start(self):
        self.restart()
        self.events.append("ath11k_mac_op_start <-retry")
        self.assertFalse(self.check()["deferred_restart_finished"])

    def test_later_open(self):
        self.restart()
        self.events.append("ath11k_mac_op_start <-drv_start")
        v = self.check()
        self.assertTrue(v["ordered_restart"])
        self.assertEqual(len(v["starts_after_completion_us"]), 1)
        self.assertFalse(v["deferred_restart_finished"] or v["retention_evidence"])

    def test_duplicate_inside_recovery(self):
        self.restart()
        self.events.insert(-1, "ath11k_mac_op_start <-drv_start")
        self.assertFalse(self.check()["ordered_restart"])

    def test_relative_object_paths(self):
        self.restart()
        a = "WARNING: mac80211/key.c:114 at decrease_tailroom_need_count"
        b = "WARNING: mac80211/key.c:1175 at ieee80211_free_keys"
        self.log = merge_warnings(self.log + b, self.log + a + "\n" + b)
        v = self.check()
        self.assertCountEqual(v["warning_sites"], ["mac80211/key.c:114", "mac80211/key.c:1175"])
        self.assertTrue(v["ordered_restart"])
        self.assertFalse(v["deferred_restart_finished"])

    def test_sparse_samples(self):
        self.samples[-1] = "120.05 1 2 associated"
        v = self.check()
        self.assertEqual(v["link_samples"], 18)
        self.assertFalse(v["link_observed"] or v["retention_evidence"])

    def test_short_record(self):
        self.samples.pop()
        self.assertFalse(self.check()["retention_evidence"])

    def test_rejoined(self):
        self.result["carrier_changes"] = 2
        self.assertFalse(self.check()["retention_evidence"])

    def test_missed_carrier(self):
        self.samples[3] = "104.01 0 2 disconnected"
        self.assertFalse(self.check()["retention_evidence"])

    def test_unknown(self):
        self.samples[3] = "104.01 unknown unknown disconnected"
        self.assertFalse(self.check()["retention_evidence"])

    def test_warning(self):
        self.log += "WARNING: net/mac80211/util.c"
        self.assertFalse(self.check()["retention_evidence"])
        self.restart()
        self.assertFalse(self.check()["deferred_restart_finished"])

    def test_lost_trace(self):
        self.result["trace_lost"] = 1
        with self.assertRaises(ValueError):
            self.check()

    def test_wrong_wake(self):
        self.result["first_handler"] = "mhi"
        self.assertFalse(self.check()["retention_evidence"])

    def test_late_regulatory_error(self):
        self.restart()
        self.log += "failed to process regulatory info -22"
        self.assertFalse(self.check()["deferred_restart_finished"])


if __name__ == "__main__":
    unittest.main()
