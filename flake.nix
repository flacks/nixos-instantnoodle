{
  description = "Composable OnePlus 8 (instantnoodle) Mobile NixOS configuration";

  inputs = {
    nixpkgs.url = "https://flakehub.com/f/NixOS/nixpkgs/0.2605";
    mobile-nixos-oneplus8 = {
      url = "git+ssh://forgejo@racecar.tailnet.4ray.co:2223/jean/mobile-nixos.git?ref=refs/heads/master";
      flake = false;
    };
    home-manager = {
      url = "github:nix-community/home-manager";
      inputs.nixpkgs.follows = "nixpkgs";
    };
    wvkbd = {
      url = "git+https://git.4ray.co/jean/wvkbd.git?ref=refs/heads/master";
      inputs.nixpkgs.follows = "nixpkgs";
    };
    riff = {
      url = "git+https://git.4ray.co/jean/riff.git?ref=refs/heads/development";
      inputs.nixpkgs.follows = "nixpkgs";
    };
  };

  outputs =
    inputs@{ self, ... }:
    {
      packages = inputs.nixpkgs.lib.genAttrs [ "aarch64-linux" "x86_64-linux" ] (
        system: import ./packages.nix { inherit inputs system; }
      );
      apps = inputs.nixpkgs.lib.genAttrs [ "aarch64-linux" "x86_64-linux" ] (system: {
        mobile-nixos-rebuild = {
          type = "app";
          program = "${self.packages.${system}.mobile-nixos-rebuild}/bin/mobile-nixos-rebuild";
          meta.description = "Native ARM Mobile NixOS rebuilds with ccache preflight";
        };
      });
      checks.x86_64-linux = import ./tests { inherit inputs self; };
      lib = import ./lib { inherit inputs; };
      nixosModules = {
        qsee-supplicant = ./system/nixos/modules/services/qsee-supplicant;
        daily = ./profiles/daily.nix;
        android = ./profiles/android.nix;
        default = import ./system/mobile/oneplus8 { inherit inputs; };
        terminal = import ./system/mobile/terminal.nix {
          inherit inputs;
          nixpkgsRegistry = {
            type = "tarball";
            url =
              (builtins.fromJSON (builtins.readFile "${inputs.mobile-nixos-oneplus8}/npins/sources.json"))
              .pins.nixpkgs.url;
          };
        };
      };
      templates.default = {
        path = ./templates/phone;
        description = "Owner-configured OnePlus 8";
      };
    };
}
