#!/usr/bin/env python3
"""Evaluate GNSS opt-in through both real phone configurations; build no kernel."""
import configparser

from operator_flake import evaluate, parser_for

parser = parser_for(__doc__)
parser.add_argument("--legacy", required=True, metavar="CONFIG", help="Baseline output with GNSS disabled")
parser.add_argument("phones", nargs=2, metavar="CONFIG", help="Two phone outputs with GNSS enabled")
args = parser.parse_args()

expression = r'''system: let
  inspect = c: {
    enabled = c.mobile.oneplus8.gnss.enable;
    geoclue = c.services.geoclue2.enable;
    mm = c.networking.modemmanager.package.outPath;
    patches = map builtins.baseNameOf c.networking.modemmanager.package.patches;
    killMode = c.systemd.services.ModemManager.serviceConfig.KillMode;
    stateDirectory = c.systemd.services.ModemManager.serviceConfig.StateDirectory or null;
    stopPost = c.systemd.services.ModemManager.serviceConfig.ExecStopPost or [];
    stopTimeout = c.systemd.services.ModemManager.serviceConfig.TimeoutStopSec or null;
    coreLimit = c.systemd.services.ModemManager.serviceConfig.LimitCORE or null;
    stateDirectoryMode = c.systemd.services.ModemManager.serviceConfig.StateDirectoryMode or null;
    config = if c.services.geoclue2.enable then c.environment.etc."geoclue/geoclue.conf".text else null;
    demo = c.services.geoclue2.enableDemoAgent;
    package = c.services.geoclue2.package.outPath;
    dbusPackages = map (p: p.outPath) c.services.dbus.packages;
    systemdPackages = map (p: p.outPath) c.systemd.packages;
    service = if c.services.geoclue2.enable then c.systemd.services.geoclue.serviceConfig else {};
    user = if c.services.geoclue2.enable then c.users.users.geoclue.isSystemUser else false;
    demoUnit = builtins.hasAttr "geoclue-agent" c.systemd.user.services;
  };
  disabled = system.extendModules { modules = [ ({ lib, ... }: {
    mobile.oneplus8.gnss.enable = lib.mkForce false;
  }) ]; };
  # Exercise satellite-only policy even when the operator enables Wi-Fi positioning.
  enabled = system.extendModules { modules = [ ({ lib, ... }: {
    mobile.oneplus8.gnss.enable = true;
    mobile.oneplus8.gnss.wifiPositioning = lib.mkForce false;
  }) ]; };
in {
  deployed = system.config.mobile.oneplus8.gnss.enable;
  baseline = inspect disabled.config;
  candidate = inspect enabled.config;
}'''

results = {}
for host in args.phones:
    result = evaluate(args, host, expression, system=True)
    assert result.pop("deployed")
    baseline, candidate = result["baseline"], result["candidate"]
    assert not baseline["enabled"] and not baseline["geoclue"]
    assert candidate["enabled"] and candidate["geoclue"]
    assert candidate["mm"] != baseline["mm"]
    assert set(baseline["patches"]) <= set(candidate["patches"])
    assert {"loc-application-registration.patch", "location-setup-serialization.patch",
            "loc-session-policy.patch", "loc-assistance-transfer.patch"} <= set(candidate["patches"])
    assert baseline["killMode"] == candidate["killMode"] == "mixed"
    assert baseline["stateDirectory"] is None
    assert candidate["stateDirectory"] == "ModemManager/gnss"
    assert candidate["stateDirectoryMode"] == "0700"
    assert baseline["stopPost"] == []
    assert candidate["stopPost"] == [candidate["mm"] + "/lib/ModemManager/mm-gnss-restore"]
    assert candidate["stopTimeout"] == 75 and candidate["coreLimit"] == 0
    assert candidate["package"] in candidate["dbusPackages"]
    assert candidate["package"] in candidate["systemdPackages"]
    assert candidate["user"] and not candidate["demo"] and not candidate["demoUnit"]
    assert candidate["service"]["PrivateNetwork"]
    assert candidate["service"]["LimitCORE"] == 0
    config = configparser.ConfigParser()
    config.read_string(candidate["config"])
    assert config["agent"]["whitelist"] == "sm.puri.Phosh"
    assert config.getboolean("modem-gps", "enable")
    for section in ("network-nmea", "3g", "cdma", "wifi", "static-source"):
        assert not config.getboolean(section, "enable")
    # The Waydroid bridge enforces Android app permissions. All other user
    # applications must reach the desktop agent.
    bridge = "org.mobilelinux.waydroid-location"
    assert config.getboolean(bridge, "allowed") and config.getboolean(bridge, "system")
    assert set(config.sections()) == {
        "agent", "modem-gps", "network-nmea", "3g", "cdma", "wifi", "static-source", bridge}
    # The phones have other, intentionally different D-Bus/systemd packages.
    # Their GeoClue membership was verified above; compare only GNSS settings.
    for config_result in result.values():
        del config_result["dbusPackages"], config_result["systemdPackages"]
    results[host] = result

first, second = args.phones
assert first != second and results[first] == results[second], "Shared GNSS configuration drifted"
# A legacy configuration can use a different Nixpkgs revision. Compare
# its package to its own GNSS-disabled evaluation and check the device patches.
legacy = evaluate(args, args.legacy, r'''system: let
  inspect = c: {
    enabled = c.mobile.oneplus8.gnss.enable;
    mm = c.networking.modemmanager.package.outPath;
    patches = map builtins.baseNameOf c.networking.modemmanager.package.patches;
  };
  disabled = (system.extendModules or system.eval.extendModules) { modules = [
    ({ lib, ... }: { mobile.oneplus8.gnss.enable = lib.mkForce false; })
  ]; };
in { deployed = inspect system.config; baseline = inspect disabled.config; }''', system=True)
assert not legacy["deployed"]["enabled"] and legacy["deployed"] == legacy["baseline"]
device_patches = {p for p in results[first]["baseline"]["patches"] if p.startswith("modemmanager-")}
assert device_patches and device_patches <= set(legacy["deployed"]["patches"])
gnss_patches = set(results[first]["candidate"]["patches"]) - set(results[first]["baseline"]["patches"])
assert gnss_patches.isdisjoint(legacy["deployed"]["patches"])
print("PASS: both phones enable GNSS; shared opt-in and disabled baselines retain the expected package, agent and satellite-only policy")
