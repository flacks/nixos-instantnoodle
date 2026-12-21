{
  callPackage,
  modemmanager,
  python3,
}:

let
  libqmi = callPackage ../libqmi-gnss { };
in
(modemmanager.override { inherit libqmi; }).overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [
    ./loc-application-registration.patch
    ./location-setup-serialization.patch
    ./loc-session-policy.patch
    ./loc-assistance-transfer.patch
    ./loc-policy-lease.patch
    ./loc-policy-recovery.patch
    ./loc-policy-after-exit.patch
    ./voice-local-ringback.patch
    ./voice-hold.patch
  ];
  postPatch = (old.postPatch or "") + ''
    cp ${./mm-gnss-restore.c} src/mm-gnss-restore.c
    cp ${./mm-loc-engine-lock.c} src/mm-loc-engine-lock.c
    cp ${./mm-loc-engine-lock.h} src/mm-loc-engine-lock.h
    cp ${./mm-loc-policy-restore.c} src/mm-loc-policy-restore.c
    cp ${./mm-loc-policy-restore.h} src/mm-loc-policy-restore.h
    cp ${./mm-loc-policy-lease.c} src/mm-loc-policy-lease.c
    cp ${./mm-loc-policy-lease.h} src/mm-loc-policy-lease.h
  '';
  postInstallCheck = (old.postInstallCheck or "") + ''
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-local-ringback.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-voice-hold.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-gnss-sequence.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-location-serialization.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-loc-lock.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-loc-policy.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-loc-recovery.py} "$NIX_BUILD_TOP/$sourceRoot" ${../../system/mobile/tests/modemmanager-loc-policy.py}
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-loc-recovery-port.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-loc-initialization.py} "$NIX_BUILD_TOP/$sourceRoot" ${../../system/mobile/tests/modemmanager-loc-policy.py}
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-loc-teardown.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-loc-public-state.py} "$NIX_BUILD_TOP/$sourceRoot" ${../../system/mobile/tests/modemmanager-loc-policy.py}
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-loc-assistance.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-loc-restore.py} "$NIX_BUILD_TOP/$sourceRoot" ${../../system/mobile/tests/modemmanager-loc-policy.py}
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-gnss-restore-helper.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/modemmanager-loc-lease.py} "$NIX_BUILD_TOP/$sourceRoot/src"
  '';
})
