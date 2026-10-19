{
  config,
  lib,
  pkgs,
  ...
}:

let
  off = pkgs.writeShellScript "oneplus8-flash-off" ''
    for led in /sys/class/leds/*:flash; do
      [ -d "$led" ] || continue
      if [ -w "$led/flash_strobe" ]; then
        printf '0\n' > "$led/flash_strobe"
      fi
      printf '0\n' > "$led/brightness"
    done
  '';
in

{
  options.mobile.oneplus8.flash.enable = lib.mkEnableOption "OnePlus 8 rear torch and flash LED" // {
    default = true;
  };

  config = lib.mkIf config.mobile.oneplus8.flash.enable {
    # The upstream instantnoodle DTS already describes PM8150L channel 1 and
    # its 300 mA torch / 1 A flash limits. Phosh discovers the LED class device
    # and controls torch brightness through the active logind session.
    mobile.kernel.structuredConfig = [
      (
        helpers: with helpers; {
          LEDS_CLASS_FLASH = module;
          LEDS_QCOM_FLASH = module;
          V4L2_FLASH_LED_CLASS = module;
        }
      )
    ];
    mobile.boot.stage-1.kernel.modules = [ "leds-qcom-flash" ];
    mobile.boot.stage-1.kernel.useStrictKernelConfig = false;

    # Do not retain a lit torch across a desktop restart or shutdown.
    systemd.services.oneplus8-flash-reset = {
      description = "Reset OnePlus 8 rear torch and flash";
      wantedBy = [ "multi-user.target" ];
      before = [ "phosh.service" ];
      serviceConfig = {
        Type = "oneshot";
        RemainAfterExit = true;
        ExecStart = off;
        ExecStop = off;
      };
    };
    systemd.services.phosh.postStop = lib.mkIf config.services.xserver.desktopManager.phosh.enable ''
      ${off}
    '';
  };
}
