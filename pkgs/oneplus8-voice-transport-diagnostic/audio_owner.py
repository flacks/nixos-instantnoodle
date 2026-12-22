"""Revalidate an already qualified AudioPD without a round trip to PID 1."""

import os
from pathlib import Path
import re
import select


GROUP = Path("sys/fs/cgroup/system.slice/oneplus8-audio-pd.service")


def require(config, root=Path("/")):
    # Preparation pins systemd's MainPID and InvocationID. This Type=exec unit
    # runs hexagonrpcd directly, with one process and no delegated children.
    owner = config.get("audio_pd")
    if not isinstance(owner, dict) or set(owner) != {"pid", "invocation"}:
        raise RuntimeError("Invalid qualified AudioPD owner")
    pid, token = owner["pid"], owner["invocation"]
    if (not isinstance(pid, str) or not re.fullmatch(r"[1-9][0-9]{0,8}", pid)
            or not isinstance(token, str) or not re.fullmatch(r"[0-9a-f]{32}", token)
            or token == "0" * 32):
        raise RuntimeError("Invalid qualified AudioPD owner")

    group = root / GROUP
    invocation = token.encode("ascii")
    # Pin the task through both reads. A recycled PID, a replacement service
    # invocation or a zombie must not satisfy a stale qualification.
    fd = os.pidfd_open(int(pid))
    try:
        poll = select.poll()
        poll.register(fd, select.POLLIN)
        if (os.getxattr(group, "trusted.invocation_id") != invocation
                or (group / "cgroup.procs").read_text().splitlines() != [pid]
                or os.getxattr(group, "trusted.invocation_id") != invocation
                or poll.poll(0)):
            raise RuntimeError("Qualified AudioPD owner changed")
    finally:
        os.close(fd)
    return owner
