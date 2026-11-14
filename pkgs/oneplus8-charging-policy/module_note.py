"""Extract one selected charger module's GNU note at build time.

Author: Jean Lucas <jean@4ray.co>.
"""
import argparse
import gzip
import lzma
from pathlib import Path
import struct
import subprocess
import tempfile


def extract_module_note(modules, output, *, objcopy='objcopy', zstd='zstd'):
    candidates = sorted(p for p in Path(modules).rglob('qcom_smbx.ko*') if p.is_file())
    if len(candidates) != 1:
        raise ValueError('exactly one selected qcom_smbx module required')
    source = candidates[0]
    data = source.read_bytes()
    if source.name.endswith('.ko.xz'):
        data = lzma.decompress(data)
    elif source.name.endswith('.ko.gz'):
        data = gzip.decompress(data)
    elif source.name.endswith('.ko.zst'):
        data = subprocess.run([zstd, '-d', '-c', str(source)], check=True, capture_output=True).stdout
    elif not source.name.endswith('.ko'):
        raise ValueError('unsupported module compression')
    with tempfile.TemporaryDirectory(prefix='charger-module-note-') as directory:
        module = Path(directory) / 'module.ko'
        note = Path(directory) / 'note'
        module.write_bytes(data)
        process = subprocess.run([objcopy, '--dump-section', f'.note.gnu.build-id={note}', str(module)],
                                 capture_output=True, text=True)
        if process.returncode or not note.exists():
            raise ValueError('selected module has no readable build note')
        data = note.read_bytes()
    if len(data) < 20 or len(data) > 256:
        raise ValueError('invalid selected module note size')
    namesz, descsz, kind = struct.unpack('<III', data[:12])
    if (namesz != 4 or kind != 3 or not 4 <= descsz <= 64 or data[12:16] != b'GNU\0'
            or len(data) != 16 + (descsz + 3) // 4 * 4):
        raise ValueError('selected module note is not a complete GNU build ID')
    with Path(output).open('xb') as stream:
        stream.write(data)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('modules', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--objcopy', default='objcopy')
    parser.add_argument('--zstd', default='zstd')
    args = parser.parse_args()
    extract_module_note(args.modules, args.output, objcopy=args.objcopy, zstd=args.zstd)
