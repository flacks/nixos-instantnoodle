{ inputs }:
let
  constructors = import ./constructors.nix { inherit inputs; };
in
constructors
// {
  mkUserdataGptBuilders = args: import ../pkgs/oneplus8-userdata-gpt args;
  mkRootMigrationWorkers = args: import ../pkgs/oneplus8-root-migration/workers.nix args;
  mkRootMigrationTools = args: import ../pkgs/oneplus8-root-migration/tools.nix args;
  mkFirmwarePackages = args: import ../firmware/packages.nix args;
  # Expose the constructor factory for operator-supplied fingerprint credentials/packages.
  withOperator = args: import ./constructors.nix ({ inherit inputs; } // args);
  mkBase =
    {
      modules,
      hostName ? "instantnoodle",
      mobileSource ? inputs.mobile-nixos-oneplus8,
    }:
    import "${mobileSource}/lib/eval-with-configuration.nix" {
      device = "oneplus-instantnoodle";
      system = "aarch64-linux";
      configuration = [
        (import ../system/mobile/oneplus8 {
          inputs = inputs // {
            mobile-nixos-oneplus8 = mobileSource;
          };
        })
      ]
      ++ [ ({ lib, ... }: { networking.hostName = lib.mkForce hostName; }) ]
      ++ modules;
    };
  mkPhone =
    {
      modules,
      hostName ? "instantnoodle",
      autofocus,
      shading,
      fingerprintUsers ? { },
      fingerprintPackages ? { },
    }:
    let
      c = import ./constructors.nix { inherit inputs fingerprintUsers fingerprintPackages; };
      base = import "${inputs.mobile-nixos-oneplus8}/lib/eval-with-configuration.nix" {
        device = "oneplus-instantnoodle";
        system = "aarch64-linux";
        configuration = [
          (import ../system/mobile/oneplus8 { inherit inputs; })
        ]
        ++ [ ({ lib, ... }: { networking.hostName = lib.mkForce hostName; }) ]
        ++ modules;
      };
    in
    c.mkOnePlus8OperationalModem (
      c.mkOnePlus8CallRoutes (
        c.mkOnePlus8NativeVoice (
          c.mkOnePlus8VoiceTrial {
            base = c.mkEncryptedOnePlus8 base;
            inherit autofocus shading;
            hostPCM = true;
          }
        )
      )
    );
}
