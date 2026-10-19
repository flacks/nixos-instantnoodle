{ inputs, system }:
let
  pkgs = import inputs.nixpkgs { inherit system; };
in
{
  oneplus8-fingerprint-client = pkgs.callPackage ./pkgs/oneplus8-fingerprint-client { };
  qsee-supplicant = pkgs.callPackage ./pkgs/qsee-supplicant { };
}
