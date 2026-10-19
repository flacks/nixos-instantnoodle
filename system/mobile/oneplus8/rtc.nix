{ lib, pkgs, ... }:

{
  # The stock PMIC clock is a counter without Android's wall-clock offset.
  # Its first registration runs kernel hctosys. Register it before stage 2,
  # so systemd's saved clock floor cannot subsequently be reset to 1970.
  mobile.boot.stage-1.kernel.modules = lib.mkBefore [ "rtc-pm8xxx" ];
  mobile.boot.stage-1.tasks = [
    (pkgs.runCommand "oneplus8-rtc-task" { } ''
      mkdir -p $out
      cp ${./rtc.rb} $out/task.rb
    '')
  ];
}
