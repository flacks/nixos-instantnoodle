# Manual, unlocked development image. No installed-system mounts or key release.
{ pkgs, ... }:
{
  imports = [ ./standalone-recovery.nix ];
  mobile.boot.stage-1 = {
    bootConfig.standaloneCanary = true;
    tasks = [
      (pkgs.writeText "standalone-recovery-return.rb" ''
        class Tasks::StandaloneRecoveryReturn < SingletonTask
          def initialize()
            add_dependency(:Target, :Environment)
            add_dependency(:Mount, "/proc")
            add_dependency(:Mount, "/run")
            Tasks::SwitchRoot.instance.add_dependency(:Task, self)
          end

          def run()
            # Bound a lost USB session without relying on the installed root.
            System.spawn("/standalone-recovery-return")
          end
        end
      '')
    ];
    contents = [
      {
        object = pkgs.writeScript "standalone-recovery-return" ''
          #!/bin/sh
          sleep 240
          echo "Standalone recovery canary timeout: returning to normal boot" >/dev/kmsg
          sync
          reboot
          sleep 5
          echo b >/proc/sysrq-trigger
        '';
        symlink = "/standalone-recovery-return";
      }
    ];
  };
}
