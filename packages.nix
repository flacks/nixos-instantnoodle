{ inputs, system }:
let
  pkgs = import inputs.nixpkgs { inherit system; };
in
{
  oneplus8-artifact-tools = import ./pkgs/oneplus8-artifact-tools { inherit pkgs; };
  oneplus8-owner-tools =
    pkgs.callPackage "${inputs.mobile-nixos-oneplus8}/support/oneplus-instantnoodle"
      { };
  oneplus8-recovery-passphrase =
    pkgs.callPackage ./pkgs/oneplus8-root-migration/recovery-passphrase.nix
      { };
  oneplus8-root-migration-tools = import ./pkgs/oneplus8-root-migration/tools.nix { inherit pkgs; };
  instantnoodle-firmware = pkgs.writeShellScriptBin "instantnoodle-firmware" ''
    export PATH=${pkgs.lib.makeBinPath [ pkgs.mtools ]}:"$PATH"
    exec ${pkgs.python3}/bin/python3 ${./firmware}/bundle.py "$@"
  '';
  oneplus8-fingerprint-client = pkgs.callPackage ./pkgs/oneplus8-fingerprint-client { };
  qsee-supplicant = pkgs.callPackage ./pkgs/qsee-supplicant { };
  qseecom-firmware-inspect = pkgs.callPackage ./pkgs/qseecom-firmware-inspect { };
  quic-teec = pkgs.callPackage ./pkgs/quic-teec { };
  lpac-private-input = pkgs.callPackage ./pkgs/lpac-private-input { };
  lpac-private-input-qrtr = pkgs.callPackage ./pkgs/lpac-private-input { enableQrtr = true; };
  waydroid-call-route = pkgs.callPackage ./pkgs/waydroid-call-route { };
  mobile-nixos-rebuild = pkgs.callPackage ./pkgs/mobile-nixos-rebuild { };
}
