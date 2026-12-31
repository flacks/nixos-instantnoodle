{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.androidApps;
  hwcomposer = pkgs.callPackage ../../pkgs/waydroid-hwcomposer { };
in
{
  imports = [
    ./waydroid-screen-power.nix
    ./waydroid-mpris.nix
    ./waydroid-location.nix
  ];

  options.mobile.androidApps = {
    extraPatches = lib.mkOption {
      type = lib.types.listOf lib.types.path;
      default = [ ];
      description = "Additional platform-specific Waydroid patches.";
    };
    enable = lib.mkEnableOption "on-demand Android apps through Waydroid";
    fullUi = lib.mkOption {
      type = lib.types.bool;
      default = true;
      description = ''
        Open Android apps in a shared Android display. This avoids the Waydroid
        per-task focus callback that can deadlock Android's window and display
        services. Disable to restore upstream app-window behavior.
      '';
    };
    gpuComposition = lib.mkOption {
      type = lib.types.bool;
      default = true;
      description = ''
        Use GPU client composition on Android 13. This avoids stale Waydroid
        surfaces after switching between Android and native applications.
        Hardware-accelerated rendering remains enabled.
      '';
    };
    displayFocusFix = lib.mkOption {
      type = lib.types.bool;
      default = false;
      description = ''
        Follow the active Wayland scale and preserve the Android display across focus changes. The
        ARM64 Android 13 library is applied only to the qualified image pair;
        changing images restores their stock library until requalified.
      '';
    };
    displayReconnectFix = lib.mkOption {
      type = lib.types.bool;
      default = cfg.displayFocusFix;
      defaultText = lib.literalExpression "config.mobile.androidApps.displayFocusFix";
      description = ''
        Protect Android 13 against displays disappearing during rotation and
        app switches. Uses the display focus fix's image checks and two
        read-only guest mounts. Other images keep their own display files.
      '';
    };
    backRotationFix = lib.mkOption {
      type = lib.types.bool;
      default = false;
      description = ''
        Refresh Android Back gesture bounds when System UI recreates the
        navigation bar. Use a read-only System UI mount on the qualified
        Waydroid Android 13 development image only.
      '';
    };
    legacyGpuAllocator = lib.mkOption {
      type = lib.types.bool;
      default = false;
      description = ''
        Use Waydroid's legacy Mesa GBM allocator. On the OnePlus 8, the newer
        minigbm wrapper exports camera YV12 buffers that Android's GPU compositor
        cannot import. The legacy allocator retains hardware acceleration.
      '';
    };
  };

  config = lib.mkIf config.mobile.androidApps.enable {
    virtualisation.waydroid.enable = true;
    virtualisation.waydroid.package = lib.mkDefault (
      pkgs.waydroid-nftables.overrideAttrs (old: {
        patches =
          (old.patches or [ ])
          ++ [
            ./waydroid-pid-limit.patch
            ./waydroid-session-stop.patch
          ]
          ++ cfg.extraPatches
          ++ lib.optionals config.mobile.androidApps.fullUi [
            ./waydroid-full-ui.patch
            ./waydroid-notification-focus.patch
          ]
          ++ lib.optional config.mobile.androidApps.legacyGpuAllocator ./waydroid-legacy-gbm.patch;
        postPatch =
          (old.postPatch or "")
          + ''
            substituteInPlace tools/helpers/lxc.py \
              --replace-fail '@pidLimitHook@' '${pkgs.writeShellScript "waydroid-pid-limit" ''
                set -eu
                # LXC runs pre-mount in the new namespaces with the host proc mount.
                # Android init needs per-service groups to restart netd after a
                # framework exit. Keep the writable mount inside the payload.
                for ns in pid cgroup; do
                  child=$(${pkgs.coreutils}/bin/readlink "/proc/self/ns/$ns")
                  host=$(${pkgs.coreutils}/bin/readlink "/proc/1/ns/$ns")
                  test "$child" != "$host"
                done
                test "$(< /proc/self/cgroup)" = '0::/'
                ${pkgs.gnugrep}/bin/grep -Eq ' - cgroup2 [^ ]+ [^ ]*,nsdelegate(,|$)' /proc/self/mountinfo
                release=$(${pkgs.coreutils}/bin/uname -r)
                major=''${release%%.*}
                rest=''${release#*.}
                minor=''${rest%%.*}
                if (( major < 6 || (major == 6 && minor < 14) )); then
                  echo "Waydroid needs Linux >=6.14 for its private PID limit" >&2
                  exit 1
                fi
                printf '65535\n' > /proc/sys/kernel/pid_max
              ''}'
            ${pkgs.python3}/bin/python3 ${./tests/waydroid-process-groups.py} tools/helpers/lxc.py
            ${pkgs.python3}/bin/python3 ${./tests/waydroid-session-stop.py} tools/actions/container_manager.py
          ''
          + lib.optionalString config.mobile.androidApps.fullUi ''
            substituteInPlace tools/actions/app_manager.py \
              --replace-fail '@wlrctl@' '${lib.getExe pkgs.wlrctl}'
            ${pkgs.python3}/bin/python3 ${./tests/waydroid-full-ui.py} tools/actions/app_manager.py
            ${pkgs.python3}/bin/python3 ${./tests/waydroid-notification-focus.py} tools/services/notification_manager.py
          ''
          + lib.optionalString cfg.displayReconnectFix (
            import ../../pkgs/waydroid-surfaceflinger {
              inherit pkgs;
              backRotation = cfg.backRotationFix;
            }
          );
      })
    );

    # Bionic's 32-bit recursive mutexes store the owner TID in 16 bits. The
    # namespace-local limit needs Linux 6.14; older kernels change the host too.
    assertions = [
      {
        assertion = !cfg.backRotationFix || cfg.displayReconnectFix;
        message = "The Waydroid Back fix requires displayReconnectFix for image qualification.";
      }
      {
        assertion = !cfg.displayReconnectFix || cfg.displayFocusFix;
        message = "The Waydroid reconnect fix requires displayFocusFix to verify the Android images.";
      }
      {
        assertion = !cfg.displayFocusFix || pkgs.stdenv.hostPlatform.isAarch64;
        message = "The qualified Waydroid display focus fix requires ARM64 images.";
      }
      {
        assertion = lib.versionAtLeast config.boot.kernelPackages.kernel.version "6.14";
        message = "mobile.androidApps requires Linux 6.14 or newer for Waydroid's private PID limit.";
      }
    ];

    # Android's netd still uses its own legacy iptables binaries, even when
    # the host-side bridge helper uses nftables.
    mobile.kernel.structuredConfig = [
      (
        helpers: with helpers; {
          NETFILTER_XTABLES_LEGACY = whenAtLeast "6.17" yes;
          IP_NF_FILTER = module;
          IP_NF_MANGLE = module;
          IP_NF_RAW = module;
          IP_NF_NAT = module;
          IP6_NF_FILTER = module;
          IP6_NF_MANGLE = module;
          IP6_NF_RAW = module;
          IP6_NF_NAT = module;
        }
      )
    ];

    # Android cannot execute NixOS's modprobe path inside its mount namespace.
    # Load the legacy socket interfaces on demand before starting the container.
    systemd.services.waydroid-container.serviceConfig.ExecStartPre = [
      "${pkgs.kmod}/bin/modprobe -a ip_tables ip6_tables"
    ]
    ++ [
      (pkgs.writeShellScript "waydroid-hwcomposer-overlay" ''
        exec ${pkgs.python3}/bin/python3 ${./waydroid-hwcomposer-overlay.py} ${lib.optionalString cfg.displayFocusFix ''
          --library ${hwcomposer}/lib/hw/hwcomposer.waydroid.so \
          --images ${pkgs.writeText "waydroid-qualified-images.json" (builtins.toJSON hwcomposer.supportedImages)}
        ''}
      '')
      (pkgs.writeShellScript "waydroid-display-density-overlay" ''
        set -eu
        root=/var/lib/waydroid/overlay/vendor/etc
        ${
          if cfg.displayFocusFix then
            ''
              ${pkgs.coreutils}/bin/install -Dm644 ${./waydroid-display-density.rc} "$root/init/mobile-display-density.rc"
              ${pkgs.coreutils}/bin/install -Dm644 ${./waydroid-display-density.sh} "$root/mobile-display-density.sh"
            ''
          else
            ''
              ${pkgs.coreutils}/bin/rm -f "$root/init/mobile-display-density.rc" "$root/mobile-display-density.sh"
            ''
        }
      '')
      (pkgs.writeShellScript "waydroid-gpu-composition-overlay" ''
        set -eu
        ${
          if config.mobile.androidApps.gpuComposition then
            ''
              ${pkgs.coreutils}/bin/install -Dm644 ${./waydroid-gpu-composition.rc} \
                /var/lib/waydroid/overlay/vendor/etc/init/mobile-gpu-composition.rc
              ${pkgs.coreutils}/bin/install -Dm644 ${./waydroid-gpu-composition.sh} \
                /var/lib/waydroid/overlay/vendor/etc/mobile-gpu-composition.sh
            ''
          else
            ''
              ${pkgs.coreutils}/bin/rm -f \
                /var/lib/waydroid/overlay/vendor/etc/init/mobile-gpu-composition.rc \
                /var/lib/waydroid/overlay/vendor/etc/mobile-gpu-composition.sh
            ''
        }
      '')
    ];

    # The upstream package provides D-Bus activation. Launching Waydroid starts
    # the service; a phone need not start an Android runtime at every boot.
    systemd.services.waydroid-container.wantedBy = lib.mkForce [ ];

    # Android's compositor cannot keep using the old Wayland connection after
    # Phosh exits. Stop Android before the compositor, including session
    # restarts, rather than leaving its framework attached to a lost display.
    # PartOf propagates stop/restart without starting Waydroid at login.
    systemd.services.waydroid-container.after = lib.optional config.services.xserver.desktopManager.phosh.enable "phosh.service";
    systemd.services.waydroid-container.partOf = lib.optional config.services.xserver.desktopManager.phosh.enable "phosh.service";

    # Start the Android session with the desktop session so services can
    # depend on it. The session needs Phosh's Wayland socket and session bus,
    # so it belongs to the user manager, not the system boot.
    systemd.user.services.waydroid-session = {
      description = "Waydroid Android session";
      wantedBy = [ "graphical-session.target" ];
      partOf = [ "graphical-session.target" ];
      after = [ "graphical-session.target" ];
      serviceConfig = {
        ExecStart = "${config.virtualisation.waydroid.package}/bin/waydroid session start";
        Restart = "on-failure";
        RestartSec = 5;
      };
    };
  };
}
