"""Check the controller change independently of dexlib2 and preserve all resources."""
from pathlib import Path
from struct import unpack_from
import sys
from zipfile import ZIP_STORED, ZipFile, ZipInfo

SIGNATURES = {"META-INF/CERT.RSA", "META-INF/CERT.SF", "META-INF/MANIFEST.MF"}


def methods(data):
    """Index code items in the pinned DEX 039 by their stable method IDs."""
    def uleb():
        nonlocal pos
        value = 0
        for shift in range(0, 35, 7):
            byte = data[pos]
            pos += 1
            value |= (byte & 127) << shift
            if byte < 128:
                return value
        raise ValueError("invalid class data")

    count, start = unpack_from("<II", data, 96)
    result = {}
    for index in range(count):
        pos, = unpack_from("<I", data, start + 32 * index + 24)
        if not pos:
            continue
        static, instance, direct, virtual = [uleb() for _ in range(4)]
        for _ in range(2 * (static + instance)):
            uleb()
        for size in (direct, virtual):
            method = 0
            for _ in range(size):
                method += uleb()
                flags, code = uleb(), uleb()
                if not code:
                    continue
                registers, inputs, outs, tries, _, length = unpack_from("<4HII", data, code)
                instructions = data[code + 16:code + 16 + 2 * length]
                assert method not in result
                result[method] = ((flags, registers, inputs, tries), outs, instructions)
    return result


def check_code(original, fixed):
    # Require identical type, field and method indices. The debug line table
    # and class layout are repacked, so compare actual method bodies by ID.
    for offset, width in [(64, 4), (80, 8), (88, 8)]:
        count, start = unpack_from("<II", original, offset)
        assert (count, start) == unpack_from("<II", fixed, offset)
        end = start + width * count
        assert original[start:end] == fixed[start:end]
    before, after = methods(original), methods(fixed)
    assert before.keys() == after.keys() and len(before) == 50451
    for method, (frame, outs, body) in before.items():
        new_frame, new_outs, new_body = after[method]
        # The writer discards unused outgoing argument slots.
        assert frame == new_frame and new_outs <= outs
        if method == 0x8B4B:
            # onConfigChanged: ordinary branch skips the 21 new code units.
            # On a missing bar, fall through to the original loop. Its back
            # edge remains relative to the old loop header, after our code.
            assert body[180:184] == bytes.fromhex("3801 6b00")
            addition = bytes.fromhex(
                "3801 8000 5480 165d 5482 0e5d 6e10 3e06 0200 0a02 "
                "6e20 9314 2000 0a00 3800 0900 5480 135d 5400 675c 6e20 068d 9000")
            assert new_body == body[:180] + addition + body[184:]
        else:
            assert body == new_body, hex(method)
    assert 0x8B4B in before


def prepare(source, dex):
    check_code(source.read("classes.dex"), dex)
    with ZipFile("unsigned.apk", "x") as target:
        for entry in source.infolist():
            name = entry.filename
            if name in SIGNATURES:
                continue
            meta = ZipInfo(name, entry.date_time)
            meta.compress_type = entry.compress_type
            meta.create_system = entry.create_system
            meta.external_attr = entry.external_attr
            target.writestr(meta, dex if name == "classes.dex" else source.read(name))


def verify(source, dex):
    with ZipFile("SystemUI.apk") as built:
        assert built.testzip() is None
        assert len(built.namelist()) == len(set(built.namelist()))
        assert set(built.namelist()) == set(source.namelist()) - SIGNATURES
        for entry in built.infolist():
            name = entry.filename
            assert entry.compress_type == source.getinfo(name).compress_type
            assert built.read(name) == (dex if name == "classes.dex" else source.read(name))
            if entry.compress_type == ZIP_STORED:
                built.fp.seek(entry.header_offset + 26)
                lengths = unpack_from("<HH", built.fp.read(4))
                assert (entry.header_offset + 30 + sum(lengths)) % 4 == 0


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("verification requires assertions")
    with ZipFile("original.apk") as source:
        {"prepare": prepare, "verify": verify}[sys.argv[1]](source, Path("fixed.dex").read_bytes())
