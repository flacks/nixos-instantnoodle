{
  config,
  lib,
  pkgs,
  ...
}:

{
  config = lib.mkIf config.hardware.bluetooth.enable {
    # The SM8250 base configuration omits RFCOMM, BNEP and LE. Headset
    # microphones need RFCOMM for HFP signalling; PAN needs BNEP. LE support
    # exposes the controller's capabilities without assuming LE Audio support.
    mobile.kernel.structuredConfig = [
      (
        helpers: with helpers; {
          BT_RFCOMM = module;
          BT_BNEP = module;
          BT_LE = yes;
        }
      )
    ];
    # Stage 2 has no module tree, so protocol autoloading cannot work there.
    mobile.boot.stage-1.kernel.modules = [
      "rfcomm"
      "bnep"
    ];
    # Apply the structured requirements to the pinned base config. The builder
    # still validates every requirement after Kconfig resolves dependencies.
    mobile.boot.stage-1.kernel.useStrictKernelConfig = false;

    # QCA6390 firmware contains a placeholder address. Supply an address from
    # this phone's persistent machine ID only while the controller lacks one.
    # No address or Android state is shared through the Nix store.
    systemd.services.oneplus8-bluetooth-address = {
      description = "Configure a missing OnePlus 8 Bluetooth address";
      before = [ "bluetooth.service" ];
      after = [ "systemd-machine-id-commit.service" ];
      serviceConfig = {
        Type = "oneshot";
        ExecStart = "${pkgs.python3}/bin/python3 ${./bluetooth-address.py}";
        TimeoutStartSec = 35;
        RemainAfterExit = true;
      };
    };
    systemd.services.bluetooth = {
      requires = [ "oneplus8-bluetooth-address.service" ];
      after = [ "oneplus8-bluetooth-address.service" ];
    };
  };
}
