{ pkgs, self }:
let
  mk = allowedHosts: self.lib.mkRootMigrationWorkers { inherit pkgs allowedHosts; };
  multiple = mk [
    "phone-one"
    "phone-two"
  ];
  single = mk [ "phone-one" ];
  invalid = [
    [ ]
    [ "" ]
    [
      "phone-one"
      "phone-one"
    ]
    [ "a.b" ]
    [ "a'b" ]
    [ "-phone" ]
    [ 7 ]
    null
  ];
in
{
  root-migration-workers =
    assert pkgs.lib.all (hosts: !(builtins.tryEval (mk hosts).drvPath).success) invalid;
    pkgs.runCommand "instantnoodle-root-worker-tests" { nativeBuildInputs = [ pkgs.python3 ]; } ''
      export ONEPLUS8_MIGRATION_WORKERS=${multiple}
      python3 -B ${./root-migration-workers.py} ${multiple} ${single}
      python3 -B ${./oneplus8-current-password.py}
      touch "$out"
    '';
}
