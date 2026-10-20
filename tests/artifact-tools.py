"""Check file pinning/freezing with disposable regular-file fixtures."""
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOOLS = Path(os.environ["ONEPLUS8_ARTIFACT_TOOLS"]) / "bin"


class ArtifactToolsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.source = self.root / "source"
        self.source.mkdir()
        (self.source / "payload").write_bytes(b"synthetic payload")
        (self.source / "private-adjacent").write_bytes(b"must not be copied")
        self.digest = hashlib.sha256(b"synthetic payload").hexdigest()
        self.manifest = f"{self.digest}  payload\n".encode()
        (self.source / "SHA256SUMS").write_bytes(self.manifest)

    def run_tool(self, tool, *args):
        return subprocess.run([str(TOOLS / tool), *map(str, args)],
                              text=True, capture_output=True, timeout=10)

    def freeze(self, sha=None, output=None):
        return self.run_tool("instantnoodle-freeze-file", "--source", self.source / "payload",
                             "--sha256", sha or self.digest, "--output", output or self.root / "frozen")

    def verify(self, *names):
        return self.run_tool("instantnoodle-verify-manifest", "--directory", self.source,
                             "--manifest-sha256", hashlib.sha256(self.manifest).hexdigest(),
                             "--freeze-directory", self.root / "frozen", *(names or ["payload"]))

    def test_freeze_matches_pin_and_never_overwrites(self):
        self.assertEqual(self.freeze().returncode, 0)
        dest = self.root / "frozen"
        self.assertEqual(dest.read_bytes(), b"synthetic payload")
        self.assertEqual(dest.stat().st_mode & 0o777, 0o400)
        self.assertNotEqual(self.freeze().returncode, 0)
        self.assertEqual(dest.read_bytes(), b"synthetic payload")

    def test_bad_file_digest_is_not_published(self):
        self.assertNotEqual(self.freeze(sha="0"*64).returncode, 0)
        self.assertFalse((self.root / "frozen").exists())

    def test_symlink_and_fifo_sources_are_rejected(self):
        payload = self.source / "payload"
        payload.unlink()
        payload.symlink_to(self.source / "private-adjacent")
        self.assertNotEqual(self.freeze().returncode, 0)
        payload.unlink()
        os.mkfifo(payload)
        self.assertNotEqual(self.freeze().returncode, 0)

    def test_manifest_copies_only_exact_ordered_allowlist(self):
        self.assertEqual(self.verify().returncode, 0)
        dest = self.root / "frozen"
        self.assertEqual({p.name for p in dest.iterdir()}, {"SHA256SUMS", "payload"})
        self.assertEqual(dest.stat().st_mode & 0o777, 0o700)
        self.assertEqual((dest / "SHA256SUMS").read_bytes(), self.manifest)
        self.assertEqual((dest / "payload").read_bytes(), b"synthetic payload")
        self.assertNotEqual(self.verify().returncode, 0)

    def test_unallowlisted_hidden_manifest_entry_is_rejected(self):
        self.manifest += f"{self.digest}  .hidden\n".encode()
        (self.source / "SHA256SUMS").write_bytes(self.manifest)
        self.assertNotEqual(self.verify().returncode, 0)
        self.assertFalse((self.root / "frozen").exists())

    def test_duplicate_allowlist_and_manifest_symlink_are_rejected(self):
        self.assertNotEqual(self.verify("payload", "payload").returncode, 0)
        manifest = self.source / "SHA256SUMS"
        manifest.rename(self.source / "real-manifest")
        manifest.symlink_to(self.source / "real-manifest")
        self.assertNotEqual(self.verify().returncode, 0)
        self.assertFalse((self.root / "frozen").exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
