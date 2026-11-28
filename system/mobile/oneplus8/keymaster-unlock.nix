{
  config,
  lib,
  pkgs,
  ...
}:
let
  cfg = config.mobile.oneplus8.keymasterUnlock;
  kernel = config.mobile.boot.stage-1.kernel.package;
  release = import ../../../pkgs/qseecom-key-release {
    inherit kernel lib;
    qcomteeProbe = import ../../../pkgs/qcomtee-probe-module { inherit kernel lib; };
  };
  client = pkgs.callPackage ../../../pkgs/qseecom-key-release/client.nix { };
  task = pkgs.runCommand "oneplus8-keymaster-module-task" { } ''
    mkdir -p $out
    cp ${./keymaster-unlock.rb} $out/task.rb
  '';
in
{
  options.mobile.oneplus8.keymasterUnlock = {
    enable = lib.mkEnableOption "development-only OnePlus 8 Keymaster LUKS activation";
    devices = lib.mkOption {
      default = { };
      type = lib.types.attrsOf (
        lib.types.submodule {
          options = {
            envelope = lib.mkOption {
              type = lib.types.str;
              description = ''
                Absolute runtime path to the existing wrapped-key envelope.
                This option does not enroll a key or add one to a LUKS volume.
                Do not put a plaintext key in Nix configuration or the store.
              '';
            };
            mounts = lib.mkOption {
              type = lib.types.listOf lib.types.str;
              default = [ ];
              description = "Stage-1 mount points containing this envelope or LUKS image.";
            };
          };
        }
      );
      description = ''
        Existing LUKS mappings to open through the hardware release provider.
        Define a matching stage-1 LUKS device and set its fallbackToPassword
        option to enable passphrase recovery. This orange-state prototype does not enforce
        authenticated boot or protect against replacement boot software.
      '';
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = cfg.devices != { } && config.mobile.device.name == "oneplus-instantnoodle";
        message = "OnePlus 8 Keymaster unlock requires at least one mapping on oneplus-instantnoodle.";
      }
      {
        assertion = lib.all (d: lib.hasPrefix "/" d.envelope) (lib.attrValues cfg.devices);
        message = "OnePlus 8 wrapped-key envelope paths must be absolute runtime paths.";
      }
    ];
    mobile.boot.stage-1 = {
      luks.unlockProviders = lib.mapAttrs (_: d: {
        command = [
          "qcom-keymaster-luks-open"
          d.envelope
        ];
        inherit (d) mounts;
      }) cfg.devices;
      bootConfig.oneplus8KeyReleaseMappings = lib.attrNames cfg.devices;
      contents = [
        {
          object = "${release}/lib/modules/${kernel.modDirVersion}/extra/qseecom_key_release.ko";
          symlink = "/etc/oneplus8-key-release.ko";
        }
      ];
      extraUtils = lib.mkAfter [
        { package = client; }
        {
          package = pkgs.kmod;
          binaries = [ "insmod" ];
        }
      ];
      tasks = [ task ];
    };
  };
}
