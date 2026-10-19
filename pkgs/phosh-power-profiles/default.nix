{ package, python3 }:

package.overrideAttrs (old: {
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 ];
  postPatch = (old.postPatch or "") + ''
    python3 ${./prepare.py}
    cp ${./power-profile-quick-setting.c} plugins/power-profile-quick-setting/power-profile-quick-setting.c
    cp ${./power-profile-quick-setting.h} plugins/power-profile-quick-setting/power-profile-quick-setting.h
    cp ${./qs.ui} plugins/power-profile-quick-setting/qs.ui
  '';
})
