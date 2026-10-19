{
  lib,
  callPackage,
  writeShellScriptBin,
  python3,
  android-tools,
  openssl,
  cryptsetup,
  lvm2,
  util-linux,
  squashfsTools,
}:
let
  verifier = callPackage ./verifier.nix { };
in
writeShellScriptBin "mobile-boot-trust-kernel-test" ''
  test "$#" = 0 || exit 2
  export PATH=${
    lib.makeBinPath [
      android-tools
      openssl
      cryptsetup
      lvm2
      util-linux
      squashfsTools
    ]
  }
  export LC_ALL=C
  exec ${util-linux}/bin/unshare --mount --propagation private \
    ${python3}/bin/python3 ${./.}/test.py ${verifier}/bin/verify - \
    --kernel ${verifier}/bin/read-generation
''
