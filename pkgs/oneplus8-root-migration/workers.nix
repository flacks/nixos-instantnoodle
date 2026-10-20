# Compile an explicit operator allowlist into the existing guarded workers.
# Building this package only substitutes source and checks Python syntax.
{ pkgs, allowedHosts }:
let
  inherit (pkgs) lib;
  valid =
    builtins.isList allowedHosts
    && allowedHosts != [ ]
    && lib.all (
      host:
      builtins.isString host && builtins.match "[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?" host != null
    ) allowedHosts
    && builtins.length (lib.unique allowedHosts) == builtins.length allowedHosts;
  # Restricted hostname characters need no Python escaping. A one-item tuple
  # still requires its comma: a string would permit substring membership.
  allowedHostsTuple =
    "("
    + lib.concatMapStringsSep ", " (host: "'${host}'") allowedHosts
    + lib.optionalString (builtins.length allowedHosts == 1) ","
    + ")";
  allowedHostsSet = "{" + lib.concatMapStringsSep ", " builtins.toJSON allowedHosts + "}";
  rendered = lib.genAttrs [ "copy" "enroll" "provision" ] (
    name: pkgs.replaceVars (./. + "/${name}.py.in") { inherit allowedHostsTuple; }
  );
  current = pkgs.replaceVars ./current-password.py.in { inherit allowedHostsSet; };
in
assert lib.assertMsg valid
  "mkRootMigrationWorkers requires a nonempty, unique list of literal DNS hostnames";
pkgs.runCommand "oneplus8-root-migration-workers"
  {
    nativeBuildInputs = [ pkgs.python3 ];
    meta.description = "Operator-bound historical OnePlus 8 encrypted-root migration workers";
  }
  ''
    mkdir -p "$out"
    cp ${rendered.copy} "$out/copy.py"
    cp ${rendered.enroll} "$out/enroll.py"
    cp ${rendered.provision} "$out/provision.py"
    cp ${current} "$out/current-password.py"
    cp ${./recovery-passphrase.py} "$out/recovery-passphrase.py"
    python3 - "$out" <<'PY'
    import ast, sys
    from pathlib import Path
    for source in Path(sys.argv[1]).glob("*.py"):
        ast.parse(source.read_text(), filename=source.name)
    PY
  ''
