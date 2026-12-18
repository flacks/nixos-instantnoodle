"""Replay the station lifecycle after a failed WoW resume, entirely on the host.

Give the retained ath11k source directory and the Linux tree. The worker
takes the mutex at a controlled point. The firmware, device and scheduler
are simulated. No network interface or sysfs access is required.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def function(path, name):
    text = path.read_text()
    hit = re.search(r"(?m)^([a-z_]+ )+" + name + r"\([^;]*?\)\n\{", text)
    if not hit:
        raise ValueError(f"missing function {name} in {path}")
    return text[hit.start():text.index("\n}", hit.end()) + 2]


def once(text, statement):
    if text.count(statement) != 1:
        raise ValueError(statement)
    return statement


def replay(ath, linux):
    mac = linux / "net/mac80211"
    ops = linux / "drivers/net/wireless/ath/ath11k/mac.c"
    station = function(ops, "ath11k_mac_op_add_interface")
    close = (mac / "iface.c").read_text()
    start = function(ops, "ath11k_mac_op_start")
    halt = function(ath / "core.c", "ath11k_core_halt")
    assert "list_del_init(pos);" in halt and "&ar->arvifs" in halt
    assert "err:\n\tar->state = ATH11K_STATE_OFF;" in start
    assert "drv_remove_interface(local, sdata);" in close
    assert "if (!check_sdata_in_driver(sdata))" in function(mac / "driver-ops.c", "drv_remove_interface")
    reset = once(station, "memset(arvif, 0, sizeof(*arvif));")
    init = once(station, "INIT_LIST_HEAD(&arvif->list);")
    add = once(station, "list_add(&arvif->list, &ar->arvifs);")
    assert station.index(reset) < station.index(init) < station.index(add)
    clear = once(close, "memset(sdata->vif.drv_priv, 0, local->hw.vif_data_size);")
    fixture = Path(__file__).with_suffix(".c").read_text()
    actual = "\n".join([
        function(linux / "include/linux/list.h", "INIT_LIST_HEAD"),
        function(linux / "lib/list_debug.c", "__list_add_valid_or_report"),
        "#define __list_add_valid __list_add_valid_or_report",
        function(linux / "include/linux/list.h", "__list_add"),
        function(linux / "include/linux/list.h", "list_add"),
        function(linux / "include/linux/list.h", "__list_del"),
        function(linux / "include/linux/list.h", "__list_del_entry"),
        function(linux / "include/linux/list.h", "list_del_init"),
        halt,
        function(ath / "wow.c", "ath11k_wow_op_resume"),
        function(ath / "core.c", "ath11k_core_post_reconfigure_recovery"),
        function(mac / "util.c", "ieee80211_handle_reconfig_failure"),
        function(mac / "driver-ops.c", "drv_remove_interface"),
    ])
    for tag, code in [("CALLBACKS", actual), ("CLEAR", clear), ("RESET", reset), ("INIT", init), ("ADD", add)]:
        fixture = fixture.replace(once(fixture, "/* " + tag + " */"), code)
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "replay"
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra",
                        "-Werror", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                        "-x", "c", "-", "-o", str(exe)], input=fixture, text=True, check=True)
        subprocess.run([str(exe)], timeout=5, check=True)


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("enable assertions")
    replay(*map(Path, sys.argv[1:]))
