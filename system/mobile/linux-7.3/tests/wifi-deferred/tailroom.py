"""Run the same synthetic station teardown against two mac80211 source trees.

Usage: python3 -B tailroom.py /path/to/linux-7.3.7 /path/to/candidate
No device, network traffic or key material is needed.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "wifi-recovery"))
from replay import function, once


def callbacks(tree):
    key = tree / "net/mac80211/key.c"
    names = [
        "update_vlan_tailroom_need_count", "increment_tailroom_need_count",
        "decrease_tailroom_need_count", "ieee80211_key_enable_hw_accel",
        "ieee80211_key_disable_hw_accel", "__ieee80211_key_destroy",
        "ieee80211_reenable_keys",
    ]
    code = [function(key, name) for name in names]
    # Exercise both orders of pending decrements relative to interface close.
    for name in ("ieee80211_free_keys_iface", "ieee80211_delayed_tailroom_dec"):
        source = function(key, name)
        a = source.index(once(source, "decrease_tailroom_need_count(sdata,"))
        end = once(source, "sdata->crypto_tx_tailroom_pending_dec = 0;")
        body = source[a:source.index(end) + len(end)]
        code.append(f"static void {name}(struct ieee80211_sub_if_data *sdata) {{ {body} }}")
    close = function(key, "ieee80211_free_keys")
    warning, = re.findall(r"WARN_ON_ONCE\(sdata->crypto_tx_tailroom_needed_cnt \|\|\s+"
                          r"sdata->crypto_tx_tailroom_pending_dec\);", close)
    code.append("static void close_check(struct ieee80211_sub_if_data *sdata) { " + warning + " }")
    free_sta = function(key, "ieee80211_free_sta_keys")
    if len(re.findall(r"__ieee80211_key_destroy\(key, key->sdata->vif.type ==\s+"
                      r"NL80211_IFTYPE_STATION\);", free_sta)) != 2:
        raise ValueError("check station destroy policy")
    return "\n".join(code)


def run(tree, mode):
    fixture = Path(__file__).with_suffix(".c").read_text()
    src = fixture.replace(once(fixture, "/* CALLBACKS */"), callbacks(tree))
    with tempfile.TemporaryDirectory() as tmp:
        binary = str(Path(tmp) / "test")
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", "-fno-sanitize-recover=all", "-x", "c", "-",
                        "-o", binary], text=True, input=src, check=True)
        subprocess.run([binary, mode], timeout=5, check=True)


if __name__ == "__main__":
    original, candidate = map(Path, sys.argv[1:])
    run(original, "baseline")
    run(candidate, "candidate")
