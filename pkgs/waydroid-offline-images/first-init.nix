# Separate provisioning artifact only. Never select it as the system service.
{
  lib,
  coreutils,
  gnused,
  procps,
  waydroid,
}:
assert waydroid.version == "1.6.3";
waydroid.overrideAttrs (old: {
  postInstall = (old.postInstall or "") + ''
    grep -Fq 'def display_mounts(args):' "$out/lib/waydroid/tools/helpers/lxc.py"
    # Share the Python and command environment used by the regular entry point.
    # Nixpkgs runs wrapPythonProgramsIn over this directory during preFixup.
    install -m644 ${./prepare.py} "$out/lib/waydroid/prepare.py"
    install -m755 ${./first_init.py} "$out/lib/waydroid/first_init.py"
    ln -s ../lib/waydroid/first_init.py "$out/bin/waydroid-offline-first-init"
  '';
  preFixup = ''
    # set_lxc_config needs cat, cp, mkdir, mv and sed. Binder discovery
    # also needs ln, and the upstream command timeout uses ps and kill.
    makeWrapperArgs+=(--prefix PATH : "${
      lib.makeBinPath [
        coreutils
        gnused
        procps
      ]
    }")
  ''
  + (old.preFixup or "");
})
