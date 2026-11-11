#!/usr/bin/env python3
"""Check the evaluated build contract without realizing the ARM package."""
import json
from pathlib import Path
import sys

contract=json.loads(Path(sys.argv[1]).read_text())
post=contract["postPatch"]
positions=[post.find(name) for name in ("reconnect.patch","gvc.patch","session.patch","suspend.patch","capture.patch")]
assert all(i>=0 for i in positions), "Shared Phosh build is missing playback patches"
assert positions==sorted(positions), "Playback patches must follow GVC materialization/reconnect"
for name in ("test-gvc.py","test-capture.py","test-session.py","test-suspend.py","test-init.py","test-uncertain.py"):
    assert name in contract["postBuild"], "Missing native build-time check: "+name
assert contract["system"]=="aarch64-linux", "Phone package must target native ARM builders"
print("Evaluated shared Phosh patch order and native test wiring pass")
