"""Check the public source boundary without accessing any operator state."""
import json
import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
errors = []
for path in root.rglob("*"):
    if not path.is_file() or ".git" in path.parts:
        continue
    relative = path.relative_to(root)
    if path.suffix in {".img", ".mbn", ".mdt", ".apk", ".pem", ".key"}:
        errors.append(f"unexpected binary/credential artifact: {relative}")
    text = path.read_text()
    # Patch attribution is public; operator identities and local paths are not.
    for marker in ["/home/" + "jean", "/mnt/" + "reptile", "racecar." + "tailnet", "BEGIN RSA " + "PRIVATE KEY", "BEGIN OPENSSH " + "PRIVATE KEY"]:
        if marker in text:
            errors.append(f"private workspace dependency: {relative}")
    if "ssh-ed25519 " + "AAAA" in text:
        errors.append(f"embedded SSH identity: {relative}")
lock = json.loads((root / "flake.lock").read_text())
for name, node in lock["nodes"].items():
    for field in ["original", "locked"]:
        url = node.get(field, {}).get("url", "")
        if url.startswith(("ssh:", "file:", "path:")):
            errors.append(f"non-public input: {name}")
if errors:
    raise SystemExit("\n".join(errors))
print("Public input, artifact and workspace boundaries pass")
