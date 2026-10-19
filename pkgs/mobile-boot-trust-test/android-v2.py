"""Inspect the narrow Android v2 envelope used by this Mobile NixOS port.

Input must come from the authenticated sealed buffer. This validates geometry,
not executable behavior, FDT semantics, firmware trust or the running kernel.
"""
import struct

BOOT_LIMIT = 96 * 1024**2


def parts(data):
    if not 4096 <= len(data) <= BOOT_LIMIT or data[:8] != b'ANDROID!':
        raise ValueError('Invalid Android boot extent/magic')
    def word(offset):
        return struct.unpack_from('<I', data, offset)[0]
    if (word(36), word(40), word(1644)) != (4096, 2, 1660):
        raise ValueError('Unsupported page/header format')
    if word(24) or word(1632) or struct.unpack_from('<Q', data, 1636)[0]:
        raise ValueError('Unsupported secondary/recovery payload')
    encoded = bytes(data[64:576]) + bytes(data[608:1632])
    command, separator, padding = encoded.partition(b'\0')
    if not separator or any(padding) or any(c < 32 or c > 126 for c in command):
        raise ValueError('Invalid command line encoding')
    result = dict(command_line=command.decode('ascii'))
    offset = 4096
    for name, size in [('kernel', word(8)), ('initrd', word(16)), ('dtb', word(1648))]:
        padded = (size + 4095) // 4096 * 4096
        if not size or size > len(data) - offset or padded > len(data) - offset:
            raise ValueError('Truncated or empty payload')
        result[name] = memoryview(data)[offset:offset + size]
        offset += padded
    # This parser consumes the hash-covered original image, not the appended
    # partition padding/AVB footer. Reject otherwise unexplained trailing data.
    if offset != len(data):
        raise ValueError('Unexpected bytes after payloads')
    dtb = result['dtb']
    if len(dtb) < 40 or struct.unpack_from('>II', dtb) != (0xd00dfeed, len(dtb)):
        raise ValueError('Invalid FDT envelope')
    return result
