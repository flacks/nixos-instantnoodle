{
  config,
  lib,
  pkgs,
  ...
}:

let
  wakeScreen = config.mobile.phosh.wakeScreenOnResume;
  resumeTimeout = config.mobile.phosh.backgroundResumeIdleTimeout;
  fingerprint = config.mobile.phosh.fingerprint.enable;
  sharedAndroid = (config.mobile.androidApps.enable or false) && config.mobile.androidApps.fullUi;
  playbackTests = ../../pkgs/phosh-playback-suspend;
  resumePhosh = config.mobile.phosh.basePackage.overrideAttrs (old: {
    nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ pkgs.dbus ];
    patches =
      (old.patches or [ ])
      ++ [
        ./patches/phosh-resume-wake-key.patch
        ./patches/phosh-osk-entry-focus.patch
        ./patches/phosh-proximity-async-state.patch
        ./patches/phosh-proximity-audio-route.patch
      ]
      ++ lib.optional sharedAndroid ./patches/phosh-waydroid-notification.patch
      ++ lib.optional (!wakeScreen) ./patches/phosh-explicit-power-wake.patch
      ++ [ ./patches/phosh-lockscreen-idle.patch ]
      ++ lib.optional (!wakeScreen) ./patches/phosh-suspend-delay.patch;
    # The base package replaces bundled GVC and applies its reconnect fix in
    # postPatch. Apply the playback changes to that final source, not the bundle.
    postPatch = (old.postPatch or "") + ''
      patch --fuzz=0 -p1 < ${playbackTests}/gvc.patch
      patch --fuzz=0 -p1 < ${playbackTests}/session.patch
      patch --fuzz=0 -p1 < ${playbackTests}/suspend.patch
      patch --fuzz=0 -p1 < ${playbackTests}/capture.patch
    '';
    # Run the focused callback checks even when upstream's suite is disabled.
    postBuild =
      (old.postBuild or "")
      + ''
        ${pkgs.python3}/bin/python3 ${./tests/phosh-proximity-test.py} \
          --source ../src/proximity.c
        ${pkgs.python3}/bin/python3 ${./tests/phosh-lockscreen-idle-test.py} \
          --source ../src/screen-saver-manager.c --brightness-source ../src/brightness-manager.c
        ${pkgs.python3}/bin/python3 -B ${playbackTests}/test-gvc.py ..
        ${pkgs.python3}/bin/python3 -B ${playbackTests}/test-capture.py ..
        ${pkgs.python3}/bin/python3 -B ${playbackTests}/test-session.py ..
        ${pkgs.python3}/bin/python3 -B ${playbackTests}/test-suspend.py ..
        ${pkgs.python3}/bin/python3 -B ${playbackTests}/test-init.py ..
        ${pkgs.python3}/bin/python3 -B ${playbackTests}/test-uncertain.py ..
      ''
      + lib.optionalString (!wakeScreen) ''
        ${pkgs.python3}/bin/python3 -B ${../../pkgs/phosh-suspend-delay}/test.py ..
      '';
  });
in
{
  imports = [
    ./automatic-suspend.nix
    ./phosh-cellular-intent.nix
  ];

  options.mobile.phosh = {
    basePackage = lib.mkOption {
      type = lib.types.package;
      default = pkgs.phosh;
      description = "Phosh package to which the wake, keyboard and fingerprint patches are applied.";
    };
    fingerprint.enable = lib.mkEnableOption "the opt-in optical fingerprint lockscreen";
    lockscreenDimTimeout = lib.mkOption {
      type = lib.types.ints.between 0 3600;
      default = 8;
      description = ''
        Seconds of inactivity before dimming the locked display. Zero disables
        this dimming policy. Dimming is skipped if this is not shorter than a
        nonzero lockscreenIdleTimeout. Mobile Settings can change this default.
      '';
    };
    lockscreenIdleTimeout = lib.mkOption {
      type = lib.types.ints.between 0 3600;
      default = 10;
      description = ''
        Seconds of inactivity before blanking the locked display. Calls and
        optical authentication keep their own display policy. Zero restores
        the normal session screen-off policy. Dimming has its own timeout.
        This changes display power only, not automatic suspend.
      '';
    };
    wakeScreenOnResume = lib.mkOption {
      type = lib.types.bool;
      default = true;
      description = ''
        Light the display automatically on system resume. Disable for background
        monitoring wakes; physical input and explicit shell wake requests still
        light it. This does not itself enable automatic suspend.
      '';
    };

    backgroundResumeIdleTimeout = lib.mkOption {
      type = lib.types.ints.between 0 3600;
      default = 0;
      example = 60;
      description = ''
        Maximum idle wait in seconds before returning to an otherwise permitted
        automatic suspend after a dark resume. Physical activity and explicit
        screen wake requests restore the ordinary GNOME idle policy. Zero
        disables this shorter interval. Requires wakeScreenOnResume to be false;
        GNOME's automatic suspend settings and inhibitors still apply.
      '';
    };
  };

  config = {
    assertions = [
      {
        assertion = resumeTimeout == 0 || !wakeScreen;
        message = "mobile.phosh.backgroundResumeIdleTimeout requires wakeScreenOnResume = false.";
      }
    ];

    services.xserver.desktopManager.phosh.package =
      if fingerprint then
        pkgs.callPackage ../../pkgs/phosh-fingerprint { phosh = resumePhosh; }
      else
        resumePhosh;

    nixpkgs.overlays = lib.mkIf (!wakeScreen) [
      (_final: previous: {
        gnome-settings-daemon = previous.gnome-settings-daemon.overrideAttrs (old: {
          patches = (old.patches or [ ]) ++ [ ./patches/gsd-power-wake-screen-on-resume.patch ];
        });
      })
    ];

    programs.dconf.profiles.user.databases = [
      {
        settings."mobi/phosh/shell/lockscreen" = {
          idle-timeout = lib.gvariant.mkUint32 config.mobile.phosh.lockscreenIdleTimeout;
          dim-timeout = lib.gvariant.mkUint32 config.mobile.phosh.lockscreenDimTimeout;
        };
      }
    ]
    ++ lib.optionals (!wakeScreen) [
      {
        settings."org/gnome/settings-daemon/plugins/power" = {
          wake-screen-on-resume = false;
          background-resume-idle-timeout = lib.gvariant.mkUint32 resumeTimeout;
        };
      }
    ];
  };
}
