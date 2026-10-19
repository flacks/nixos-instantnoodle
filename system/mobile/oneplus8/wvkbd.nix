{
  inputs,
  ...
}:

{
  lib,
  pkgs,
  ...
}:

let
  wvkbdAdapter = pkgs.callPackage ../../../pkgs/phosh-wvkbd-adapter { };
  wvkbdPackage =
    inputs.wvkbd.packages.${pkgs.stdenv.hostPlatform.system}.default.overrideAttrs
      (old: {
        postPatch = (old.postPatch or "") + ''
          substituteInPlace main.c \
            --replace-fail \
              'static const char *namespace = "wvkbd";' \
              'static const char *namespace = "osk";' \
            --replace-fail \
              'static uint32_t layer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY;' \
              'static uint32_t layer = ZWLR_LAYER_SHELL_V1_LAYER_TOP;'
        '';
        nativeInstallCheckInputs = (old.nativeInstallCheckInputs or [ ]) ++ [
          pkgs.binutils
          pkgs.gnugrep
        ];
        doInstallCheck = true;
        installCheckPhase = (old.installCheckPhase or "") + ''
          ${pkgs.bash}/bin/bash \
            ${../../../pkgs/phosh-wvkbd-adapter/tests/test_wvkbd_osk_namespace.sh} \
            "$out/bin/.wvkbd-mobintl-wrapped" \
            "${pkgs.binutils}/bin/strings"
        '';
      });
in
{
  nixpkgs.overlays = [
    (_final: previous: {
      phosh-mobile-settings = previous.phosh-mobile-settings.overrideAttrs (old: {
        patches = (old.patches or [ ]) ++ [
          ../../../pkgs/phosh-wvkbd-adapter/mobile-settings.patch
        ];
        preFixup = (old.preFixup or "") + ''
          gappsWrapperArgs+=(--prefix XDG_DATA_DIRS : ${wvkbdPackage}/share/gsettings-schemas/${wvkbdPackage.name})
        '';
      });
    })
  ];

  system.build.oneplus8Keyboard = wvkbdPackage;

  environment.systemPackages = [
    wvkbdAdapter
    wvkbdPackage
  ];

  programs.dconf.profiles.user.databases = lib.mkAfter [
    {
      settings."mobi/phosh/osk".ignore-hw-keyboards = true;
      locks = [ "/mobi/phosh/osk/ignore-hw-keyboards" ];
    }
  ];

  # Use Phosh's manual/pill contract and Wayland text-input activation together.
  # phosh-resume.nix also fixes GTK3 input-context switching on the lockscreen.
  # The osk namespace lets Phoc raise wvkbd above focused shell prompts.
  systemd.user.units."mobi.phosh.OSK.service" = {
    overrideStrategy = "asDropin";
    text = ''
      [Unit]
      Description=wvkbd on-screen keyboard for Phosh
      # Keep retrying after a crash burst or a temporarily unavailable compositor.
      StartLimitIntervalSec=0

      [Service]
      # The keyboard is essential session input, including after a clean exit.
      # An explicit service stop still suppresses automatic restarting.
      Restart=always
      RestartSec=1s
      ExecStart=
      ExecStart=${lib.getExe wvkbdAdapter} \
        --keyboard ${lib.getExe wvkbdPackage} \
        --input-method-monitor ${wvkbdAdapter}/libexec/phosh-wvkbd-input-method-monitor \
        -- -H 320 -L 180
    '';
  };
}
