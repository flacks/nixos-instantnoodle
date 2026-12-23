# Pin the launcher to the operator's installed Waydroid variant. Host tools
# produce the Android executable, the launcher itself runs on aarch64-linux.
{
  waydroid,
  hostPkgs,
  python3,
}:
let
  compositor = import ./guarded.nix { pkgs = hostPkgs; };
in
waydroid.overrideAttrs (old: {
  postPatch = (old.postPatch or "") + ''
    patch --fuzz=0 -p1 < ${./trial.patch}
    substituteInPlace tools/helpers/lxc.py \
      --replace-fail '@trialCompositor@' '${compositor}/bin/surfaceflinger'
    ${python3}/bin/python3 ${./test-trial.py} tools/helpers/lxc.py '${compositor}/bin/surfaceflinger'
  '';
})
