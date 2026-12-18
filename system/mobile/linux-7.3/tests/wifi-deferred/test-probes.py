"""Synthetic controls for probes.py. No handset needed."""
from probes import analyze
import unittest

class ProbeOrder(unittest.TestCase):
    log = """PM: suspend entry (s2idle)
Wi-Fi retention: radio halted for WoW restart
mhi mhi0_IPCR: Driver qcom_mhi_qrtr force probe deferral
WoW firmware restart timed out
mhi mhi0_IPCR: Retrying from deferred list
qcom_mhi_qrtr mhi0_IPCR: Qualcomm MHI QRTR driver probed"""
    order = """ath11k_wow_op_resume ath11k_core_reset ath11k_core_halt ath11k_mac_op_start
mhi_power_down qcom_mhi_qrtr_remove mhi_create_devices driver_deferred_probe_add
timeout device_unblock_probing done qcom_mhi_qrtr_probe ath11k_qmi_msg_fw_init_done_cb
ath11k_core_restart"""
    def result(self, log=None, order=None):
        special = {"timeout":"device_pm_callback_end: ieee80211 phy0, err=-110",
                   "done":"suspend_resume: dpm_complete[16] end"}
        rows = [(i,special.get(f,f+" <-worker")) for i,f in enumerate((order or self.order).split(),1)]
        return analyze(rows, log or self.log)["synchronous_wait_blocked"]

    def test_expected(self):
        self.assertTrue(self.result())
    def test_modem(self):
        self.assertFalse(self.result(self.log.replace("mhi0_", "mhi1_")))
    def test_partial(self):
        for line in self.log.splitlines()[1:]:
            self.assertFalse(self.result(self.log.replace(line,"")))
    def test_prior_boot_probe(self):
        self.assertFalse(self.result(self.log + "\nPM: suspend entry"))
    def test_late_creation(self):
        self.assertFalse(self.result(order=self.order.replace("mhi_create_devices","")+" mhi_create_devices"))
    def test_duplicate(self):
        self.assertFalse(self.result(self.log + "\n" + self.log.splitlines()[-1]))
    def test_no_fw(self):
        self.assertFalse(self.result(order=self.order.replace("ath11k_qmi_msg_fw_init_done_cb", "")))
    def test_not_synchronous(self):
        self.assertFalse(self.result(order=self.order.replace("ath11k_mac_op_start", "")+" ath11k_mac_op_start"))

if __name__ == "__main__":
    unittest.main()
