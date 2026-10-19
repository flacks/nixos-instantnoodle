{
  lib,
  stdenv,
  runCommand,
  runCommandCC,
  closureInfo,
  python3,
  squashfsTools,
  cryptsetup,
  nixpkgsSource,
  checkReversePath,
}:
let
  guest = import "${nixpkgsSource}/nixos/lib/eval-config.nix" {
    system = stdenv.hostPlatform.system;
    modules = [
      ./guest.nix
      ({ lib, pkgs, ... }: {
        boot.kernel.enable = false;
        boot.initrd.enable = false;
        # This diagnostic uses the already loaded phone kernel and modules.
        boot.modprobeConfig.enable = false;
        # The external kernel may omit rpfilter (as on the OnePlus 8).
        # Keep the firewall enabled and inherit the supplying system's policy.
        networking.firewall.checkReversePath = checkReversePath;
        boot.postBootCommands = ''
          ${pkgs.procps}/bin/pkill -x adbd || true
        '';
        systemd.services.mobile-root-proof = {
          # Do not hold multi-user.target open while inspecting its failures.
          # A timer starts the proof after the initial startup transaction.
          wantedBy = lib.mkForce [ ];
          after = [ "multi-user.target" ];
          serviceConfig = {
            ExecStart = lib.mkForce "${pkgs.python3}/bin/python3 -I ${./physical-proof.py} ${./proof.py} ${pkgs.systemd}/bin/systemctl ${pkgs.systemd}/bin/journalctl";
            ExecStopPost = lib.mkForce "${pkgs.systemd}/bin/systemctl --no-block reboot";
            TimeoutStartSec = 45;
            # A oneshot observer keeps its own startup job pending and makes
            # is-system-running report "starting". Finish that job at exec.
            Type = lib.mkForce "exec";
            RuntimeMaxSec = 45;
          };
        };
        systemd.timers.mobile-root-proof = {
          wantedBy = [ "timers.target" ];
          timerConfig.OnActiveSec = "3s";
        };
        # Return even if an unrelated stage-2 unit prevents the proof starting.
        systemd.timers.mobile-root-return = {
          wantedBy = [ "timers.target" ];
          # The USB gate can wait for several minutes before stage 2 starts.
          timerConfig.OnActiveSec = "90s";
        };
        systemd.services.mobile-root-return.serviceConfig = {
          Type = "oneshot";
          ExecStart = "${pkgs.systemd}/bin/systemctl --no-block reboot";
        };
      })
    ];
  };
  generation = guest.config.system.build.toplevel;
  closure = closureInfo { rootPaths = [ generation ]; };
  image =
    runCommand "mobile-physical-root-fixture-image"
      {
        nativeBuildInputs = [
          python3
          squashfsTools
          cryptsetup
        ];
        fixtureSystem = generation;
        inherit closure;
      }
      ''
        python3 -I ${./build.py} "$out"
      '';
  cleanSwitchRoot = runCommandCC "mobile-physical-switch-root" { } ''
    mkdir -p $out/bin
    $CC -std=c11 -O2 -Wall -Wextra -Werror ${./physical-switch-root.c} -o $out/bin/switch_root
  '';
in
assert !guest.config.boot.kernel.enable && !guest.config.boot.initrd.enable;
assert !guest.config.boot.isContainer;
{
  inherit
    image
    generation
    closure
    cleanSwitchRoot
    ;
}
