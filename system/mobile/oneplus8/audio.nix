{
  config,
  lib,
  pkgs,
  ...
}:

let
  voiceCall = config.mobile.development.voiceAudio;
  ucm = pkgs.callPackage ./audio/ucm.nix {
    inherit voiceCall;
  };
in
{
  services.pipewire.package = pkgs.callPackage ../../../pkgs/pipewire-patches/ucm-volume-limit.nix {
    pipewire = pkgs.pipewire;
  };

  environment.variables.ALSA_CONFIG_UCM2 = "${ucm}/share/alsa/ucm2";
  environment.systemPackages = [ pkgs.alsa-utils ];
  systemd.user.services.wireplumber.environment.ALSA_CONFIG_UCM2 = "${ucm}/share/alsa/ucm2";
  systemd.user.services.pipewire.environment.ALSA_CONFIG_UCM2 = "${ucm}/share/alsa/ucm2";
  systemd.user.services.pipewire-pulse.environment.ALSA_CONFIG_UCM2 = "${ucm}/share/alsa/ucm2";

  services.pipewire.wireplumber.extraConfig."51-oneplus8-capture" = {
    "monitor.alsa.rules" = [
      {
        matches = [ { "device.name" = "alsa_card.platform-sound"; } ];
        actions.update-props = {
          # WirePlumber stores linear volume; GNOME displays its cube root.
          # Start the internal microphone at 75%, preserving saved preferences
          # and leaving the existing 100% level available as headroom.
          "device.routes.default-source-volume" = 0.421875;
        };
      }
      {
        matches = [ { "node.name" = "~^alsa_input[.]platform-sound[.].*__Mic[0-9]+__source$"; } ];
        actions.update-props = {
          "audio.format" = "S16LE";
          "audio.channels" = 1;
          "audio.position" = [ "MONO" ];
        };
      }
      {
        matches = [
          { "node.name" = "~^alsa_output[.]platform-sound[.].*__(Speaker[0-9]*|Earpiece)__sink$"; }
        ];
        actions.update-props = {
          "audio.format" = "S16LE";
          "audio.channels" = 2;
          "audio.position" = [
            "FL"
            "FR"
          ];
        };
      }
      {
        # Keep one extra 10 ms hardware period queued when a 256-frame
        # client starts the idle speaker. Leave other routes at their defaults.
        matches = [ { "node.name" = "alsa_output.platform-sound.HiFi__Speaker__sink"; } ];
        actions.update-props."api.alsa.headroom" = 480;
      }
    ];
  };

  # Temporary bring-up workaround: early AFE clock-vote failures can leave
  # either va_macro or LPASS pinctrl unbound without a scheduled reprobe.
  # The VA codec alone can bind while pinctrl still blocks the sound card.
  # Never unbind a working device or restart ADSP, which also serves the modem.
  systemd.services.oneplus8-audio-probe = {
    description = "Retry the OnePlus 8 audio codec startup probe";
    wantedBy = [ "multi-user.target" ];
    after = [ "systemd-udev-trigger.service" ];
    path = [
      pkgs.coreutils
      pkgs.gnugrep
    ];
    serviceConfig = {
      Type = "oneshot";
      RemainAfterExit = true;
      TimeoutStartSec = 50;
    };
    script = ''
      tr '\0' '\n' < /sys/firmware/devicetree/base/compatible | grep -qxE 'oneplus,instantnoodlet?'
      tr '\0' '\n' < /sys/firmware/devicetree/base/compatible | grep -qx 'qcom,sm8250'
      for attempt in $(seq 1 10); do
        if grep -q 'OnePlus8' /proc/asound/cards; then
          echo "OnePlus 8 sound card ready"
          exit 0
        fi
        for device in 3370000.codec 33c0000.pinctrl; do
          node=/sys/bus/platform/devices/$device
          if test -d "$node" && ! test -L "$node/driver"; then
            echo "Retrying OnePlus 8 $device probe ($attempt/10)"
            echo "$device" > /sys/bus/platform/drivers_probe || true
          fi
        done
        sleep 1
      done
      if ! grep -q 'OnePlus8' /proc/asound/cards; then
        echo "OnePlus 8 sound card unavailable after bounded audio reprobes" >&2
        exit 1
      fi
    '';
  };
}
