"""Linux VM fixture: receive libavb's sealed bytes and keep payload FDs sealed.

The verifier, this harness and QEMU are trusted host processes. This transport
does not establish firmware trust or authenticate a mutable host executable.
"""
import array
from contextlib import contextmanager
import fcntl
import os
import socket
import stat
import struct
import subprocess

SEALS = fcntl.F_SEAL_WRITE | fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SEAL
BOOT_LIMIT = 32 * 1024**2


def checked_boot(fd, *, boot_limit=BOOT_LIMIT):
    if type(boot_limit) is not int or not BOOT_LIMIT <= boot_limit <= 96 * 1024**2:
        raise ValueError('Invalid trusted boot limit')
    st = os.fstat(fd)
    if not stat.S_ISREG(st.st_mode) or not 1660 <= st.st_size <= boot_limit:
        raise ValueError('Invalid boot buffer size/type')
    if fcntl.fcntl(fd, fcntl.F_GET_SEALS) & SEALS != SEALS:
        raise ValueError('Unsealed boot buffer')
    data = os.pread(fd, st.st_size, 0)
    if len(data) != st.st_size:
        raise ValueError('Short boot buffer read')
    return data


@contextmanager
def verify_boot(command, bounded, *, boot_limit=BOOT_LIMIT):
    """The sole accepted transport is one packet and one sealed boot FD.

    Rejections must return EOF without any descriptor. Ownership is scoped even
    when parsing or a later VM assertion fails; no file is published on disk.
    """
    fds = []
    parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    with parent, child:
        try:
            result = subprocess.run(command + ['--handoff-fd', str(child.fileno())],
                capture_output=True, text=True, timeout=30, preexec_fn=bounded,
                pass_fds=(child.fileno(),))
            child.close()
            parent.settimeout(2)
            packet, ancillary, flags, _ = parent.recvmsg(2, socket.CMSG_SPACE(4 * array.array('i').itemsize),
                                                       socket.MSG_CMSG_CLOEXEC)
            valid_ancillary = True
            for level, kind, raw in ancillary:
                if (level, kind) != (socket.SOL_SOCKET, socket.SCM_RIGHTS):
                    valid_ancillary = False
                    continue
                received = array.array('i')
                received.frombytes(raw[:len(raw) - len(raw) % received.itemsize])
                fds.extend(received)
            if flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC) or not valid_ancillary:
                raise ValueError('Invalid boot transport packet')
            if result.returncode == 0:
                if packet != b'B' or len(fds) != 1 or parent.recv(1):
                    raise ValueError('Missing or duplicate boot descriptor')
                checked_boot(fds[0], boot_limit=boot_limit)
                yield result, fds[0]
            else:
                if packet or fds:
                    raise ValueError('Rejected verification published a payload')
                yield result, None
        finally:
            for fd in fds:
                os.close(fd)


def boot_parts(data, base_cmdline):
    def word(offset):
        return struct.unpack_from('<I', data, offset)[0]
    if len(data) < 1660 or data[:8] != b'ANDROID!' or (word(36), word(40)) != (4096, 2):
        raise ValueError('Unsupported Android boot header')
    if word(24) or word(1632) or struct.unpack_from('<Q', data, 1636)[0] or word(1644) != 1660:
        raise ValueError('Unsupported secondary/recovery payload or header size')
    kernel_size, ramdisk_size = word(8), word(16)
    ramdisk_offset = 4096 + (kernel_size + 4095) // 4096 * 4096
    dtb_offset = ramdisk_offset + (ramdisk_size + 4095) // 4096 * 4096
    marker = b'X86 VM FIXTURE: NO DEVICE TREE\n'
    if not kernel_size or not ramdisk_size or dtb_offset + len(marker) > len(data):
        raise ValueError('Truncated boot payload')
    if word(1648) != len(marker) or data[dtb_offset:dtb_offset + len(marker)] != marker:
        raise ValueError('Unexpected x86 DTB marker')
    cmdline = (data[64:576] + data[608:1632]).split(b'\0', 1)[0].decode('ascii')
    if cmdline != base_cmdline:
        raise ValueError('Unexpected signed command line')
    return data[4096:4096 + kernel_size], data[ramdisk_offset:ramdisk_offset + ramdisk_size]


@contextmanager
def sealed_payload(data, name):
    fd = os.memfd_create(name, os.MFD_CLOEXEC | os.MFD_ALLOW_SEALING)
    try:
        remaining = memoryview(data)
        while remaining:
            n = os.write(fd, remaining)
            if n <= 0:
                raise OSError('Short payload write')
            remaining = remaining[n:]
        fcntl.fcntl(fd, fcntl.F_ADD_SEALS, SEALS)
        if fcntl.fcntl(fd, fcntl.F_GET_SEALS) & SEALS != SEALS:
            raise ValueError('Unsealed extracted payload')
        yield fd
    finally:
        os.close(fd)
