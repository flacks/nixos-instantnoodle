#!/usr/bin/env python3
"""Check shared phone behavior and separate identities through Nix evaluation."""
from operator_flake import evaluate, parser_for

parser = parser_for(__doc__)
parser.add_argument("--builder", nargs=2, required=True, metavar=("CONFIG", "WRITABLE_ALIAS"),
                    help="Build-server phone output and its writable-root alias")
parser.add_argument("--handset", nargs=2, required=True, metavar=("CONFIG", "WRITABLE_ALIAS"),
                    help="Non-builder phone output and its writable-root alias")
args = parser.parse_args()

expression = '''c: {
  hostname = c.networking.hostName;
  root = c.mobile.oneplus8.rootfs;
  rootLabel = c.mobile.generatedFilesystems.rootfs.label;
  toplevel = c.system.build.toplevel.drvPath;
  persistent = !c.mobile.oneplus8.volatileState.enable && !c.mobile.oneplus8.networkRootfs.enable;
  workload = c.systemd.slices."${c.networking.hostName}-nix-workload".sliceConfig;
  ingress = map (name: c.systemd.services.${name}.serviceConfig.Slice) [ "adbd" "sshd" "nix-daemon" ];
  builder = c.module.build-server.enable or false;
  kernelMatchesModules = c.mobile.boot.stage-1.kernel.package.drvPath == c.boot.kernelPackages.kernel.drvPath;
  inherit (c.mobile.phosh) wakeScreenOnResume backgroundResumeIdleTimeout;
  modemPolicy = c.mobile.oneplus8.modemWake;
  modemHook = builtins.match ".*oneplus8-modem-wake-prepare.*" (c.systemd.units."systemd-suspend.service".text or "") != null;
  shared = {
    compiler = c.mobile.boot.stage-1.kernel.package.makeFlags;
    bluetooth = c.hardware.bluetooth.enable;
    bluetoothUnit = c.systemd.services.bluetooth.serviceConfig;
    bluetoothAddress = c.systemd.services.oneplus8-bluetooth-address.serviceConfig;
    bluetoothRequires = c.systemd.services.bluetooth.requires;
    bootBrightness = c.mobile.oneplus8.bootBrightnessPercent;
    bootBrightnessUnit = c.systemd.services.oneplus8-boot-brightness.serviceConfig;
    bootBrightnessOrder = {
      inherit (c.systemd.services.oneplus8-boot-brightness) before after wants wantedBy;
    };
    audio = c.systemd.services.oneplus8-audio-probe.serviceConfig;
    capture = c.services.pipewire.wireplumber.extraConfig;
    firmware = c.environment.etc."embedded-sdx55/firmware".source;
    profiles = c.networking.networkmanager.ensureProfiles.profiles;
    tailscale = c.module.services.tailscale.enable;
    limits = map (name: c.systemd.slices.${name}.sliceConfig) [ "user" "system" "machine" "capsule" ];
    dconf = map (d: { inherit (d) settings locks; }) c.programs.dconf.profiles.user.databases;
  };
}'''

results = {}
for host, writable_alias in (args.builder, args.handset):
    c = results[host] = evaluate(args, host, expression)
    assert c["kernelMatchesModules"], host
    assert c["persistent"] and not c["root"]["useSquashfs"]
    assert c["root"]["label"] == c["rootLabel"]
    assert c["ingress"] == [f"{c['hostname']}-nix-workload.slice"] * 3
    assert c["shared"]["bluetooth"] and c["shared"]["tailscale"]
    assert "oneplus8-bluetooth-address.service" in c["shared"]["bluetoothRequires"]
    assert any("ccache-links-wrapper" in flag for flag in c["shared"]["compiler"])
    # A dark-resume profile adds one dconf database. Check its two settings
    # against this phone's policy before comparing the common desktop defaults.
    common = []
    modem_settings = []
    resume_settings = []
    for db in c["shared"]["dconf"]:
        # The SDX55 preference and the display-on-resume preference are independent.
        if "mobi/phosh/modem-wake" in db["settings"]:
            modem_settings.append(db["settings"].pop("mobi/phosh/modem-wake"))
            assert not db["locks"], host
        power = db["settings"].get("org/gnome/settings-daemon/plugins/power", {})
        if "wake-screen-on-resume" in power:
            resume_settings.append((power.pop("wake-screen-on-resume"), power.pop("background-resume-idle-timeout")))
            if not power:
                del db["settings"]["org/gnome/settings-daemon/plugins/power"]
        if db["settings"] or db["locks"]:
            common.append(db)
    expected_resume = [] if c["wakeScreenOnResume"] else [(False, f"@u {c['backgroundResumeIdleTimeout']}")]
    assert resume_settings == expected_resume, host
    modem = c["modemPolicy"]
    assert c["modemHook"] == modem["enable"], host
    expected_modem = [{"wake-on-modem": modem["defaultEnabled"]}] if modem["enable"] else []
    assert modem_settings == expected_modem, host
    c["shared"]["dconf"] = common
    alias = evaluate(args, writable_alias, "c: c.system.build.toplevel.drvPath")
    assert c["toplevel"] == alias, f"{host}: canonical and compatibility outputs diverged"

a, b = results[args.builder[0]], results[args.handset[0]]
assert a["hostname"] != b["hostname"]
assert a["root"]["label"] != b["root"]["label"]
assert a["root"]["partitionID"] != b["root"]["partitionID"]
assert a["builder"] and not b["builder"]
assert a["workload"] == b["workload"]
assert a["shared"] == b["shared"], "Shared phone behavior drifted"
print("PASS: shared hardware, desktop, carrier, ccache and memory policy; distinct identities and roles")
