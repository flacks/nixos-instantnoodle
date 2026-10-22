"""Replay firmware clock replies through the actual Q6AFE transaction code."""

import os
from pathlib import Path
import re
import resource
import subprocess
import sys
import tempfile


def function(source, name):
    match = re.search(r"^(?:static )?(?:int|void) " + name + r"\(", source, re.M)
    return "" if match is None else source[match.start():source.index("\n}", match.end()) + 2]


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    source = (Path(sys.argv[1]) / "sound/soc/qcom/qdsp6/q6afe.c").read_text()
    declarations = []
    for name in ("q6afe", "afe_cmd_remote_lpass_core_hw_vote_request",
                 "afe_cmd_remote_lpass_core_hw_devote_request"):
        declarations.append(re.search(r"struct " + name + r" \{.*?\n}[^;]*;", source, re.S)[0])
    declarations += re.findall(r"^#define (?:AFE_(?:PORT_CMD_\w+|SVC_CMD_\w+|CMD_\w+|CLK_TOKEN)|TIMEOUT_MS)\s+.*$", source, re.M)
    callbacks = "\n".join(function(source, n) for n in (
        "q6afe_lpass_vote_complete", "q6afe_callback", "afe_apr_send_pkt",
        "q6afe_lpass_vote_send", "q6afe_unvote_lpass_core_hw", "q6afe_vote_lpass_core_hw",
    ))
    harness = Path(__file__).with_suffix(".c").read_text()
    with tempfile.TemporaryDirectory(prefix="q6afe-clock-votes-") as tmp:
        c, exe = Path(tmp) / "test.c", Path(tmp) / "test"
        c.write_text(harness.replace("/* DRIVER DECLARATIONS */", "\n".join(declarations))
                     .replace("/* DRIVER FUNCTIONS */", callbacks))
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-function", "-Wno-unused-parameter", str(c), "-o", str(exe)], check=True)
        cases = sys.argv[2:] or ["handle", "reject", "release", "release-error", "timeout",
                               "send-error", "wrong-token", "wrong-opcode", "stale", "duplicate",
                               "basic-ack", "short-vote", "empty-vote", "short-basic", "port-reply",
                               "zero-handle", "release-timeout", "handoff", "cycles"]
        failed = []
        for case in cases:
            result = subprocess.run([str(exe), case], timeout=5)
            if result.returncode:
                failed.append(case)
        if failed:
            raise SystemExit("FAIL: " + ", ".join(failed))
        print(f"PASS: {len(cases)} Q6AFE firmware reply and vote ownership cases")


if __name__ == "__main__":
    main()
