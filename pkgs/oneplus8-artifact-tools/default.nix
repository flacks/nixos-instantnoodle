{ pkgs }:
let
  command =
    name: source:
    pkgs.writeShellApplication {
      inherit name;
      text = ''
        exec ${pkgs.python3}/bin/python3 -I ${source} "$@"
      '';
    };
in
pkgs.symlinkJoin {
  name = "oneplus8-artifact-tools";
  paths = [
    (command "instantnoodle-freeze-file" ./freeze-file.py)
    (command "instantnoodle-verify-manifest" ./verify-manifest.py)
  ];
}
