"""Apply two fixed-size display guards to a separate trial copy."""

from hashlib import sha256
from pathlib import Path
import sys

STOCK = "78a4b240ff23b049f3bb5ba0ccf40fdcac83758cabc1eb9d2ec7b6e705503ce9"
GUARDED = "8a7f63e77e6d746da8a8ca82c5ae5ba983525e8aa630bb41b1065e3a45694b31"

source, refresh, enumeration, result = map(Path, sys.argv[1:])
patched = bytearray(source.read_bytes())
if sha256(patched).hexdigest() != STOCK:
    sys.exit("Unsupported SurfaceFlinger")
for path, start, end in (
    (refresh, 0x1A1E08, 0x1A1E40),
    (enumeration, 0x1BA50C, 0x1BA5DC),
):
    guard = path.read_bytes()
    if len(guard) != end - start:
        sys.exit("Bad guard size")
    patched[start:end] = guard
if sha256(patched).hexdigest() != GUARDED:
    sys.exit("Unexpected trial image")
with result.open("xb") as output:
    output.write(patched)
