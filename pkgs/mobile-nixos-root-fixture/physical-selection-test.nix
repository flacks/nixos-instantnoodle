{
  runCommand,
  writeShellScriptBin,
  mruby,
  mobile-nixos,
  coreutils,
  mobileSource,
}:
let
  applet =
    runCommand "mobile-physical-selection-test-bytecode"
      {
        nativeBuildInputs = [ mruby ];
      }
      ''
        mkdir -p $out
        cat ${./physical-selection-prelude.rb} \
          ${mobileSource}/boot/init/tasks/switch_root.rb > test.rb
        substitute ${mobileSource}/boot/init/lib/progress.rb progress.rb \
          --replace-fail '"/run/mobile-nixos-init"' 'PROBE_DIRECTORY + "/ipc"'
        cat progress.rb ${mobileSource}/boot/init/tasks/splash.rb \
          ${../mobile-boot-trust-test/selection.rb} \
          ${../../system/mobile/physical-root-fixture.rb} \
          ${./physical-selection-test.rb} >> test.rb
        mrbc -g -o $out/test.mrb test.rb
      '';
in
writeShellScriptBin "mobile-physical-selection-test" ''
  set -eu
  test "$#" = 0 || exit 2
  export PATH=${coreutils}/bin
  ulimit -c 0
  probe_directory=$(mktemp -d /dev/shm/mobile-physical-selection-XXXXXXXX)
  trap 'rm -f "$probe_directory/ipc-messages" "$probe_directory/ipc-replies"; rmdir "$probe_directory"' EXIT
  timeout --kill-after=2 45 ${mobile-nixos.stage-1.script-loader}/bin/loader \
    ${applet}/test.mrb "$probe_directory" ${coreutils}/bin/sleep
''
