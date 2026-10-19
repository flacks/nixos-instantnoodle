{
  config,
  lib,
  options,
  pkgs,
  utils,
  ...
}:

let
  inherit (lib)
    escapeShellArg
    mkEnableOption
    mkIf
    mkOption
    ;
  inherit (lib.types) package strMatching;
  cfg = config.module.services.oneplus8-fingerprint-development;
  kernel = config.mobile.boot.stage-1.kernel.package;
  qcomteeProbe = import ../../../../../pkgs/qcomtee-probe-module { inherit kernel lib; };
  power = import ../../../../../pkgs/oneplus8-fingerprint-power {
    inherit kernel lib qcomteeProbe;
  };
  tee = import ../../../../../pkgs/qseecom-tee-module { inherit kernel lib qcomteeProbe; };
  root = "/var/lib/${cfg.stateDirectory}";
  # Ship the shared tools on every handset, but do not invent calibration or
  # start trusted-app listeners until its private state has been provisioned.
  provisionedDirectories = [
    "${root}/firmware"
    "${root}/state"
  ];
  fingerprintLibrary = pkgs.callPackage ../../../../../pkgs/libfprint-goodixtee {
    oneplus8-fingerprint-client = cfg.clientPackage;
  };
  fingerprintDaemon = pkgs.fprintd.override { libfprint = fingerprintLibrary; };
  loginScreenSchemas = pkgs.callPackage ../../../../../pkgs/gdm-settings-schemas { };
  touchInput = "/dev/input/oneplus8-touchscreen";
  touchDeviceUnit = "${utils.escapeSystemdPath touchInput}.device";
  sensorGeometry = {
    Width = 1080;
    Height = 2400;
    X = 540;
    Y = 1910;
    Radius = 127;
  };
in
{
  imports = [ ../qsee-supplicant ];

  options.module.services.oneplus8-fingerprint-development = {
    enable = mkEnableOption "persistent OnePlus 8 fingerprint development transport";

    clientPackage = mkOption {
      type = package;
      default = pkgs.callPackage ../../../../../pkgs/oneplus8-fingerprint-client { };
      description = "Qualified G5 diagnostic client; this does not enable desktop authentication.";
    };

    stateDirectory = mkOption {
      type = strMatching "[a-zA-Z0-9_-]+(/[a-zA-Z0-9_-]+)*";
      default = "oneplus8-fingerprint-development";
      description = ''
        Root-private directory below /var/lib containing firmware, state and
        this handset's Gatekeeper credentials. Provision existing state before
        enabling the service. No calibration or credential is generated here.
      '';
    };

    backend = {
      enable = mkEnableOption "the G5 fprintd backend without changing PAM authentication";
      users = mkOption {
        default = { };
        description = "Existing Linux user credentials on this handset; no credentials are generated.";
        type = lib.types.attrsOf (
          lib.types.submodule {
            options = {
              group = mkOption { type = lib.types.ints.between 2000000 2999999; };
              handle = mkOption { type = strMatching "/var/lib/[^\n]+"; };
              secret = mkOption { type = strMatching "/var/lib/[^\n]+"; };
            };
          }
        );
      };
    };

    lockscreen.enable = mkEnableOption "fingerprint authentication on the Phosh lockscreen";
  };

  config = mkIf cfg.enable (
    {
      assertions = [
        {
          assertion =
            config.mobile.oneplus8.encryptedRoot.enable
            && config.fileSystems."/".device == "/dev/mapper/mobile-root";
          message = "Fingerprint development state requires the encrypted OnePlus 8 root.";
        }
        {
          assertion = !cfg.lockscreen.enable || cfg.backend.enable;
          message = "The optical fingerprint lockscreen requires the fprintd backend.";
        }
      ]
      ++ lib.optionals cfg.backend.enable [
        {
          assertion = cfg.backend.users != { };
          message = "The fingerprint backend requires an existing handset-local user credential.";
        }
        {
          assertion = lib.all (
            name: builtins.match "[a-z_][a-z0-9_-]*" name != null && builtins.hasAttr name config.users.users
          ) (builtins.attrNames cfg.backend.users);
          message = "Fingerprint user mappings must name configured Linux users.";
        }
        {
          assertion =
            let
              groups = map (user: user.group) (builtins.attrValues cfg.backend.users);
            in
            builtins.length groups == builtins.length (lib.unique groups);
          message = "Fingerprint groups must not be shared between Linux users.";
        }
      ];

      boot.extraModulePackages = [
        power
        tee
      ];
      boot.kernelModules = [
        "qseecom_checked_tee"
      ]
      ++ lib.optional cfg.backend.enable "oneplus8_fingerprint_power";
      # G5 needs roughly 11 MiB of contiguous loading memory. Reserve it
      # before desktop/Android workloads can fragment the DMA region.
      boot.extraModprobeConfig = ''
        options qseecom_checked_tee allow_keymaster=1 load_buffer_size=16777216
      '';
      environment.systemPackages = [
        cfg.clientPackage
      ]
      ++ lib.optional cfg.backend.enable fingerprintDaemon;
      # GNOME Settings hides enrollment without this schema in Phosh sessions.
      environment.sessionVariables.XDG_DATA_DIRS = mkIf cfg.backend.enable [
        "${loginScreenSchemas}/share/gsettings-schemas/${loginScreenSchemas.name}"
      ];
      # Keep discovery opt-in until the desktop authentication backend is enabled.
      # Successful operations may reuse the helper after verified resource release.
      system.build.oneplus8FingerprintPower = power;
      system.build.oneplus8FingerprintTee = tee;
      system.build.oneplus8FingerprintDaemon = fingerprintDaemon;
      systemd.tmpfiles.rules = [ "d /lib/firmware 0755 root root -" ];

      module.services.qsee-supplicant = {
        enable = true;
        utc = true;
        rpmbDevice = "/dev/bsg/0:0:0:49476";
        stateDirectory = "${cfg.stateDirectory}/state";
      };

      systemd.services.oneplus8-fingerprint-setup = {
        description = "Prepare OnePlus 8 fingerprint firmware and private state";
        # The setup is bound to the booted kernel. A userspace switch may stage
        # another kernel, but must not tear down the working trusted-app service.
        restartIfChanged = false;
        before = [ "qsee-supplicant.service" ];
        after = [
          "systemd-modules-load.service"
          "systemd-tmpfiles-setup.service"
        ];
        unitConfig = {
          RequiresMountsFor = root;
          ConditionPathIsDirectory = provisionedDirectories;
        };
        script = ''
          test "$(readlink -f /run/booted-system/kernel)" = '${kernel}/Image.gz'
          test "$(cat /sys/module/qseecom_checked_tee/parameters/allow_keymaster)" = Y
          test "$(cat /sys/module/qseecom_checked_tee/parameters/recovery_required)" = N
          test "$(cat /sys/module/qcom_scm/parameters/qseecom_recovery_required)" = N
          exec ${pkgs.python3}/bin/python3 -B ${./prepare.py} \
            ${escapeShellArg root} ${./firmware.json}
        '';
        serviceConfig = {
          Type = "oneshot";
          RemainAfterExit = true;
          TimeoutStartSec = 20;
          UMask = "0077";
          LimitCORE = 0;
          ProtectSystem = "strict";
          ProtectHome = true;
          ProtectKernelModules = true;
          ProtectKernelTunables = true;
          ProtectControlGroups = true;
          NoNewPrivileges = true;
          PrivateTmp = true;
          ReadWritePaths = [ "/lib/firmware" ];
        };
      };

      systemd.services.qsee-supplicant = {
        after = [ "oneplus8-fingerprint-setup.service" ];
        requires = [ "oneplus8-fingerprint-setup.service" ];
        unitConfig.ConditionPathIsDirectory = provisionedDirectories;
      };

      # Use the upstream D-Bus policy and systemd sandbox. Enabling the generic
      # services.fprintd option also changes PAM defaults, which is a separate step.
      services.dbus.packages = lib.optional cfg.backend.enable fingerprintDaemon;
      systemd.packages = lib.optional cfg.backend.enable fingerprintDaemon;
      environment.etc."oneplus8-fingerprint/users.conf" = mkIf cfg.backend.enable {
        text = lib.generators.toINI { } (
          lib.mapAttrs (_: user: {
            Group = user.group;
            Handle = user.handle;
            Secret = user.secret;
          }) cfg.backend.users
        );
      };
      environment.etc."gnome-control-center/fingerprint.ini" = mkIf cfg.backend.enable {
        text = lib.generators.toINI { } {
          Sensor = sensorGeometry // {
            Name = "Goodix G5 optical fingerprint";
          };
          # Installed 19101 panel's stock oplus,dsi-fod-brightness table.
          # Both drivers use raw DCS brightness; do not scale by max_brightness.
          Illumination = {
            BrightnessFile = "/sys/class/backlight/ae94000.dsi.0/brightness";
            BrightnessLevels = "0;2;4;6;8;12;20;40;60;90;140;200;300;454;600;800;1000;1200;1600;2047;";
            DimAlphas = "255;241;236;235;234;233;228;219;211;203;191;179;168;149;133;115;103;87;64;43;";
          };
        };
      };
      environment.etc."phosh/fingerprint.ini" = mkIf cfg.lockscreen.enable {
        text = lib.generators.toINI { } {
          Sensor = sensorGeometry;
        };
      };
      # The I2C parent is also named s6sy761, including for wake gestures.
      # Match the coordinate input ancestor and its touchscreen capabilities.
      services.udev.extraRules = mkIf cfg.backend.enable ''
        SUBSYSTEM=="input", KERNEL=="event*", SUBSYSTEMS=="input", ATTRS{name}=="s6sy761", ENV{ID_INPUT_TOUCHSCREEN}=="1", SYMLINK+="input/oneplus8-touchscreen", TAG+="systemd"
      '';
      environment.etc."oneplus8-fingerprint/touch.ini" = mkIf cfg.backend.enable {
        text = lib.generators.toINI { } {
          Sensor = sensorGeometry // {
            Input = touchInput;
            Name = "s6sy761";
          };
        };
      };
      security.pam.services.phosh-fingerprint = mkIf cfg.lockscreen.enable {
        text = ''
          auth requisite ${fingerprintDaemon}/lib/security/pam_fprintd.so max-tries=1 timeout=5
          account include phosh
        '';
      };
      systemd.services.fprintd = mkIf cfg.backend.enable {
        unitConfig.ConditionPathIsDirectory = provisionedDirectories;
        after = [
          "qsee-supplicant.service"
          touchDeviceUnit
        ];
        requires = [
          "qsee-supplicant.service"
          touchDeviceUnit
        ];
        serviceConfig = {
          LimitCORE = 0;
          DeviceAllow = [
            "/dev/tee0 rw"
            "/dev/teepriv0 rw"
            "/dev/oneplus8-fingerprint-power rw"
            "${touchInput} r"
          ];
          ReadWritePaths = [ "/sys/kernel/debug/ae94000.dsi.0/fingerprint_hbm" ];
        };
      };
    }
    //
      lib.optionalAttrs
        (options ? mobile.phosh.fingerprint.enable && options ? mobile.phosh.settingsPackage)
        {
          # This service module is also auto-imported by ordinary NixOS hosts.
          # mkIf alone does not hide definitions for undeclared mobile options.
          mobile.phosh.fingerprint.enable = cfg.lockscreen.enable;
          mobile.phosh.settingsPackage = mkIf cfg.backend.enable (
            pkgs.callPackage ../../../../../pkgs/gnome-fingerprint-target { }
          );
        }
  );
}
