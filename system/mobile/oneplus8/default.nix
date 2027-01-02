{ inputs }:

{
  config,
  lib,
  pkgs,
  ...
}:

{
  imports = [
    "${inputs.mobile-nixos-oneplus8}/examples/common-configuration.nix"
    ./operator.nix
    ./rtc.nix
    ./location-settings.nix
    ./android-sensors.nix
    ./bootloader.nix
    ./firmware.nix
    ./base.nix
    ./battery-safety.nix
    ./charging.nix
    ../systemd-wake-timers.nix
    ./power-profiles.nix
    ./phosh-lean.nix
    ./writable-root.nix
    ./keymaster-unlock.nix
    ./encrypted-root.nix
    ./haptics.nix
    ./flash.nix
    ./alert-slider.nix
    ./touch-wake.nix
    ./modem-wake.nix
    ./audio-pd.nix
    ./ims.nix
    ./voice-runtime.nix
    (import ./voice-pcm.nix { inherit inputs; })
    ./telephony.nix
    ./euicc.nix
    ./reference-apps.nix
    ../android-apps.nix
    ./waydroid-camera.nix
    (import ../terminal.nix {
      inherit inputs;
      # Mobile NixOS uses its own npins revision, not the workstation flake's
      # Nixpkgs input. Keep interactive packages on the actual phone baseline.
      nixpkgsRegistry = {
        type = "tarball";
        url =
          (builtins.fromJSON (builtins.readFile "${inputs.mobile-nixos-oneplus8}/npins/sources.json"))
          .pins.nixpkgs.url;
      };
    })
    (import ./daily-apps.nix { inherit inputs; })
    ../cpu-frequency.nix
    ../kernel-tracing.nix
    ../phosh-wayvnc.nix
    ../sm8250-display-handoff.nix
    ../../nixos/modules/services/airpods-helper
    (import ./sdx55-modem.nix {
      firmwarePackage = config.mobile.oneplus8.firmware.modem;
      runtimeFirmware = config.mobile.oneplus8.firmware.runtime;
    })
    (import ./sensors.nix {
      firmwarePackage = config.mobile.oneplus8.firmware.sensors;
    })
    (import ./wvkbd.nix { inherit inputs; })
  ];

  module.services.airpods-helper.enable = true;

  # The generic GBM allocator supports the camera's YV12 preview buffers;
  # the current minigbm wrapper crashes Android's compositor on these buffers.
  mobile.androidApps.legacyGpuAllocator = lib.mkDefault true;
  mobile.androidApps.displayFocusFix = lib.mkDefault true;
  mobile.androidApps.displayPowerSync = lib.mkDefault true;

  # Keep the charger-mode workaround local to this guest. Remove the init
  # overlay on stop so a rollback does not leave the rule enabled.
  systemd.services.waydroid-container.serviceConfig = lib.mkIf config.mobile.androidApps.enable (
    let
      target = "/var/lib/waydroid/overlay/vendor/etc/init/mobile-charger-boot.rc";
    in
    {
      ExecStartPre = [ "${pkgs.coreutils}/bin/install -Dm644 ${./waydroid-charger-boot.rc} ${target}" ];
      ExecStopPost = [ "${pkgs.coreutils}/bin/rm -f ${target}" ];
    }
  );

  mobile.terminal.enable = lib.mkDefault config.mobile.oneplus8.apps.daily.enable;
  mobile.phosh.remoteDesktop.enable = lib.mkDefault config.mobile.oneplus8.apps.daily.enable;
  mobile.oneplus8.touchWake.enable = lib.mkDefault true;

  # Share the driver set qualified on a OnePlus 8 development handset.
  # Otherwise an ordinary rebuild silently drops the idle-clock and retained
  # modem-link fixes that were previously selected only by build overrides.
  # These defaults do not enable automatic suspend or change the user's profile.
  mobile.development = {
    sdx55ResumeWakeVote = lib.mkDefault true;
    sdx55FastLinkOn = lib.mkDefault true;
    geniSerialSuspendIrqGuard = lib.mkDefault true;
    geniSerialSystemSleep = lib.mkDefault true;
    lpassIdleVotes = lib.mkDefault true;
    q6afeClockVoteTransactions = lib.mkDefault true;
    camccRuntimeIdle = lib.mkDefault true;
    dsiPhySleepClockRelease = lib.mkDefault true;
  };

  # A phone need not be a build server to have its kernel built with the same
  # persistent ccache wrapper on the native builders. The builder role already adds it.
  nixpkgs.overlays = lib.optional (!(config.module.build-ccache.enable or false)) (
    import ../kernel-ccache-overlay.nix { }
  ) ++ [
    # This kernel is built without module signing, so the module aggregator
    # must not merge per-module certificates that kbuild never produced.
    (import ../kernel-modules-signing-overlay.nix)
  ];

  environment.systemPackages = [
    (lib.getBin pkgs.e2fsprogs)
    pkgs.ripgrep
    pkgs.rtk
  ];

  nix.settings = {
    # Persist store files before registering them. Sudden phone resets must
    # not leave Nix trusting empty derivations whose metadata reached disk.
    fsync-store-paths = true;
    experimental-features = [
      "nix-command"
      "flakes"
    ];
  };
}
