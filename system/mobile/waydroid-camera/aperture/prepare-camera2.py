#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Compile the patched CameraX class as app source while preserving its AAR resources."""
import hashlib
import io
import subprocess
import sys
import urllib.request
import zipfile
from pathlib import Path

root = Path(sys.argv[1]).resolve()
recipe = Path(__file__).resolve().parent
version = "1.4.0-alpha04"
artifact = f"camera-camera2-{version}"
coordinate = Path("androidx/camera/camera-camera2") / version
registry = (
    "https://raw.githubusercontent.com/lineage-next/camerax-aperture/"
    "c8fdd97d7a0a080cb520acd7855717b9f60cec1f/.m2/"
)
class_path = "androidx/camera/camera2/internal/SupportedSurfaceCombination"
java_root = root / "app/src/main/java"
maven = root / "canary-maven" / coordinate
maven.mkdir(parents=True)
source_path = java_root / (class_path + ".java")

def verify(data, sha256):
    if hashlib.sha256(data).hexdigest() != sha256:
        raise ValueError("Unexpected CameraX input checksum")
    return data

def download(suffix, sha256):
    url = f"{registry}{coordinate}/{artifact}{suffix}"
    with urllib.request.urlopen(url, timeout=45) as response:
        return verify(response.read(), sha256)

with zipfile.ZipFile(io.BytesIO(download("-sources.jar",
        "d875779bf3a5eb9477dc6bbc0fb443d799f395cd332e0f4b7a2336d1c4af04aa"))) as sources:
    source_path.write_bytes(sources.read(class_path + ".java"))
subprocess.run(["patch", "-p1", "-i", str(recipe / "camera2.patch")], cwd=java_root, check=True)

# The compiler generates all nested classes of the replaced Java source again.
aar = verify((root / "app/libs" / coordinate / (artifact + ".aar")).read_bytes(),
        "4e76eb022076c34d55e74dbe1496dd1994c4f94280e659a350ce9cd168390a02")
with zipfile.ZipFile(io.BytesIO(aar)) as original, zipfile.ZipFile(maven / (artifact + ".aar"), "w") as patched:
    for item in original.infolist():
        data = original.read(item.filename)
        if item.filename == "classes.jar":
            replacement = io.BytesIO()
            with zipfile.ZipFile(io.BytesIO(data)) as classes, zipfile.ZipFile(replacement, "w") as kept:
                for member in classes.infolist():
                    if member.filename == class_path + ".class" or member.filename.startswith(class_path + "$"):
                        continue
                    kept.writestr(member, classes.read(member.filename))
            data = replacement.getvalue()
        patched.writestr(item, data)

# The original .module references the upstream AAR hash, so use its identical POM dependency list.
pom = download(".pom", "0033e80d9b7a72e4d89f7c84ef7802ae8d3ef46802ef7488eb05ffe84f0a4248")
pom = pom.replace(b"do_not_remove: published-with-gradle-metadata", b"use POM for the canary classifier")
(maven / (artifact + ".pom")).write_bytes(pom)
