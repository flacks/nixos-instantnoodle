{
  lib,
  writeShellScriptBin,
  python3,
  cryptsetup,
  lvm2,
  util-linux,
  squashfsTools,
}:

writeShellScriptBin "mobile-verity-ram-test" ''
  export PATH=${
    lib.makeBinPath [
      cryptsetup
      lvm2
      util-linux
      squashfsTools
    ]
  }
  export LC_ALL=C
  exec ${python3}/bin/python3 ${./test.py} "$@"
''
