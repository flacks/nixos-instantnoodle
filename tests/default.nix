{ inputs, self }:
let
  pkgs = import inputs.nixpkgs { system = "x86_64-linux"; };
  base = self.lib.mkBase {
    hostName = "phone";
    modules = [
      ({ pkgs, ... }: {
        networking.hostName = "phone";
        mobile.oneplus8.rootfs = {
          label = "PHONE_TEST";
          partitionID = "00000000-0000-4000-8000-000000000000";
        };
        # Evaluation fixtures only; these packages contain no firmware.
        mobile.oneplus8.firmware = {
          modem = pkgs.emptyDirectory;
          runtime = pkgs.emptyDirectory;
          sensors = pkgs.emptyDirectory;
        };
      })
    ];
  };
  alternativeUser = self.lib.mkBase {
    hostName = "operator-test";
    modules = [
      ({ pkgs, ... }: {
        mobile.oneplus8.rootfs = {
          label = "PHONE_TEST";
          partitionID = "00000000-0000-4000-8000-000000000000";
        };
        mobile.oneplus8.firmware = {
          modem = pkgs.emptyDirectory;
          runtime = pkgs.emptyDirectory;
          sensors = pkgs.emptyDirectory;
        };
        mobile.oneplus8.operator.user = "owner";
        users.users.owner.uid = 1001;
        mobile.oneplus8.voiceRuntime.enable = true;
      })
    ];
  };
  c = base.config;
  contract = {
    hostname = c.networking.hostName;
    user = c.services.xserver.desktopManager.phosh.user;
    system = base.pkgs.stdenv.hostPlatform.system;
    dailyApps = c.mobile.oneplus8.apps.daily.enable;
    android = c.mobile.androidApps.enable;
    modemResumeTrial = c.mobile.development.sdx55ResumeWakeVote;
    bluetoothResumeTrial = c.mobile.development.geniSerialSuspendIrqGuard;
    password = c.users.users.mobile.initialPassword;
    keys = c.users.users.mobile.openssh.authorizedKeys.keys;
    phoshRestartsOnSwitch = c.systemd.services.phosh.restartIfChanged;
    declaredCellularIntent =
      c.services.xserver.desktopManager.phosh.package.passthru.features.declaredCellularIntent or false;
    kernel = builtins.unsafeDiscardStringContext c.mobile.boot.stage-1.kernel.package.drvPath;
  };
in
{
  firmware-import =
    let
      ownerTools = inputs.mobile-nixos-oneplus8 + "/support/oneplus-instantnoodle";
      runtime = builtins.fromJSON (builtins.readFile (ownerTools + "/stock-modem-runtime.json"));
      catalogue = builtins.fromJSON (builtins.readFile ../firmware/catalogue.json);
      exported = builtins.mapAttrs (_: file: {
        size = file.bytes;
        inherit (file) sha256;
      }) runtime.files;
    in
    assert pkgs.lib.assertMsg (exported == catalogue.groups.runtime.files)
      "The pinned modem runtime exporter and firmware catalogue disagree on names, sizes or hashes";
    pkgs.runCommand "instantnoodle-firmware-import-tests"
      {
        nativeBuildInputs = [
          pkgs.python3
          pkgs.mtools
        ];
      }
      ''
        python3 -B ${../firmware}/test_bundle.py
        touch "$out"
      '';
  early-boot-console =
    let
      inherit (pkgs.lib) hasInfix hasPrefix splitString;
      stage = config: config.mobile.boot.stage-1.earlyInitScripts;
      extend = module: (base.eval.extendModules { modules = [ module ]; }).config;
      kernelLevels = config: builtins.filter (hasPrefix "loglevel=") config.boot.kernelParams;
      before = "stage1_notice 'Starting the initramfs'";
      after = "stage1_notice 'Boot logging ready; starting device discovery'";
      aroundLogger = splitString "bootlogd &" (stage c);
      quieter = extend { boot.consoleLogLevel = 4; };
      silent = extend { mobile.beautification.silentBoot = true; };
      withoutLogger = extend { mobile.boot.stage-1.bootlog.enable = false; };
    in
    assert kernelLevels c == [ "loglevel=7" ];
    assert builtins.length aroundLogger == 2;
    assert hasInfix before (builtins.head aroundLogger);
    assert hasInfix after (builtins.elemAt aroundLogger 1);
    assert kernelLevels quieter == [ "loglevel=4" ];
    assert !(hasInfix "stage1_notice" (stage quieter));
    assert !(hasInfix "stage1_notice" (stage silent));
    assert hasInfix before (stage withoutLogger) && !(hasInfix after (stage withoutLogger));
    pkgs.writeText "oneplus8-early-boot-console" "pass\n";
  alert-slider =
    let
      slider = ../pkgs/oneplus8-alert-slider;
      module = import slider {
        inherit (pkgs) lib;
        kernel = c.mobile.boot.stage-1.kernel.package;
        qcomteeProbe = "base-kernel-probe";
      };
    in
    assert pkgs.lib.hasInfix "base-kernel-probe/share/qcomtee-probe/Module.symvers" module.postBuild;
    pkgs.runCommand "oneplus8-alert-slider-test" { nativeBuildInputs = [ pkgs.stdenv.cc ]; } ''
      cc -std=c11 -O2 -Wall -Wextra -Werror -UNDEBUG ${slider}/test_core.c -o test-slider
      ./test-slider
      touch "$out"
    '';
  nfc-preflight =
    pkgs.runCommand "oneplus8-nfc-preflight"
      {
        nativeBuildInputs = [
          pkgs.python3
          pkgs.dtc
          pkgs.gawk
          pkgs.stdenv.cc
        ];
        PYTHONPATH = ../pkgs/oneplus8-input-discovery;
      }
      ''
        python3 -B ${../pkgs/oneplus8-nfc}/test_pm8150.py
        python3 -B ${../pkgs/oneplus8-nfc}/test_pins.py
        python3 -B ${../pkgs/oneplus8-nfc}/test_window.py
        python3 -B ${../pkgs/oneplus8-nfc}/test_usb_rail.py
        python3 -B ${../pkgs/oneplus8-nfc}/test_preflight.py
        python3 -B ${../pkgs/oneplus8-nfc}/test_startup.py
        python3 -B ${../pkgs/oneplus8-nfc}/test_stock_overlay.py
        python3 -B ${../pkgs/oneplus8-nfc}/test_stock_tree.py
        python3 -B ${../pkgs/oneplus8-nfc}/test_stock_clock.py
        python3 -B ${../pkgs/oneplus8-nfc}/transport/test.py
        python3 -B ${../pkgs/oneplus8-nfc}/clock/test.py
        python3 -B ${../pkgs/oneplus8-nfc}/early/test.py
        cc -std=c11 -O2 -Wall -Wextra -Werror -UNDEBUG \
          ${../pkgs/oneplus8-nfc}/test_exchange.c -o test-exchange
        ./test-exchange
        for check in test_pmic test_owner test_board test_lifetime test_trigger; do
          cc -pthread -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -UNDEBUG \
            ${../pkgs/oneplus8-nfc}/release/"$check.c" -o "$check"
          ./"$check"
        done
        touch "$out"
      '';
  camera-flat-field =
    pkgs.runCommand "oneplus8-camera-flat-field" { nativeBuildInputs = [ pkgs.python3 ]; }
      ''
        python3 -B ${../pkgs/oneplus8-camera-quality}/test_flat_field.py
        touch "$out"
      '';
  haptic-alerts =
    let
      phone =
        mode:
        (base.eval.extendModules {
          modules = [
            {
              mobile.oneplus8.haptics = {
                enable = true;
              }
              // mode;
            }
          ];
        }).config;
      normal = phone { };
      stronger = phone { strongerAlerts = true; };
      full = phone { fullRange = true; };
      feedback = import ../system/mobile/oneplus8/full-range-feedback.nix { inherit (pkgs) lib; };
      patterns = (builtins.head feedback.profiles).feedbacks;
      events = map (f: f.event-name) patterns;
      hasRule = cfg: pkgs.lib.hasInfix ''ENV{ONEPLUS8_ALERT_GAIN}="1"'' cfg.services.udev.extraRules;
      service = cfg: cfg.programs.feedbackd.package;
    in
    assert !c.mobile.oneplus8.haptics.strongerAlerts && !c.mobile.oneplus8.haptics.fullRange;
    assert !hasRule full && service full != service stronger && service full != service normal;
    assert builtins.elem (service full) full.services.dbus.packages;
    assert normal.system.build.oneplus8HapticsModule == full.system.build.oneplus8HapticsModule;
    assert normal.system.build.oneplus8FeedbackTheme != full.system.build.oneplus8FeedbackTheme;
    assert builtins.length (pkgs.lib.unique events) == builtins.length patterns;
    assert builtins.all (event: builtins.elem event events) [
      "button-pressed"
      "key-pressed"
      "fingerprint-success"
      "fingerprint-rejected"
      "phone-incoming-call"
      "message-new-sms"
    ];
    assert builtins.all (
      p:
      p.type == "VibraPattern"
      && builtins.length p.durations == builtins.length p.magnitudes
      && builtins.all (v: v) (
        pkgs.lib.imap0 (
          i: ms:
          ms > 0
          && (
            if pkgs.lib.mod i 2 == 0 then
              (ms <= 250 && builtins.elemAt p.magnitudes i == 1.0)
            else
              builtins.elemAt p.magnitudes i == 0.0
          )
        ) p.durations
      )
    ) patterns;
    assert !hasRule normal && hasRule stronger;
    assert service normal != service stronger;
    assert builtins.elem (service stronger) stronger.services.dbus.packages;
    assert normal.system.build.oneplus8HapticsModule == stronger.system.build.oneplus8HapticsModule;
    pkgs.runCommand "oneplus8-haptic-alerts" { nativeBuildInputs = [ pkgs.stdenv.cc ]; } ''
      cc -std=c11 -Wall -Wextra -Werror -I${../pkgs/feedbackd-instantnoodle} \
        ${../pkgs/feedbackd-instantnoodle/test-alert.c} -o check-alert
      ./check-alert
      cc -std=c11 -Wall -Wextra -Werror -I${../pkgs/aw8697-haptics} \
        ${../pkgs/aw8697-haptics/test_core.c} -o check-drive
      ./check-drive
      touch "$out"
    '';
  module-contract =
    assert contract.user == "mobile";
    assert contract.system == "aarch64-linux";
    assert !contract.dailyApps && !contract.android;
    assert contract.modemResumeTrial && contract.bluetoothResumeTrial;
    assert contract.password == null && contract.keys == [ ];
    assert !contract.phoshRestartsOnSwitch;
    assert contract.declaredCellularIntent;
    pkgs.writeText "instantnoodle-module-contract.json" (builtins.toJSON contract);
  waydroid-back-rotation = import ../pkgs/waydroid-back-rotation/check.nix { inherit pkgs; };
  waydroid-display-modes = import ../pkgs/waydroid-surfaceflinger/display-modes/check.nix {
    inherit pkgs;
  };
  waydroid-location =
    pkgs.runCommand "waydroid-location-check" { nativeBuildInputs = [ pkgs.python3 ]; }
      ''
        mkdir -p mobile/tests
        cp ${../system/mobile/waydroid-location.py} mobile/waydroid-location.py
        cp ${../system/mobile/tests/waydroid-location.py} mobile/tests/waydroid-location.py
        python3 -IBS mobile/tests/waydroid-location.py
        touch "$out"
      '';
  waydroid-surfaceflinger-vsync = import ../pkgs/waydroid-surfaceflinger/check.nix { inherit pkgs; };
  # Exercise the daemon's own UMockdev and D-Bus tests on the host.
  upower-charge-state =
    assert builtins.elem ../pkgs/upower-instantnoodle/charge-state.patch c.services.upower.package.patches;
    assert c.services.upower.package.drvPath != base.pkgs.upower.drvPath;
    pkgs.callPackage ../pkgs/upower-instantnoodle { };
  phosh-battery =
    let
      phosh = c.services.xserver.desktopManager.phosh.package;
      flow = ../system/mobile/oneplus8/patches/phosh-battery-flow.patch;
    in
    assert builtins.elem flow phosh.patches;
    pkgs.runCommand "phosh-battery"
      {
        nativeBuildInputs = [
          pkgs.pkg-config
          pkgs.stdenv.cc
        ];
        buildInputs = [ pkgs.upower ];
      }
      ''
        tar -xf ${phosh.src} --strip-components=1
        patch -p1 --fuzz=0 < ${flow}
        touch src/phosh-config.h
        ulimit -c 0
        $CC -Isrc -Wall -Werror ${../system/mobile/tests/phosh-battery.c} src/manager.c \
          $(pkg-config --cflags --libs upower-glib) -lm -o check-battery
        G_DEBUG=fatal-warnings ./check-battery
        touch "$out"
      '';
  phosh-home-bar = import ../system/mobile/tests/phosh-home-bar.nix { inherit inputs pkgs; };
  phosh-waydroid-notification =
    let
      phosh = pkgs.callPackage ../pkgs/phosh-mobile-minimal {
        gnome-shell-schemas = pkgs.gnome-shell;
        gnome-control-center-schemas = pkgs.gnome-control-center;
      };
    in
    pkgs.runCommand "phosh-waydroid-notification"
      { nativeBuildInputs = [ pkgs.stdenv.cc pkgs.python3 pkgs.patch pkgs.xz ]; }
      ''
        tar -xf ${phosh.src} --strip-components=1
        patch -p1 --fuzz=0 < ${../system/mobile/patches/phosh-waydroid-notification.patch}
        python3 -B ${../system/mobile/tests/phosh-waydroid-notification.py} .
        touch "$out"
      '';
  phosh-keyboard-visibility = import ../system/mobile/tests/phosh-keyboard-visibility.nix {
    inherit inputs pkgs;
  };
  phosh-playback-contract =
    let
      phosh = c.services.xserver.desktopManager.phosh.package;
      # Inspect the evaluated ARM build hooks without realizing an ARM closure
      # as a dependency of this x86 contract check.
      hooks = pkgs.writeText "phosh-playback-hooks.json" (
        builtins.toJSON (
          builtins.mapAttrs (_: builtins.unsafeDiscardStringContext) {
            postPatch = phosh.postPatch or "";
            postBuild = phosh.postBuild or "";
            system = phosh.system;
          }
        )
      );
    in
    pkgs.runCommand "instantnoodle-phosh-playback-contract" { nativeBuildInputs = [ pkgs.python3 ]; } ''
      python3 -B ${../pkgs/phosh-playback-suspend/test-build-contract.py} ${hooks}
      touch "$out"
    '';
  operator-session =
    let
      notification = alternativeUser.config.systemd.services.oneplus8-voice-unavailable.serviceConfig;
    in
    assert alternativeUser.config.services.xserver.desktopManager.phosh.user == "owner";
    assert notification.User == "owner";
    assert builtins.match ".*id -u.*" notification.ExecStart.text != null;
    assert builtins.match ".*run/user/1000.*" notification.ExecStart.text == null;
    pkgs.writeText "instantnoodle-operator-session.json" (
      builtins.toJSON {
        user = notification.User;
        uid = alternativeUser.config.users.users.owner.uid;
        runtimeUid = builtins.match ".*id -u.*" notification.ExecStart.text != null;
      }
    );
  source-boundaries =
    pkgs.runCommand "instantnoodle-source-boundaries"
      {
        nativeBuildInputs = [ pkgs.python3 ];
      }
      ''
        python3 ${./source-boundaries.py} ${../.}
        touch "$out"
      '';
}
// import ./diagnostics.nix { inherit pkgs; }
// import ./root-workers.nix { inherit pkgs self; }
// import ./storage-tools.nix { inherit pkgs self; }
// import ./operational-units.nix { inherit pkgs base self; }
// import ./operational-kernel-policy.nix { inherit pkgs inputs; }
// import ./operational-switch-check.nix { inherit pkgs; }
// import ./automatic-suspend.nix { inherit pkgs base; }
// import ./wake-timers.nix { inherit pkgs base; }
// import ./charging-hardware.nix { inherit pkgs base; }
// import ./charging-policy.nix { inherit pkgs base; }
// import ./charging-taper.nix { inherit pkgs base inputs; }
