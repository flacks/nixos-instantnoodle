"""Compare the Android 13 platform exports and check the isolated probe loader."""
import re
import subprocess


def readelf(file, option):
    return subprocess.check_output(["llvm-readelf", "-W", option, file], text=True)


def dynamic_section(path):
    if "AArch64" not in readelf(path, "-h"):
        raise ValueError(f"Not ARM64: {path}")
    dynamic = readelf(path, "-d")
    if "RPATH" in dynamic or "RUNPATH" in dynamic:
        raise ValueError(f"Unexpected library search path: {path}")
    return dynamic


def interface(path):
    dynamic = dynamic_section(path)
    libraries = set(re.findall(r"\((NEEDED|SONAME)\).*?\[(.*?)\]", dynamic))
    exports = set()
    for line in readelf(path, "--dyn-syms").splitlines():
        fields = line.split()
        if len(fields) < 8 or fields[4] != "GLOBAL" or fields[6] == "UND":
            continue
        _, _, size, kind, _, visibility, _, name = fields[:8]
        exports.add((name, kind, visibility, int(size) if kind == "OBJECT" else None))
    if ("SONAME", "libhidlbase.so") not in libraries or not exports:
        raise ValueError(f"Missing dynamic interface: {path}")
    return libraries, exports


baseline = interface("libs/libhidlbase.so")
candidate = interface("libhidlbase.so")
if baseline != candidate:
    for a, b in zip(baseline, candidate):
        if a != b:
            raise ValueError(f"Changed dynamic interface: {a ^ b}")
dynamic_section("decoder")
if "Requesting program interpreter: /system/bin/linker64]" not in readelf("decoder", "-l"):
    raise ValueError("Missing Android dynamic linker")
print(f"Matched {len(baseline[1])} strong exports, SONAME and dependencies")
