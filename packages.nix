{ inputs, system }:
let
  pkgs = import inputs.nixpkgs { inherit system; };
in
{
  instantnoodle-firmware = pkgs.writeShellScriptBin "instantnoodle-firmware" ''
    export PATH=${pkgs.lib.makeBinPath [ pkgs.mtools ]}:"$PATH"
    exec ${pkgs.python3}/bin/python3 ${./firmware}/bundle.py "$@"
  '';
  oneplus8-fingerprint-client = pkgs.callPackage ./pkgs/oneplus8-fingerprint-client { };
  qsee-supplicant = pkgs.callPackage ./pkgs/qsee-supplicant { };
}
