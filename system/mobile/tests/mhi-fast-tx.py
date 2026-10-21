"""Host TX after fast-state publication must wake even with runtime PM disabled."""
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile


def function(source, name):
    start = re.search(r"^static int " + re.escape(name) + r"\(", source, re.M).start()
    signature = source.index(name + "(", start)
    return source[start:source.index("\n}", signature) + 2]


root = Path(sys.argv[1])/"drivers/bus/mhi/host"
callbacks = function((root/"pci_generic.c").read_text(), "mhi_pci_runtime_get")
callbacks += "\n"+function((root/"main.c").read_text(), "mhi_queue")
harness = Path(__file__).with_suffix(".c").read_text().replace("/* CALLBACKS */", callbacks)
with tempfile.TemporaryDirectory(prefix="mhi-fast-tx-", dir=os.environ.get("NIX_BUILD_TOP")) as d:
    c, exe = Path(d)/"test.c", Path(d)/"test"
    c.write_text(harness)
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
