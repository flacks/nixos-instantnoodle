#!/usr/bin/env python3
"""Exercise the deployed online shell against a deterministic QMI boundary."""

import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ALLOCATION_ERROR = (
    "error: couldn't create client for the 'dms' service: "
    "QMI protocol error (3): 'Internal'"
)


class OnlineTest(unittest.TestCase):
    def run_script(self, replies, intents=(0,)):
        source = (Path(__file__).resolve().parents[1] / "sdx55-modem.nix").read_text()
        match = re.search(r"    script = ''\n(.*?)\n    '';", source, re.DOTALL)
        self.assertIsNotNone(match)
        script = match.group(1)
        with tempfile.TemporaryDirectory(
            prefix="oneplus8-online-", dir=os.environ.get("NIX_BUILD_TOP", "/dev/shm")
        ) as tmp:
            root = Path(tmp)
            (root / "fixture.json").write_text(
                json.dumps({"replies": replies, "intents": intents})
            )
            command = root / "command"
            command.write_text(
                f"#!{sys.executable}\n"
                "import json, os, pathlib, sys\n"
                "root = pathlib.Path(os.environ['ONLINE_TEST_ROOT'])\n"
                "fixture = json.loads((root / 'fixture.json').read_text())\n"
                "state_path = root / 'state.json'\n"
                "state = json.loads(state_path.read_text()) if state_path.exists() else "
                "{'qmi': [], 'intent': 0}\n"
                "name = pathlib.Path(sys.argv[0]).name\n"
                "if name == 'systemctl':\n"
                "    sys.exit(0)\n"
                "if name == 'intent':\n"
                "    i = state['intent']\n"
                "    state['intent'] += 1\n"
                "    state_path.write_text(json.dumps(state))\n"
                "    sys.exit(fixture['intents'][min(i, len(fixture['intents']) - 1)])\n"
                "i = len(state['qmi'])\n"
                "state['qmi'].append(sys.argv[1:])\n"
                "state_path.write_text(json.dumps(state))\n"
                "reply = fixture['replies'][min(i, len(fixture['replies']) - 1)]\n"
                "print(reply.get('stdout', ''), end='')\n"
                "print(reply.get('stderr', ''), end='', file=sys.stderr)\n"
                "sys.exit(reply.get('code', 0))\n"
            )
            command.chmod(0o755)
            for name in ("systemctl", "intent", "qmicli"):
                (root / name).symlink_to(command)
            script = script.replace(
                "${config.system.build.embeddedSdx55Boot}/bin/embedded-sdx55-boot",
                str(root / "intent"),
            )
            result = subprocess.run(
                ["bash", "-euo", "pipefail", "-c", script],
                env=os.environ
                | {
                    "PATH": str(root) + os.pathsep + os.environ["PATH"],
                    "ONLINE_TEST_ROOT": str(root),
                },
                capture_output=True,
                text=True,
                timeout=15,
                check=False,
            )
            state = json.loads((root / "state.json").read_text())
            return result, state

    def test_transient_dms_allocation_reaches_online_without_restarting_owner(self):
        result, state = self.run_script(
            [
                {"code": 1, "stderr": ALLOCATION_ERROR},
                {"stdout": "Mode: 'online'\n"},
            ]
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(state["qmi"]), 3)
        self.assertTrue(all("--dms-get-operating-mode" in q for q in state["qmi"]))

    def test_readiness_retry_does_not_repeat_online_write(self):
        result, state = self.run_script(
            [
                {"code": 1, "stderr": ALLOCATION_ERROR},
                {"stdout": "Mode: 'low-power'\n"},
                {"stdout": "Operating mode set successfully\n"},
                {"stdout": "Mode: 'online'\n"},
            ]
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        writes = [q for q in state["qmi"] if "--dms-set-operating-mode=online" in q]
        self.assertEqual(len(writes), 1)

    def test_persistent_allocation_failure_stops_after_three_reads(self):
        result, state = self.run_script([{"code": 1, "stderr": ALLOCATION_ERROR}])
        self.assertEqual(result.returncode, 1)
        self.assertEqual(len(state["qmi"]), 3)
        self.assertTrue(all("--dms-get-operating-mode" in q for q in state["qmi"]))

    def test_other_failures_are_not_retried(self):
        errors = [
            {
                "code": 1,
                "stderr": "error: couldn't get operating mode: QMI protocol error (3): 'Internal'",
            },
            {"code": 1, "stderr": ALLOCATION_ERROR.replace("(3)", "(52)")},
            {"code": 124, "stderr": ""},
        ]
        for error in errors:
            with self.subTest(error=error):
                result, state = self.run_script([error])
                self.assertEqual(result.returncode, error["code"])
                self.assertEqual(len(state["qmi"]), 1)

    def test_cellular_off_never_enables_radio_after_allocation_retry(self):
        result, state = self.run_script(
            [
                {"code": 1, "stderr": ALLOCATION_ERROR},
                {"stdout": "Mode: 'online'\n"},
                {"stdout": "Operating mode set successfully\n"},
                {"stdout": "Mode: 'low-power'\n"},
            ],
            intents=(3,),
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        writes = [q for q in state["qmi"] if any("--dms-set-" in arg for arg in q)]
        self.assertEqual(
            writes, [["-d", "qrtr://3", "--dms-set-operating-mode=low-power"]]
        )

    def test_cellular_off_during_wait_wins_before_online_write(self):
        result, state = self.run_script(
            [
                {"code": 1, "stderr": ALLOCATION_ERROR},
                {"stdout": "Mode: 'low-power'\n"},
                {"stdout": "Operating mode set successfully\n"},
                {"stdout": "Mode: 'low-power'\n"},
            ],
            intents=(0, 3),
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(
            any("--dms-set-operating-mode=online" in q for q in state["qmi"])
        )

    def test_unknown_radio_intent_is_rejected_before_qmi(self):
        result, state = self.run_script([], intents=(1,))
        self.assertEqual(result.returncode, 1)
        self.assertEqual(state["qmi"], [])

    def test_failed_mode_write_is_not_replayed(self):
        result, state = self.run_script(
            [
                {"stdout": "Mode: 'low-power'\n"},
                {"code": 1, "stderr": ALLOCATION_ERROR},
            ]
        )
        self.assertEqual(result.returncode, 1)
        self.assertEqual(len(state["qmi"]), 2)

    def test_failed_confirmation_never_replays_mode_write(self):
        result, state = self.run_script(
            [
                {"stdout": "Mode: 'low-power'\n"},
                {"stdout": "Operating mode set successfully\n"},
                {"code": 1, "stderr": ALLOCATION_ERROR},
            ]
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(len(state["qmi"]), 3)


if __name__ == "__main__":
    unittest.main()
