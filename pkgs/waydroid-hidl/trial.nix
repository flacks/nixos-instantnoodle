# Only for a temporary container service override. Use the installed phone's
# exact Waydroid package so its hooks, cameras and session handling stay intact.
{
  waydroid,
  hidl,
  python3,
}:
waydroid.overrideAttrs (old: {
  postPatch = (old.postPatch or "") + ''
    patch --fuzz=0 -p1 < ${./trial.patch}
    substituteInPlace tools/helpers/lxc.py \
      --replace-fail '@trialLibrary@' '${hidl}/lib64/libhidlbase.so'
    ${python3}/bin/python3 ${./test-trial.py} tools/helpers/lxc.py '${hidl}/lib64/libhidlbase.so'
  '';
})
