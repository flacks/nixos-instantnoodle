{
  kernel,
  lib,
}:
let
  release = import ../../system/mobile/linux-7.3 { version = kernel.version; inherit lib; };
in
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  patches =
    (old.patches or [ ])
    ++ release.patches [ ./panel-hbm.patch ]
    ++ lib.optional release.stable ../../system/mobile/linux-7.3/patches/panel-refresh.patch;
  postPatch = (old.postPatch or "") + ''
    printf '%s\n' 'CFLAGS_panel-samsung-amb655uv01.o += -Werror' >> drivers/gpu/drm/panel/Makefile
  '';
})
