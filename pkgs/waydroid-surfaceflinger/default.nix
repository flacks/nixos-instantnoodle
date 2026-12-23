# The assembler and replay checks run on the build host. Only the verified
# Android files and the native ARM launcher enter the phone closure.
{ pkgs }:
let
  hostPkgs = import pkgs.path { system = "x86_64-linux"; };
  compositor = "${import ./guarded.nix { pkgs = hostPkgs; }}/bin/surfaceflinger";
  framework = "${import ./display-modes/guarded.nix { pkgs = hostPkgs; }}/framework/services.jar";
in
''
  patch --fuzz=0 -p1 < ${./display.patch}
  substituteInPlace tools/helpers/lxc.py \
    --replace-fail '@compositor@' '${compositor}' \
    --replace-fail '@framework@' '${framework}'
  ${pkgs.python3}/bin/python3 ${./test-mounts.py} tools/helpers/lxc.py '${compositor}' '${framework}'
''
