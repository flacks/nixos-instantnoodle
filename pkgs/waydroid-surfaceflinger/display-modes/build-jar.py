"""Build the missing-policy trial for the pinned, unsigned Waydroid framework."""
from hashlib import sha1, sha256
from io import BytesIO
from pathlib import Path
from struct import pack_into, unpack_from
import sys
from zipfile import ZIP_STORED, ZipFile
from zlib import adler32, crc32


ORIGINAL = "2634ae4c9f2d8fcb9e3cf269606bd8f0e99ae8b53dd04beaa409dde7842a72cb"
TRIAL = "0b7b1c664e059b4f58945f1186f563f88291cfbaaf11d383c07a1726217f75bb"


def replace(data, start, original, replacement):
    old, new = bytes.fromhex(original), bytes.fromhex(replacement)
    end = start + len(old)
    if data[start:end] != old or len(new) != len(old):
        raise ValueError("Unexpected method layout")
    data[start:end] = new


def build(source):
    if sha256(source).hexdigest() != ORIGINAL:
        raise ValueError("Unsupported services.jar")
    with ZipFile(BytesIO(source)) as archive:
        info = archive.infolist()[0]
        if (info.filename != "classes.dex" or info.compress_type != ZIP_STORED
                or info.header_offset != 0 or info.flag_bits & 8):
            raise ValueError("Expected first DEX stored with local CRC")
        start = 30 + sum(unpack_from("<HH", source, 26))
        directory = archive.start_dir
        dex = bytearray(archive.read(info))
    # LocalDisplayDevice.updateDisplayModesLocked, DEX PC 0x147..0x158.
    # Hold mDisplayModeSpecs in v7 across findMatchingModeIdLocked, saving
    # the second object load. Keep both baseModeId reads and every exit.
    # v12 is INVALID_MODE_ID (-1). Branch directly to the existing retry
    # block at 0x18b on null settings (v15) before reading defaultMode.
    replace(dex, 0x4FFCAE,
            "54b6 fd65 5266 0764 32c6 4700 52f6 0e11 7020 0fc1 6b00 0a06 32c6 3800 54b7 fd65 5277 0764",
            "54b7 fd65 5276 0764 32c6 4700 380f 3e00 52f6 0e11 7020 0fc1 6b00 0a06 32c6 3600 5277 0764")
    # Shift the line 388 marker to PC 0x155 and keep line 398 at 0x18b.
    replace(dex, 0x66D1C2, "6c 01 38 18", "8a 01 36 18")
    # Standard DEX 039 and ZIP build fields. Keep offsets and alignment.
    dex[12:32] = sha1(dex[32:]).digest()
    pack_into("<I", dex, 8, adler32(dex[12:]))
    result = bytearray(source)
    result[start:start + len(dex)] = dex
    for offset in (14, directory + 16):
        pack_into("<I", result, offset, crc32(dex))
    with ZipFile(BytesIO(result)) as archive:
        if archive.testzip() is not None or archive.read("classes.dex") != dex:
            raise ValueError("Corrupt output archive")
    actual = sha256(result).hexdigest()
    if actual != TRIAL:
        raise ValueError(f"Unexpected output {actual}")
    return result


if __name__ == "__main__":
    payload = build(Path(sys.argv[1]).read_bytes())
    with Path(sys.argv[2]).open("xb") as output:
        output.write(payload)
