{
  power-profiles-daemon,
  cpuSaverPercent ? 65,
  gpuSaverPercent ? 70,
}:

power-profiles-daemon.overrideAttrs (old: {
  # Restoring only ActiveProfile leaves the hold-release fallback at Balanced.
  patches = (old.patches or [ ]) ++ [ ./restore-selected-profile.patch ];
  postPatch = (old.postPatch or "") + ''
    cp ${./ppd-driver-oneplus8.c} src/ppd-driver-oneplus8.c
    cp ${./ppd-driver-oneplus8.h} src/ppd-driver-oneplus8.h
    substituteInPlace src/ppd-driver-oneplus8.c \
      --replace-fail '@cpuSaverPercent@' '${toString cpuSaverPercent}' \
      --replace-fail '@gpuSaverPercent@' '${toString gpuSaverPercent}'
    substituteInPlace src/meson.build \
      --replace-fail "  'ppd-driver-fake.c'," "  'ppd-driver-fake.c', 'ppd-driver-oneplus8.c',"
    substituteInPlace src/power-profiles-daemon.c \
      --replace-fail '#include "ppd-driver-fake.h"' '#include "ppd-driver-fake.h"
    #include "ppd-driver-oneplus8.h"' \
      --replace-fail '  ppd_driver_fake_get_type,' '  ppd_driver_fake_get_type,
      ppd_driver_oneplus8_get_type,'
  '';
})
