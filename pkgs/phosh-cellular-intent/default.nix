{
  phosh,
  lib,
  python3,
}:
let
  tests = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./test.py
      ./test.c
    ];
  };
in
phosh.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [ ./cellular-intent.patch ];
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 ];
  postPatch = (old.postPatch or "") + ''
    HOST_CC="$CC" ${python3}/bin/python3 -B ${tests}/test.py .
  '';
  passthru = (old.passthru or { }) // {
    features = (old.passthru.features or { }) // {
      declaredCellularIntent = true;
    };
  };
})
