{
  kernel,
  lib,
}:
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [ ./panel-hbm.patch ];
  postPatch = (old.postPatch or "") + ''
    printf '%s\n' 'CFLAGS_panel-samsung-amb655uv01.o += -Werror' >> drivers/gpu/drm/panel/Makefile
  '';
})
