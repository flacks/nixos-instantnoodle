{
  package,
  python3,
}:

package.overrideAttrs (old: {
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 ];
  postPatch = (old.postPatch or "") + ''
    # Phosh links its separately pinned GVC source during postPatch. Make a
    # build-local copy before applying the same fix used by Settings Daemon.
    if test -L subprojects/gvc; then
      gvc_source=$(readlink subprojects/gvc)
      rm subprojects/gvc
      cp -r "$gvc_source" subprojects/gvc
      chmod -R u+w subprojects/gvc
    fi
    patch -p1 < ${./reconnect.patch}
    python3 -B ${./test.py} subprojects/gvc/gvc-mixer-control.c
  '';
})
