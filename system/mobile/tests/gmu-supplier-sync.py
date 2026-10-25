"""Run the production GMU registration/component callbacks in a small C fixture.

This checks the driver-core boundary and callback error propagation. It does not
emulate GMU firmware, rendering, generic-PM-domain internals or physical power.
"""
import os
from pathlib import Path
import re
import resource
import subprocess
import sys
import tempfile


def function(source, name):
    match = re.search(r"^(?:static )?(?:int|void) (?:__init |__exit )?" + name + r"\(", source, re.M)
    assert match, "missing production GMU driver callback: " + name
    return source[match.start():source.index("\n}", match.start()) + 2]


def declaration(source, name):
    match = re.search(r"^static (?:const )?struct [\w]+ " + name + r"(?:\[\])? = \{", source, re.M)
    assert match, "missing production GMU driver declaration: " + name
    return source[match.start():source.index("\n};", match.start()) + 3]


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    root = Path(sys.argv[1])
    gmu = (root / "drivers/gpu/drm/msm/adreno/a6xx_gmu.c").read_text()
    adreno = (root / "drivers/gpu/drm/msm/adreno/adreno_device.c").read_text()
    gpu = (root / "drivers/gpu/drm/msm/adreno/a6xx_gpu.c").read_text()
    constructor = gpu[gpu.index("static struct msm_gpu *a6xx_gpu_init("):]
    constructor = constructor[:constructor.index("\n}")]
    # A devfreq callback can become visible inside adreno_gpu_init(). Retain
    # the original constructor's early lock setup rather than reinitializing
    # it in the later GMU component callback.
    assert "mutex_init(&a6xx_gpu->gmu.lock);" in constructor, "GMU lock missing before devfreq publication"
    assert constructor.index("mutex_init(&a6xx_gpu->gmu.lock);") < constructor.index("adreno_gpu_init(")
    assert "mutex_init(&gmu->lock);" not in gmu, "GMU component reinitializes a published lock"
    assert "__free(device_node)" in constructor and "of_node_put(node)" not in constructor, "GMU node ownership changed"
    functions = [function(gmu, n) for n in [
        "a6xx_gmu_bind", "a6xx_gmu_unbind", "a6xx_gmu_probe", "a6xx_gmu_remove",
        "adreno_gmu_register", "adreno_gmu_unregister",
    ]]
    callbacks = declaration(gmu, "a6xx_gmu_bind_ops")
    matches = declaration(gmu, "a6xx_gmu_dt_match")
    driver = declaration(gmu, "adreno_gmu_driver")
    # Registration functions need the real driver declaration before their body.
    production = "\n\n".join(functions[:2] + [callbacks] + functions[2:4]
                              + [matches, driver] + functions[4:]
                              + [function(adreno, "adreno_register"), function(adreno, "adreno_unregister")])
    fixture = Path(__file__).with_suffix(".c").read_text().replace("/* PRODUCTION CALLBACKS */", production)
    with tempfile.TemporaryDirectory(prefix="gmu-supplier-sync-") as tmp:
        tmp = Path(tmp)
        (tmp / "test.c").write_text(fixture)
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", str(tmp / "test.c"), "-o", str(tmp / "test")], check=True)
        subprocess.run([str(tmp / "test")], check=True, timeout=5)


if __name__ == "__main__":
    main()
