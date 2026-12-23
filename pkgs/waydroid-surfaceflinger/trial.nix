# Test both display callbacks and Java display policy in a single guest.
{
  waydroid,
  hostPkgs,
  python3,
}:
let
  compositor = "${import ./guarded.nix { pkgs = hostPkgs; }}/bin/surfaceflinger";
  framework = "${import ./display-modes/trial.nix { pkgs = hostPkgs; }}/framework/services.jar";
in
waydroid.overrideAttrs (old: {
  postPatch = (old.postPatch or "") + ''
    patch --fuzz=0 -p1 < ${./trial.patch}
    substituteInPlace tools/helpers/lxc.py \
      --replace-fail '@trialCompositor@' '${compositor}' \
      --replace-fail '@trialFramework@' '${framework}'
    ${python3}/bin/python3 ${./test-trial.py} tools/helpers/lxc.py '${compositor}' '${framework}'
  '';
})
