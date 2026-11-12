{ pkgs, base }:
let
  inherit (pkgs) lib;
  enabled = base.eval.extendModules {
    modules = [ { mobile.phosh.automaticSuspend.enable = true; } ];
  };
  changedDelay = enabled.extendModules {
    modules = [ { mobile.phosh.automaticSuspend.batteryIdleTimeout = 600; } ];
  };
  maintenance = enabled.extendModules {
    modules = [ { mobile.maintenance.inhibitSuspend = true; } ];
  };
  powerSettings =
    configuration:
    lib.foldl' lib.recursiveUpdate { } (
      map (
        database: database.settings."org/gnome/settings-daemon/plugins/power" or { }
      ) configuration.config.programs.dconf.profiles.user.databases
    );
  settings = powerSettings enabled;
  automaticKeys = [
    "sleep-inactive-battery-type"
    "sleep-inactive-battery-timeout"
    "sleep-inactive-ac-type"
  ];
  unlocked = lib.all (
    database:
    (
      !database.lockAll
      ||
        lib.intersectLists automaticKeys (
          builtins.attrNames (database.settings."org/gnome/settings-daemon/plugins/power" or { })
        ) == [ ]
    )
    &&
      lib.intersectLists (map (
        key: "/org/gnome/settings-daemon/plugins/power/${key}"
      ) automaticKeys) database.locks == [ ]
  ) enabled.config.programs.dconf.profiles.user.databases;
  renderedProfiles =
    map
      (
        configuration:
        map (
          package: builtins.unsafeDiscardStringContext package.drvPath
        ) configuration.config.programs.dconf.packages
      )
      [
        enabled
        changedDelay
      ];
in
{
  automatic-suspend-contract =
    # Force the actual phone-pinned renderer, without realizing ARM packages.
    assert builtins.deepSeq renderedProfiles true;
    assert !base.config.mobile.phosh.automaticSuspend.enable;
    assert !(powerSettings base ? sleep-inactive-battery-type);
    assert settings.sleep-inactive-battery-type == "suspend";
    assert settings.sleep-inactive-battery-timeout.type == "i";
    assert settings.sleep-inactive-battery-timeout.value == 300;
    assert settings.sleep-inactive-ac-type == "nothing";
    assert !(settings ? sleep-inactive-ac-timeout);
    assert (powerSettings changedDelay).sleep-inactive-battery-timeout.value == 600;
    assert unlocked;
    assert lib.any (
      assertion:
      !assertion.assertion
      &&
        assertion.message
        == "Automatic suspend requires the remote-maintenance sleep blocker to be disabled explicitly."
    ) maintenance.config.assertions;
    assert
      enabled.config.services.xserver.desktopManager.phosh.package.drvPath
      == base.config.services.xserver.desktopManager.phosh.package.drvPath;
    assert
      enabled.config.mobile.boot.stage-1.kernel.package.drvPath
      == base.config.mobile.boot.stage-1.kernel.package.drvPath;
    pkgs.writeText "automatic-suspend-contract.json" (
      builtins.toJSON {
        defaults = builtins.mapAttrs (
          _: value: if lib.gvariant.isGVariant value then toString value else value
        ) settings;
        controlsUnlocked = unlocked;
        customDelay = (powerSettings changedDelay).sleep-inactive-battery-timeout.value;
        inherit renderedProfiles;
        kernelAndDesktopUnchanged = true;
      }
    );
}
