{ config, lib, pkgs, ... }:

let
  lpacQrtr = pkgs.lpac.overrideAttrs (old: {
    # Nixpkgs enables lpac's /dev/cdc-wdm QMI backend but leaves the separate
    # QMI-over-QRTR backend off. The embedded SDX55 exposes UIM over QRTR.
    cmakeFlags = old.cmakeFlags ++ [ (lib.cmakeBool "LPAC_WITH_APDU_QMI_QRTR" true) ];
    buildInputs = old.buildInputs ++ [ pkgs.libqrtr-glib ];
  });
in
{
  options.mobile.oneplus8.euicc.enable = lib.mkEnableOption "eUICC provisioning tools for OnePlus 8";

  # No service or automatic profile operations: the LPA is invoked only for
  # explicit diagnostics after a removable eUICC is fitted in the SIM slot.
  config = lib.mkIf config.mobile.oneplus8.euicc.enable {
    environment.systemPackages = [ lpacQrtr ];
  };
}
