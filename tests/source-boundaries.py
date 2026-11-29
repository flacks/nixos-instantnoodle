"""Check the public source boundary without accessing any operator state."""
import argparse
import json
import re
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("root", type=Path)
parser.add_argument("--forbid-name", action="append", default=[], metavar="NAME",
                    help="Reject this private name in paths or contents, ignoring case (repeatable)")
args = parser.parse_args()
if "" in args.forbid_name:
    parser.error("--forbid-name requires a nonempty name")
forbidden = [name.casefold() for name in args.forbid_name]
root = args.root
errors = []
for path in root.rglob("*"):
    relative = path.relative_to(root)
    if any(part in {".git", ".worktrees", "__pycache__"} for part in relative.parts):
        continue
    if any(name in path.name.casefold() for name in forbidden):
        errors.append(f"private name in source path: {relative}")
    if path.is_symlink() and any(name in str(path.readlink()).casefold() for name in forbidden):
        errors.append(f"private name in symlink target: {relative}")
    if not path.is_file():
        continue
    if path.suffix in {".img", ".mbn", ".mdt", ".apk", ".pem", ".key"}:
        errors.append(f"unexpected binary/credential artifact: {relative}")
    try:
        text = path.read_text()
    except UnicodeDecodeError:
        errors.append(f"unexpected binary artifact: {relative}")
        continue
    if forbidden:
        folded = text.casefold()
        if any(name in folded for name in forbidden):
            errors.append(f"private name in source text: {relative}")
    if re.search(r"\b[a-z0-9-]+\.tailnet\b", text, re.IGNORECASE):
        errors.append(f"private DNS dependency: {relative}")
    if re.search(r"-----BEGIN (?:[A-Z0-9]+ )?PRIVATE KEY-----", text):
        errors.append(f"embedded private key: {relative}")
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
