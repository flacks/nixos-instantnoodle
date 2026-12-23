"""Apply one reviewed, fixed-size refresh guard to a separate trial copy."""

from hashlib import sha256
from pathlib import Path
import sys

STOCK = "78a4b240ff23b049f3bb5ba0ccf40fdcac83758cabc1eb9d2ec7b6e705503ce9"
GUARDED = "95d7c5fcf6060f73fe8fff0156e2b82d562fdb2def7716afca5012a02c8846d0"
START = 0x1A1E08
END = 0x1A1E40

source, block, result = map(Path, sys.argv[1:])
original = source.read_bytes()
if sha256(original).hexdigest() != STOCK:
    sys.exit("Unsupported SurfaceFlinger")
guard = block.read_bytes()
if len(guard) != END - START:
    sys.exit("Bad guard size")
patched = original[:START] + guard + original[END:]
if sha256(patched).hexdigest() != GUARDED:
    sys.exit("Unexpected trial image")
with result.open("xb") as output:
    output.write(patched)
