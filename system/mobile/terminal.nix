{ inputs, nixpkgsRegistry }:

{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.terminal;
  # The upstream family includes 96 files (222 MiB). Terminals only need
  # these four monospaced faces. Copy rather than symlink to keep the other
  # weights/families out of the runtime closure.
  terminalFont = pkgs.runCommand "mobile-terminal-font" { allowedReferences = [ ]; } ''
    for style in Regular Bold Italic BoldItalic; do
      install -Dm444 \
        ${pkgs.nerd-fonts.jetbrains-mono}/share/fonts/truetype/NerdFonts/JetBrainsMono/JetBrainsMonoNerdFontMono-$style.ttf \
        $out/share/fonts/truetype/JetBrainsMonoNerdFontMono-$style.ttf
    done
  '';
in
{
  imports = [ inputs.home-manager.nixosModules.home-manager ];

  options.mobile.terminal = {
    enable = lib.mkEnableOption "a small personal terminal environment on mobile";
    homeModules = lib.mkOption {
      type = lib.types.listOf lib.types.deferredModule;
      default = [ ../../profiles/terminal-home.nix ];
      description = "Home Manager modules for the optional terminal profile.";
    };
    user = lib.mkOption {
      type = lib.types.str;
      default = config.services.xserver.desktopManager.phosh.user;
      description = "Existing user receiving the mobile shell and terminal configuration.";
    };
  };

  config = lib.mkIf cfg.enable {
    environment.systemPackages = [ pkgs.ptyxis ];
    fonts.packages = [
      terminalFont
      pkgs.noto-fonts-cjk-sans
    ];

    # Defaults only: both applications' own font/zoom preferences still win.
    programs.dconf.profiles.user.databases = [
      {
        settings = {
          "org/gnome/Console" = {
            use-system-font = false;
            custom-font = "JetBrainsMono Nerd Font Mono 10";
            audible-bell = false;
          };
          "org/gnome/Ptyxis" = {
            use-system-font = false;
            font-name = "JetBrainsMono Nerd Font Mono 10";
            audible-bell = false;
          };
        };
      }
    ];

    home-manager = {
      useGlobalPkgs = true;
      useUserPackages = true;
      extraSpecialArgs.hostname = config.networking.hostName;
      users.${cfg.user} = {
        imports = cfg.homeModules;
        home = {
          username = cfg.user;
          homeDirectory = config.users.users.${cfg.user}.home;
          stateVersion = "26.05";
        };
      };
    };

    # Match nix run/nix shell to the system's public Nixpkgs revision. A remote
    # registry pin avoids retaining the entire source tree in the base closure.
    # The phone downloads it on demand, and users can still request other refs.
    nix.registry.nixpkgs.to = nixpkgsRegistry;
    nix.nixPath = lib.mkDefault [ "nixpkgs=flake:nixpkgs" ];
  };
}
