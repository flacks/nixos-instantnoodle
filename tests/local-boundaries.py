"""Local Nix import boundaries; run outside a build sandbox with a working Nix store."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--nixpkgs", type=Path, required=True)
args = parser.parse_args()
root = Path(__file__).resolve().parent.parent


def evaluate(bundle):
    expression = f"""
      let
        pkgs = import {json.dumps(str(args.nixpkgs))} {{ system = "x86_64-linux"; }};
        packages = import {json.dumps(str(root / 'firmware/packages.nix'))} {{
          inherit pkgs; bundle = {bundle};
        }};
      in packages.modem.firmwareSource
    """
    return subprocess.run(["nix", "eval", "--impure", "--raw", "--expr", expression],
                          capture_output=True, text=True)


with tempfile.TemporaryDirectory(prefix="instantnoodle-boundary-") as temporary:
    local = Path(temporary)
    public = local / ".worktrees/fixture"
    public.mkdir(parents=True)
    (public / "flake.lock").write_text('{"nodes": {}}')
    (public / "bad.txt").write_text(".".join(["phone", "tailnet", "invalid"]))
    command = ["python3", str(root / "tests/source-boundaries.py"), str(public)]
    result = subprocess.run(command, capture_output=True, text=True)
    assert result.returncode != 0 and "bad.txt" in result.stderr, result
    (public / "bad.txt").unlink()
    (public / "__pycache__").mkdir()
    (public / "__pycache__/ignored.pyc").write_bytes(b"\xff")
    result = subprocess.run(command, capture_output=True, text=True)
    assert result.returncode == 0, result

    # Operators supply their own denylist; check paths and text independently.
    private_scan = command + ["--forbid-name", "internal-test-name"]
    directory = public / "Internal-TEST-Name"
    directory.mkdir()
    (public / "example.txt").write_text("internal-TEST-NAME profile")
    result = subprocess.run(private_scan, capture_output=True, text=True)
    assert result.returncode != 0 and "source path" in result.stderr and "source text" in result.stderr, result
    directory.rmdir()
    (public / "example.txt").unlink()
    result = subprocess.run(private_scan, capture_output=True, text=True)
    assert result.returncode == 0, result

    bundle = local / "owner-bundle"
    bundle.mkdir()
    catalogue = json.loads((root / "firmware/catalogue.json").read_text())
    (bundle / "manifest.json").write_text(json.dumps(catalogue))
    expected = {"manifest.json", *catalogue["groups"]}
    for group, metadata in catalogue["groups"].items():
        (bundle / group).mkdir()
        for name in metadata["files"]:
            # Non-firmware fixture bytes: only source selection is evaluated.
            (bundle / group / name).write_text("allowed fixture")
            expected.add(group + "/" + name)
    for parent in [bundle, bundle / "modem"]:
        (parent / "private-state-sentinel.txt").write_text("must never enter the selected Nix source")
    result = evaluate(json.dumps(str(bundle)))
    assert result.returncode == 0, result.stderr
    selected = Path(result.stdout)
    assert selected.is_relative_to("/nix/store"), selected
    actual = {str(path.relative_to(selected)) for path in selected.rglob("*")}
    assert actual == expected, actual ^ expected
    # Input attrsets and interpolated store inputs must fail before selection.
    for value in [f"{{ outPath = {json.dumps(str(bundle))}; }}",
                  f"builtins.storePath {json.dumps(str(selected))}",
                  '"relative/bundle"']:
        result = evaluate(value)
        assert result.returncode != 0 and "direct absolute directory" in result.stderr, result

print("Worktree source scan and pre-store firmware allowlist boundaries pass")
