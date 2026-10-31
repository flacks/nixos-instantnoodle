"""Load the real paired runtime from a fresh route-executor interpreter."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROUTE = Path(__file__).resolve().parent
RUNTIME = Path(
    os.environ.get("ONEPLUS8_TEST_RUNTIME", ROUTE.parent / "oneplus8-voice-runtime")
)
LOAD = """
from pathlib import Path
import runpy
import subprocess
import sys

route, runtime, other = map(Path, sys.argv[1:])
sys.path[:0] = [str(route), str(other)]
def forbidden(*args, **kwargs):
    raise AssertionError("Import must not start a hardware helper")
subprocess.run = subprocess.Popen = forbidden
entry = runpy.run_path(str(route / "main.py"))
value = entry["module"]("runtime", str(runtime / "runtime.py"))
assert Path(value.__file__).resolve() == (runtime / "runtime.py").resolve()
assert Path(value.generation.__file__).resolve() == (runtime / "generation.py").resolve()
assert not value.generation.enabled({})
assert value.generation.enabled({"operational_modem": True})
print("PASS: paired runtime and generation imported without hardware effects")
"""


class ImportTests(unittest.TestCase):
    def load(self, other):
        result = subprocess.run(
            [sys.executable, "-I", "-B", "-c", LOAD, str(ROUTE), str(RUNTIME), str(other)],
            cwd=other,
            capture_output=True,
            text=True,
            timeout=10,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("PASS: paired runtime and generation", result.stdout)

    def test_runtime_siblings_are_importable_outside_the_runtime_directory(self):
        # Removing the route loader's dependency directory reproduces the phone's
        # ModuleNotFoundError even though the runtime's own entry point works.
        with tempfile.TemporaryDirectory() as directory:
            self.load(Path(directory))

    def test_paired_generation_precedes_unrelated_search_path_entries(self):
        # Appending rather than prepending the paired directory must not load a
        # different package's same-named generation module.
        with tempfile.TemporaryDirectory() as directory:
            other = Path(directory)
            (other / "generation.py").write_text(
                'raise RuntimeError("Unrelated generation module was imported")\n'
            )
            self.load(other)


if __name__ == "__main__":
    unittest.main()
