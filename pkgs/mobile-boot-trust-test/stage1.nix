{
  lib,
  runCommand,
  writeShellScriptBin,
  callPackage,
  mruby,
  ruby,
  python3,
  android-tools,
  openssl,
  cryptsetup,
  lvm2,
  util-linux,
  squashfsTools,
  coreutils,
  busybox,
  patchelf,
  writeText,
  mobileSource,
  executable ? false,
}:
let
  verifier = callPackage ./verifier.nix { };
  execSupport = callPackage ./exec.nix { inherit mobileSource; };
  execConfig = writeText "mobile-exec-fixture.json" (
    builtins.toJSON {
      runtime = execSupport.runtime;
      child = "${execSupport.child}/child.mrb";
      launcher = ./exec-launch.sh;
    }
  );
  fixtures =
    runCommand "mobile-stage1-public-fixtures"
      (
        {
          nativeBuildInputs = [
            python3
            android-tools
            openssl
            squashfsTools
            patchelf
          ];
        }
        // lib.optionalAttrs executable { execSpec = execSupport.spec; }
      )
      ''
        python3 ${./stage1-fixtures.py} "$out"
      '';
  applet =
    runCommand "mobile-stage1-trust-applet"
      {
        nativeBuildInputs = [ mruby ];
      }
      ''
        mkdir -p $out
        cat ${./stage1-prelude.rb} \
          ${mobileSource}/boot/lib/00-monkey_patches/file.rb \
          ${mobileSource}/boot/init/tasks/switch_root.rb \
          ${./selection.rb} ${./stage1-run.rb} > $out/fixture.rb
        ${lib.optionalString executable "cat ${./exec-run.rb} >> $out/fixture.rb"}
        mrbc -g -o $out/fixture.mrb $out/fixture.rb
      '';
  test = writeShellScriptBin "mobile-stage1-trust-test" ''
    test "$#" = 0 || exit 2
    export PATH=${
      lib.makeBinPath [
        verifier
        cryptsetup
        lvm2
        util-linux
        coreutils
        busybox
      ]
    }
    export LC_ALL=C
    export MOBILE_TRUST_FIXTURES=${fixtures}
    ${lib.optionalString executable "export MOBILE_TRUST_EXEC_CONFIG=${execConfig}"}
    exec ${util-linux}/bin/unshare --mount --propagation private \
      ${coreutils}/bin/timeout --kill-after=2 ${
        if executable then "45" else "20"
      } ${ruby}/bin/ruby -rjson ${applet}/fixture.rb
  '';
in
test.overrideAttrs (_: {
  passthru = {
    inherit
      fixtures
      applet
      verifier
      execSupport
      execConfig
      ;
  };
})
