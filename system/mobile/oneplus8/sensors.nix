{ firmwarePackage }:

{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.sensors;
  kernel = config.mobile.boot.stage-1.kernel.package;
  sensorModule = import ../../../pkgs/oneplus8-sensor-smem-probe {
    inherit kernel lib;
    production = true;
    qcomteeProbe = import ../../../pkgs/qcomtee-probe-module { inherit kernel lib; };
  };
  libssc = pkgs.callPackage ../../../pkgs/libssc { };
  hexagonrpc = pkgs.callPackage ../../../pkgs/hexagonrpc { };
  configuration = pkgs.writeText "oneplus8-sensors.json" (
    builtins.toJSON {
      hostname = config.networking.hostName;
      inherit (cfg) stateDirectory;
      kernel = toString kernel;
      firmware = toString firmwarePackage;
      module = "${sensorModule}/lib/modules/${kernel.modDirVersion}/extra/oneplus8_sensor_smem.ko";
      libssc = toString libssc;
    }
  );
  control = "${pkgs.python3}/bin/python3 ${./sensors.py}";
  provision = pkgs.writeShellApplication {
    name = "oneplus8-provision-sensors";
    text = ''
      exec ${pkgs.python3}/bin/python3 ${./sensor-state.py} --directory ${lib.escapeShellArg cfg.stateDirectory} "$@"
    '';
  };
in
{
  options.mobile.oneplus8.sensors = {
    enable = lib.mkEnableOption "OnePlus 8 stock SSC motion, light and proximity sensors";
    stateDirectory = lib.mkOption {
      type = lib.types.str;
      default = "/var/lib/oneplus8-sensors";
      description = ''
        Private state provisioned from this phone's own saved sensor registry and
        stock configuration. Calibration never enters the Nix store. Provision
        with oneplus8-provision-sensors before starting the sensor services.
      '';
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = lib.hasPrefix "/var/lib/" cfg.stateDirectory;
        message = "OnePlus 8 private sensor state must be under /var/lib.";
      }
    ];

    hardware.sensor.iio = {
      enable = true;
      package = pkgs.iio-sensor-proxy.override { inherit libssc; };
    };
    environment.systemPackages = [ provision ];
    system.build.oneplus8SensorModule = sensorModule;
    system.build.oneplus8SensorConfiguration = configuration;

    # The state directory is deliberately not precreated: provisioning publishes
    # the complete private tree atomically and refuses to replace calibration.
    systemd.tmpfiles.rules = [
      "d /lib/firmware 0755 root root -"
      "d /run/oneplus8-sensors-control 0700 root root -"
    ];

    services.udev.extraRules = ''
      # Sensors live on SLPI, not ADSP. Avoid probing the same QRTR service twice.
      SUBSYSTEM=="misc", KERNEL=="fastrpc-adsp*", ENV{IIO_SENSOR_PROXY_TYPE}=""
      SUBSYSTEM=="misc", KERNEL=="fastrpc-sdsp*", ENV{IIO_SENSOR_PROXY_TYPE}="ssc-accel ssc-light ssc-proximity ssc-compass", ENV{ACCEL_MOUNT_MATRIX}="-1,0,0;0,-1,0;0,0,1"
    '';

    systemd.services.oneplus8-sensors-setup = {
      description = "Configure OnePlus 8 stock sensor firmware and private registry";
      # Retain the live SLPI setup until the configured kernel is booted.
      restartIfChanged = false;
      wantedBy = [ "multi-user.target" ];
      wants = [ "oneplus8-sensors-rpc.service" ];
      after = [
        "local-fs.target"
        "systemd-tmpfiles-setup.service"
        "systemd-modules-load.service"
        "sys-kernel-debug.mount"
      ];
      before = [
        "oneplus8-sensors-rpc.service"
        "iio-sensor-proxy.service"
      ];
      path = [
        pkgs.kmod
        pkgs.systemd
      ];
      serviceConfig = {
        Type = "oneshot";
        RemainAfterExit = true;
        ExecStart = "${control} start ${configuration}";
        ExecStopPost = "${control} stop ${configuration}";
        TimeoutStartSec = 60;
        TimeoutStopSec = 60;
        RuntimeDirectory = "oneplus8-sensors";
        RuntimeDirectoryMode = "0700";
        RuntimeDirectoryPreserve = "yes";
        UMask = "0077";
        ProtectSystem = "strict";
        ProtectHome = true;
        ReadWritePaths = [
          "/lib/firmware"
          "/run/oneplus8-sensors-control"
        ];
        LimitCORE = 0;
      };
    };

    systemd.services.oneplus8-sensors-rpc = {
      description = "Read-only FastRPC host for OnePlus 8 SLPI sensors";
      # Its readiness check shares the setup's kernel-bound configuration.
      restartIfChanged = false;
      requires = [ "oneplus8-sensors-setup.service" ];
      after = [ "oneplus8-sensors-setup.service" ];
      bindsTo = [ "oneplus8-sensors-setup.service" ];
      partOf = [ "oneplus8-sensors-setup.service" ];
      wants = [ "iio-sensor-proxy.service" ];
      before = [ "iio-sensor-proxy.service" ];
      path = [ pkgs.systemd ];
      unitConfig = {
        StartLimitIntervalSec = 120;
        StartLimitBurst = 3;
      };
      serviceConfig = {
        Type = "exec";
        ExecStart = "${hexagonrpc}/bin/hexagonrpcd -f /dev/fastrpc-sdsp -d sdsp -s -R /run/oneplus8-sensors/root";
        ExecStartPost = "${control} ready ${configuration}";
        TimeoutStartSec = 45;
        TimeoutStopSec = 15;
        Restart = "on-failure";
        RestartSec = 5;
        ProtectSystem = "strict";
        ProtectHome = true;
        ProtectKernelModules = true;
        ProtectKernelTunables = true;
        ProtectControlGroups = true;
        NoNewPrivileges = true;
        DevicePolicy = "closed";
        DeviceAllow = [ "/dev/fastrpc-sdsp rw" ];
        ReadWritePaths = [ "/run/oneplus8-sensors-control" ];
        UMask = "0077";
        LimitCORE = 0;
      };
    };

    systemd.services.iio-sensor-proxy = {
      requires = [ "oneplus8-sensors-rpc.service" ];
      after = [ "oneplus8-sensors-rpc.service" ];
      bindsTo = [ "oneplus8-sensors-rpc.service" ];
      partOf = [
        "oneplus8-sensors-setup.service"
        "oneplus8-sensors-rpc.service"
      ];
    };
  };
}
