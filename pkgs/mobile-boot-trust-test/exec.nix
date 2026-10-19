{
  runCommandCC,
  runCommand,
  closureInfo,
  dash,
  busybox,
  mobile-nixos,
  mkExtraUtils,
  mruby,
  mobileSource,
}:
let
  proof = runCommandCC "mobile-exec-proof" { } ''
    mkdir -p $out/bin
    $CC -std=c11 -O2 -Wall -Wextra -Werror ${./exec-proof.c} -o $out/bin/exec-proof
    $STRIP $out/bin/exec-proof
  '';
  closure = closureInfo {
    rootPaths = [
      dash
      proof
    ];
  };
  runtime = mkExtraUtils {
    name = "mobile-exec-fixture";
    packages = [
      busybox
      mobile-nixos.stage-1.script-loader
      proof
    ];
  };
  child = runCommand "mobile-exec-fixture-child" { nativeBuildInputs = [ mruby ]; } ''
    mkdir -p $out
    cat ${./stage1-prelude.rb} \
      ${mobileSource}/boot/lib/00-monkey_patches/file.rb \
      ${mobileSource}/boot/init/tasks/switch_root.rb \
      ${./selection.rb} ${./exec-child.rb} > $out/child.rb
    mrbc -g -o $out/child.mrb $out/child.rb
  '';
in
{
  inherit
    proof
    closure
    runtime
    child
    ;
  spec = builtins.toJSON {
    closure = "${closure}/store-paths";
    shell = "${dash}/bin/dash";
    proof = "${proof}/bin/exec-proof";
  };
}
