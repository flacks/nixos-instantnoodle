{
  runCommand,
  writeShellScriptBin,
  mruby,
  mobile-nixos,
  coreutils,
  mobileSource,
}:
let
  bytecode =
    runCommand "mobile-standalone-recovery-test-bytecode"
      {
        nativeBuildInputs = [ mruby ];
      }
      ''
        mkdir -p $out
        cat ${./prelude.rb} \
          ${mobileSource}/boot/init/tasks/mount.rb \
          ${mobileSource}/boot/init/lib/mounting.rb \
          ${mobileSource}/boot/init/tasks/switch_root.rb \
          ${./test.rb} > test.rb
        mrbc -g -o $out/test.mrb test.rb
      '';
in
writeShellScriptBin "mobile-standalone-recovery-test" ''
  set -eu
  test "$#" = 0 || exit 2
  ulimit -c 0
  exec ${coreutils}/bin/timeout --kill-after=2 20 \
    ${mobile-nixos.stage-1.script-loader}/bin/loader ${bytecode}/test.mrb
''
