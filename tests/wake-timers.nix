{ pkgs, base }:
let
  fix = "5f2d15abf492f08feb7e72d5594503966d8481e5";
  phoneSystemd = base.config.systemd.package;
  untouched =
    version:
    let
      original = base.pkgs.systemd.overrideAttrs {
        inherit version;
        __intentionallyOverridingVersion = true;
      };
      evaluated = pkgs.lib.evalModules {
        specialArgs.pkgs = base.pkgs // {
          systemd = original;
        };
        modules = [
          ../system/mobile/systemd-wake-timers.nix
          ({ lib, ... }: {
            options.systemd.package = lib.mkOption {
              type = lib.types.package;
              default = original;
            };
          })
        ];
      };
    in
    evaluated.config.systemd.package.drvPath == original.drvPath;

in
{
  systemd-wake-timer-contract =
    assert (phoneSystemd.instantnoodleWakeTimerFix or null) == fix;
    assert untouched "260" && untouched "262";
    assert phoneSystemd.version == base.pkgs.systemd.version;
    assert phoneSystemd.drvPath != base.pkgs.systemd.drvPath;
    assert pkgs.lib.any (
      patch: builtins.baseNameOf (toString patch) == "retain-wake-deadline.patch"
    ) phoneSystemd.patches;
    pkgs.writeText "systemd-wake-timer-contract.json" (
      builtins.toJSON {
        upstream = fix;
        version = phoneSystemd.version;
        package = builtins.unsafeDiscardStringContext phoneSystemd.drvPath;
        preservesVersion = true;
      }
    );
}
