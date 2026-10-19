{ geoclue2, python3, withDemoAgent ? false }:

(geoclue2.override { inherit withDemoAgent; }).overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [
    ./native-consent.patch
    ./consent-timeout.patch
  ];
  postCheck = (old.postCheck or "") + ''
    ${python3}/bin/python ${../../system/mobile/tests/geoclue-native-consent.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/geoclue-client-start.py} "$NIX_BUILD_TOP/$sourceRoot"
  '';
  doCheck = true;
})
