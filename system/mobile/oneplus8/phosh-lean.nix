{
  config,
  lib,
  pkgs,
  ...
}:

let
  mediaKeys = pkgs.callPackage ../../../pkgs/gvc-reconnect {
    package = pkgs.gnome-settings-daemon;
  };
in
{
  imports = [
    ./phosh.nix
    ./audio.nix
    ./bluetooth.nix
    ./display.nix
    ../phosh-settings.nix
    ../maintenance.nix
  ];

  # Mobile Settings also references Phosh's plugin preferences. Trim the base
  # package for every consumer in this phone configuration, not only the shell.
  nixpkgs.overlays = [
    (final: previous: {
      xdg-desktop-portal = final.callPackage ../../../pkgs/xdg-desktop-portal-realtime {
        package = previous.xdg-desktop-portal;
      };
      gnome-shell-schemas = final.callPackage ../../../pkgs/gnome-schemas-only {
        package = previous.gnome-shell;
      };
      gnome-control-center-schemas = final.callPackage ../../../pkgs/gnome-schemas-only {
        package = previous.gnome-control-center;
      };
      # Session startup only needs these schemas in a Phosh session. Its stock
      # wrapper otherwise retains the GNOME Shell runtime a second time.
      gnome-session = previous.gnome-session.override { gnome-shell = final.gnome-shell-schemas; };
      # Keep the settings panels compatible with phosh-mobile-minimal's
      # Phosh 0.58 schemas and the wvkbd panel. Settings 0.59 expects the
      # migrated mobi.phosh.shell schema and a different OSK selection path.
      phosh-mobile-settings = previous.phosh-mobile-settings.overrideAttrs (
        finalAttrs: _: {
          version = "0.54.0";
          src = final.fetchFromGitLab {
            domain = "gitlab.gnome.org";
            group = "World";
            owner = "Phosh";
            repo = "phosh-mobile-settings";
            rev = "v${finalAttrs.version}";
            hash = "sha256-TuwxzzalNhNJwPmmPJmxsHebzksPYv8jV6K0vYntQIw=";
            forceFetchGit = true;
          };
        }
      );
      phosh = final.callPackage ../../../pkgs/gvc-reconnect {
        package = final.callPackage ../../../pkgs/phosh-mobile-minimal { phosh = previous.phosh; };
      };
    })
  ];
  # Reuse the configured package's identical portal policy. The NixOS default
  # retains another, unpatched Phosh and its broad GNOME dependencies.
  xdg.portal.configPackages = lib.mkForce [ config.services.xserver.desktopManager.phosh.package ];

  # The generic Phosh module enables the broad GNOME core closures. Keep the
  # services Phosh actually needs for this immutable bring-up image, but leave
  # the full workstation shell and its control-center/media stack out.
  services = {
    graphical-desktop.enable = lib.mkForce false;
    gnome = {
      core-shell.enable = lib.mkForce false;
      core-os-services.enable = lib.mkForce false;
      gnome-settings-daemon.enable = true;
    };

    accounts-daemon.enable = true;
    upower = {
      enable = true;
      package = pkgs.callPackage ../../../pkgs/upower-instantnoodle { };
    };
    udisks2.enable = true;

    # The trimmed GNOME closure does not supply an audio server. Phosh and
    # Settings Daemon need the PulseAudio protocol for volume controls even
    # when the built-in sound card is still awaiting kernel support.
    pipewire = {
      enable = true;
      alsa.enable = true;
      pulse.enable = true;
    };
  };

  security.rtkit.enable = true;
  # The controller is initialized in stage 1. Supply BlueZ in the trimmed
  # desktop so Phosh and GNOME Settings can manage it through D-Bus.
  hardware.bluetooth.enable = true;
  hardware.graphics.enable = true;
  environment = {
    pathsToLink = [ "/share/gnome-session" ];
    systemPackages = with pkgs; [
      adwaita-icon-theme
      gnome-session
      gnome-themes-extra
      hicolor-icon-theme
      # Apps such as Riff use xdg-open to launch browser authentication.
      xdg-utils
      xdg-user-dirs
    ];
  };
  fonts = {
    packages = with pkgs; [
      cantarell-fonts
      dejavu_fonts
      liberation_ttf
      noto-fonts
      noto-fonts-color-emoji
    ];
    fontconfig.defaultFonts = {
      sansSerif = [
        "Cantarell"
        "Noto Sans"
      ];
      serif = [
        "Noto Serif"
        "DejaVu Serif"
      ];
      monospace = [
        "DejaVu Sans Mono"
        "Liberation Mono"
      ];
      emoji = [ "Noto Color Emoji" ];
    };
    # GNOME requests Adwaita Sans/Mono, which this small profile does not ship.
    # Preserve the pre-CJK Latin fallback instead of letting added font families
    # change the lock-screen clock and other UI text. `accept` still allows an
    # installed Adwaita font to win. DejaVu supplies symbols absent from Noto
    # Sans, notably the clock's U+2236 ratio separator; CJK comes after those.
    fontconfig.aliases = {
      "Adwaita Sans" = {
        binding = "same";
        accept = [
          "Noto Sans"
          "DejaVu Sans"
        ];
      };
      "Adwaita Mono" = {
        binding = "same";
        accept = [ "DejaVu Sans Mono" ];
      };
    };
  };
  programs.dconf.enable = true;
  # Select only the shortcut service, avoiding a global GSD override that
  # rebuilds unrelated GNOME libraries and applications for this GVC fix.
  system.build.oneplus8MediaKeys = mediaKeys;
  systemd.user.services."org.gnome.SettingsDaemon.MediaKeys".serviceConfig.ExecStart = [
    ""
    "${mediaKeys}/libexec/gsd-media-keys"
  ];
  # Provide one user agent and the standard login-shell socket environment.
  programs.ssh.startAgent = true;
  services.gnome.gcr-ssh-agent.enable = false;
  # The document portal invokes fusermount3 when handing files between apps.
  programs.fuse.enable = true;
  security.polkit.enable = true;
  systemd = {
    defaultUnit = "graphical.target";
    packages = [
      pkgs.gnome-session
      pkgs.xdg-user-dirs
    ];
    # Installing xdg-user-dirs alone does not enable its user unit. Initialize
    # standard directories before apps cache GLib's media directory lookups.
    user.services.xdg-user-dirs.wantedBy = [ "graphical-session-pre.target" ];
  };
}
