from pathlib import Path
import hashlib

b = Path('firmware.bin').read_bytes()
assert len(b) == 605940
assert hashlib.sha256(b).hexdigest() == 'dd00d2422751b0cdbdfb67428c45f70254c43c6e013fda10bc2731cd87b35148'
with Path('firmware_blob.h').open('w') as f:
    f.write('static const unsigned char firmware_blob[] = {\n')
    for i in range(0, len(b), 32):
        f.write(','.join(str(x) for x in b[i:i+32]) + ',\n')
    f.write('};\nstatic const unsigned int firmware_blob_len = sizeof(firmware_blob);\n')

config_files = [
    ('hw', 'dig', 32, '5df6e0e2761359d30a8275058e299fcc0381534545f55cf43e41983f5d4c9456'),
    ('hw', 'txt', 610, 'c5c18ad12df17f8184d3242826adeb8fa6b4dfd79f2ca6f2255abacf805c3ae5'),
    ('sw', 'dig', 32, '8f5c0a9b035fab8baccf02978628c600a791de3044c5b305e127f09e34f5981d'),
    ('sw', 'txt', 13983, '33ace312e376bb1ff55cd39828f325952fc29556101a309e137c05b9e4ffe967'),
]
with Path('firmware_blob.h').open('a') as f:
    for family, ext, size, digest in config_files:
        data = Path(f'mbn_{family}.{ext}').read_bytes()
        assert len(data) == size and hashlib.sha256(data).hexdigest() == digest
        f.write(f'static const unsigned char mcfg_{family}_{ext}[] = {{\n')
        for i in range(0, len(data), 32):
            f.write(','.join(str(x) for x in data[i:i+32]) + ',\n')
        f.write('};\n')
