{ inputs }:

{
  config,
  lib,
  pkgs,
  ...
}:

let
  # Electron reports the Wayland app ID as "element". Phosh matches this
  # case-sensitively against StartupWMClass when the desktop ID differs.
  element = pkgs.symlinkJoin {
    name = "${pkgs.element-desktop.name}-phosh";
    paths = [ pkgs.element-desktop ];
    postBuild = ''
      desktop="$out/share/applications/element-desktop.desktop"
      rm "$desktop"
      cp ${pkgs.element-desktop}/share/applications/element-desktop.desktop "$desktop"
      chmod u+w "$desktop"
      substituteInPlace "$desktop" --replace-fail 'StartupWMClass=Element' 'StartupWMClass=element'
    '';
    inherit (pkgs.element-desktop) meta;
  };

  # SMS uses ModemManager. Avoid the optional libpurple/XMPP plugin closure.
  chatty = pkgs.chatty.overrideAttrs (old: {
    buildInputs = builtins.filter (
      package:
      !(builtins.elem (lib.getName package) [
        "pidgin"
        "gspell"
      ])
    ) old.buildInputs;
    mesonFlags = (old.mesonFlags or [ ]) ++ [ "-Dpurple=disabled" ];
    # The upstream package hook adds PURPLE_PLUGIN_PATH and retains Pidgin.
    preFixup = "";
  });

  # Qt 5 selects X11 in GNOME sessions even when only Wayland is available.
  # Keep the correction local to this app and reuse its existing Qt plugins.
  keepassxc = pkgs.symlinkJoin {
    name = "${pkgs.keepassxc.name}-wayland";
    paths = [ pkgs.keepassxc ];
    nativeBuildInputs = [ pkgs.makeWrapper ];
    postBuild = ''
      wrapProgram "$out/bin/keepassxc" --set-default QT_QPA_PLATFORM wayland
    '';
    # symlinkJoin has only an 'out' output, so do not advertise the man page.
    meta = pkgs.keepassxc.meta // { outputsToInstall = [ "out" ]; };
  };
in
{
  options.mobile.oneplus8.apps = {
    daily.enable = lib.mkEnableOption "the shared daily phone applications";
    extraPackages = lib.mkOption {
      type = lib.types.listOf lib.types.package;
      default = [ ];
      description = "Additional phone applications without importing a workstation profile.";
    };
  };

  config = lib.mkMerge [
    { environment.systemPackages = config.mobile.oneplus8.apps.extraPackages; }
    (lib.mkIf config.mobile.oneplus8.apps.daily.enable {
      # Both existing phones opt in. The reusable hardware base does not need
      # browsers, mail or a password manager in order to enable the device.
      environment.systemPackages = [
        inputs.riff.packages.${pkgs.stdenv.hostPlatform.system}.default
        pkgs.feishin
        pkgs.mpv
        pkgs.vlc
        element
        keepassxc
        pkgs.firefox
        pkgs.thunderbird
        pkgs.nautilus
        pkgs.gnome-contacts
        pkgs.geary
        pkgs.gnome-calendar
        pkgs.gnome-calculator
        chatty
        pkgs.gnome-system-monitor
        pkgs.gnome-text-editor
      ];

      # Keep the same telephony interfaces on the test and daily phones. The
      # applications do not establish carrier voice or emergency-call support.
      mobile.oneplus8.telephony.enable = lib.mkDefault true;

      # Chatty currently requires libcmatrix even for SMS-only use. Permit only
      # its pinned deprecated dependency in the opt-in phone app profile; do
      # not enable Matrix accounts or allow insecure packages generally.
      nixpkgs.config.permittedInsecurePackages = [ "olm-3.2.16" ];

      services.dbus.packages = [ chatty ];
      systemd.packages = [ chatty ];
      systemd.user.services."sm.puri.Chatty-daemon".wantedBy = [ "gnome-session.target" ];
      xdg.mime.defaultApplications."x-scheme-handler/sms" = "sm.puri.Chatty.desktop";

      # Riff stores its Spotify session through the desktop Secret Service.
      services.gnome.gnome-keyring.enable = true;
      security.pam.services.phosh.enableGnomeKeyring = true;

      # Calls shares the desktop address book through Folks. Register the
      # account and CardDAV backends so Nextcloud contacts can sync normally.
      services.gnome.gnome-online-accounts.enable = true;
      nixpkgs.overlays = [
        (_: previous: {
          # Multiple apps can request the login keyring before the first Phosh PIN.
          gnome-keyring = previous.gnome-keyring.overrideAttrs (old:
            lib.optionalAttrs (lib.versionOlder old.version "51.1") {
              version = "51.1";
              src = previous.fetchurl {
                url = "mirror://gnome/sources/gnome-keyring/51/gnome-keyring-51.1.tar.xz";
                hash = "sha256-3+etxYdu8GcOfropB3mb27iHXOWLtCCOGlIWm9FqR8o=";
              };
            }
            // {
              patches = (old.patches or [ ]) ++ [
                ./patches/keyring-serialize-unlock-prompts.patch
                ./patches/keyring-close-prompt-after-login.patch
              ];
            }
          );

          gnome-online-accounts = previous.gnome-online-accounts.overrideAttrs (old: {
            patches = (old.patches or [ ]) ++ [ ./patches/goa-reconnect-keyring.patch ];
          });
        })
      ];
      services.gnome.evolution-data-server.enable = true;
    })
  ];
}
