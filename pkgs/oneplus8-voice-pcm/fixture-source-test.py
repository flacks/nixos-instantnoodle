"""Unrelated upstream files must not invalidate the voice module build."""

import json
from pathlib import Path
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix="oneplus8-owner-fixture-") as temporary:
    root = Path(temporary)
    for name, fixture, adjacent in (
        ("a", "accepted fixture", "old tools"),
        ("b", "accepted fixture", "new tools"),
        ("c", "changed fixture", "new tools"),
    ):
        directory = root / name
        directory.mkdir()
        (directory / "fixture.py").write_text(fixture)
        (directory / "unrelated-tool.py").write_text(adjacent)
    expression = r"""
let
  f = builtins.getFlake REPO;
  pkgs = import f.inputs.nixpkgs { system = "aarch64-linux"; };
  kernel = pkgs.runCommand "fixture-kernel" {
    makeFlags = [ "CC=/fixture/ccache-links-wrapper/bin/cc" ];
    modDirVersion = "fixture-release";
  } "touch $out";
  make = directory: let
    source = builtins.path { path = directory; name = "upstream-source"; };
    module = pkgs.callPackage (REPO + "/pkgs/oneplus8-voice-pcm") {
      inherit kernel;
      ownerFixture = "${source}/fixture.py";
    };
  in { drv = module.drvPath; postBuild = module.postBuild; system = module.system; };
in { a = make ROOT_A; b = make ROOT_B; c = make ROOT_C; }
"""
    for token, value in (
        ("REPO", str(repo)),
        ("ROOT_A", str(root / "a")),
        ("ROOT_B", str(root / "b")),
        ("ROOT_C", str(root / "c")),
    ):
        expression = expression.replace(token, json.dumps(value))
    output = subprocess.check_output(
        ["nix", "eval", "--impure", "--json", "--expr", expression], text=True
    )
    result = json.loads(output)
    assert (
        result["a"]["drv"] == result["b"]["drv"]
    ), "unrelated upstream bytes invalidate the voice module"
    assert (
        result["a"]["drv"] != result["c"]["drv"]
    ), "a changed owner fixture must invalidate the voice module"
    for value in result.values():
        assert value["system"] == "aarch64-linux"
    print(
        "PASS: fixture content alone controls the voice-module build input; no derivations realized"
    )
