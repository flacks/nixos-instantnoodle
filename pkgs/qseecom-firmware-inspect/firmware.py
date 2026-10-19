#!/usr/bin/env python3
"""Inspect the split ELF64 firmware profile used by OnePlus 8 Goodix TAs.

Offline only. This neither verifies a Qualcomm signature nor loads an app.
QSEECom input is MDT followed by every numbered segment, without ELF padding.
An ELF reconstructed at p_offset is a separate, analysis-only representation.
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

ELF = struct.Struct("<16sHHIQQQIHHHHHH")
PHDR = struct.Struct("<IIQQQQQQ")
MAX_SIZE = 64 * 1024 * 1024


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_bounded(path, limit):
    with path.open("rb") as stream:
        data = stream.read(limit + 1)
    require(len(data) <= limit, f"{path.name}: exceeds size limit")
    return data


def digest(data):
    return hashlib.sha256(data).hexdigest()


def inspect(directory, name):
    require(re.fullmatch(r"[A-Za-z0-9_-]{1,63}", name), "invalid application name")
    mdt = read_bounded(directory / f"{name}.mdt", 65536)
    require(len(mdt) >= ELF.size, "truncated ELF header")
    ident, kind, machine, version, entry, phoff, _, _, ehsize, phsize, count, _, _, _ = ELF.unpack_from(mdt)
    require(ident[:7] == b"\x7fELF\x02\x01\x01", "expected little-endian ELF64 version 1")
    require((kind, machine, version) == (3, 183, 1), "expected AArch64 ET_DYN version 1")
    require(ehsize == ELF.size and phsize == PHDR.size, "unexpected header sizes")
    require(2 <= count <= 100, "unsupported program header count")
    require(phoff >= ehsize and phoff + count * phsize <= len(mdt), "program headers outside MDT")

    headers = []
    segments = []
    total = len(mdt)
    for i in range(count):
        typ, flags, offset, vaddr, paddr, size, memsize, align = PHDR.unpack_from(mdt, phoff + i * phsize)
        require(size <= MAX_SIZE and offset + size <= MAX_SIZE, f"segment {i}: excessive file range")
        require(total + size <= MAX_SIZE, "packed image exceeds size limit")
        require(align in (0, 1) or align & (align - 1) == 0, f"segment {i}: invalid alignment")
        if typ == 1:
            require(size <= memsize, f"segment {i}: file size exceeds memory size")
            require(vaddr + memsize < 1 << 64, f"segment {i}: virtual range overflow")
            require(align <= 1 or (offset - vaddr) % align == 0, f"segment {i}: incongruent alignment")
        filename = f"{name}.b{i:02d}"
        data = read_bounded(directory / filename, size)
        require(len(data) == size, f"{filename}: segment size mismatch")
        headers.append(dict(index=i, type=typ, flags=flags, file_offset=offset,
                            virtual_address=vaddr, physical_address=paddr,
                            file_size=size, memory_size=memsize, alignment=align,
                            name=filename, packed_offset=total, sha256=digest(data)))
        segments.append(data)
        total += size

    # This profile stores the ELF/program headers in b00 and Qualcomm's hash /
    # certificate segment in b01. Signature authentication remains TZ's job.
    require(headers[0]["type"] == 0 and headers[0]["file_offset"] == 0,
            "unsupported header segment")
    require(len(segments[0]) >= phoff + count * phsize, "b00 omits program headers")
    require(headers[1]["type"] == 0 and headers[1]["flags"] & 0x07000000 == 0x02000000,
            "unsupported hash segment")
    require(mdt == segments[0] + segments[1], "MDT differs from header and hash segments")

    # Check overlaps byte-for-byte, including zero bytes: PT_DYNAMIC normally
    # overlaps a PT_LOAD segment and must describe identical file contents.
    for i, current in enumerate(headers):
        for j, earlier in enumerate(headers[:i]):
            start = max(current["file_offset"], earlier["file_offset"])
            end = min(current["file_offset"] + current["file_size"],
                      earlier["file_offset"] + earlier["file_size"])
            if start < end:
                a = segments[i][start - current["file_offset"]:end - current["file_offset"]]
                b = segments[j][start - earlier["file_offset"]:end - earlier["file_offset"]]
                require(a == b, f"segments {j}/{i}: conflicting ELF overlap")

    elf = bytearray(max(h["file_offset"] + h["file_size"] for h in headers))
    for h, data in zip(headers, segments):
        elf[h["file_offset"]:h["file_offset"] + len(data)] = data
    packed = mdt + b"".join(segments)
    report = dict(profile="qseecom-split-aarch64-v1", application=name,
                  signature_verified=False, entry_point=entry,
                  mdt_size=len(mdt), mdt_sha256=digest(mdt), segments=headers,
                  packed_size=len(packed), packed_sha256=digest(packed),
                  analysis_elf_size=len(elf), analysis_elf_sha256=digest(elf))
    return report, packed, elf


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("application")
    parser.add_argument("--analysis-elf", type=Path,
                        help="create an ELF for disassembly; never use it as QSEECom input")
    parser.add_argument("--packed-image", type=Path,
                        help="create MDT plus numbered segments; does not load or execute it")
    args = parser.parse_args()
    try:
        report, packed, elf = inspect(args.directory, args.application)
        # Refuse clobbering evidence and discourage accidental duplicate copies.
        for path in (args.analysis_elf, args.packed_image):
            require(path is None or not path.exists(), f"output already exists: {path}")
        require(args.analysis_elf is None or args.packed_image is None or
                args.analysis_elf.resolve() != args.packed_image.resolve(), "outputs must differ")
        for path, data in ((args.analysis_elf, elf), (args.packed_image, packed)):
            if path is not None:
                with path.open("xb") as stream:
                    stream.write(data)
        print(json.dumps(report, indent=2))
    except (OSError, ValueError) as error:
        parser.exit(1, f"firmware inspection failed: {error}\n")


if __name__ == "__main__":
    main()
