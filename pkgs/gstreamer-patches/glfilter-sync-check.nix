# Standalone regression for the experimental shared GPU camera buffers.
# This does not change the deployed camera or the system GStreamer packages.
{
  callPackage,
  stdenv,
  pkg-config,
  makeWrapper,
  gst_all_1,
  libgbm,
  libglvnd,
}:
let
  base = gst_all_1.gst-plugins-base.overrideAttrs (old: {
    patches = (old.patches or [ ]) ++ [
      ./oneplus8-camera-gl-sync.patch
      ./gldownload-linear-caps.patch
      ./gldownload-release-completed-inputs.patch
      ./gldownload-planar-caps.patch
      ./gldmabuf-failure-cleanup.patch
    ];
  });
  linearDma = callPackage ./aperture-linear-dma.nix {
    gst_all_1 = gst_all_1 // {
      gst-plugins-base = base;
    };
  };
in
stdenv.mkDerivation {
  pname = "glfilter-sync-check";
  inherit (base) version src patches;
  nativeBuildInputs = [
    pkg-config
    makeWrapper
  ];
  buildInputs = [
    gst_all_1.gstreamer
    base
    libgbm
    libglvnd
  ];
  dontConfigure = true;
  buildPhase = ''
    runHook preBuild
    $CC -std=gnu11 -O2 -Wall -Wextra tests/check/elements/glfilter.c \
      $(pkg-config --cflags --libs gstreamer-check-1.0 gstreamer-gl-1.0) \
      -o glfilter-sync-check
    $CC -std=gnu11 -O2 -Wall -Wextra -Werror ${./gl-input-lifetime-check.c} \
      $(pkg-config --cflags --libs gstreamer-app-1.0 gstreamer-video-1.0) \
      -o gl-input-lifetime-check
    $CC -std=gnu11 -O2 -Wall -Wextra -Werror ${./gl-yuv-dma-check.c} \
      $(pkg-config --cflags --libs gstreamer-app-1.0 gstreamer-video-1.0 gstreamer-allocators-1.0) \
      -o gl-yuv-dma-check
    $CC -std=gnu11 -O2 -Wall -Wextra -Werror ${./linear-dma-import-check.c} \
      $(pkg-config --cflags --libs gstreamer-base-1.0 gstreamer-video-1.0 gstreamer-allocators-1.0 gbm egl) \
      -o linear-dma-import-check
    runHook postBuild
  '';
  installPhase = ''
    runHook preInstall
    install -Dm755 glfilter-sync-check $out/bin/glfilter-sync-check
    wrapProgram $out/bin/glfilter-sync-check \
      --set GST_PLUGIN_SYSTEM_PATH_1_0 ${base}/lib/gstreamer-1.0:${gst_all_1.gstreamer.out}/lib/gstreamer-1.0 \
      --set-default GST_CHECKS test_glfilter_sync_meta,test_gldownload_linear_caps_without_context
    install -Dm755 gl-input-lifetime-check $out/bin/gl-input-lifetime-check
    wrapProgram $out/bin/gl-input-lifetime-check \
      --set GST_PLUGIN_SYSTEM_PATH_1_0 ${base}/lib/gstreamer-1.0:${linearDma}/lib/gstreamer-1.0:${gst_all_1.gstreamer.out}/lib/gstreamer-1.0
    install -Dm755 gl-yuv-dma-check $out/bin/gl-yuv-dma-check
    wrapProgram $out/bin/gl-yuv-dma-check \
      --set GST_PLUGIN_SYSTEM_PATH_1_0 ${base}/lib/gstreamer-1.0:${linearDma}/lib/gstreamer-1.0:${gst_all_1.gstreamer.out}/lib/gstreamer-1.0
    install -Dm755 linear-dma-import-check $out/bin/linear-dma-import-check
    wrapProgram $out/bin/linear-dma-import-check \
      --set GST_PLUGIN_SYSTEM_PATH_1_0 ${base}/lib/gstreamer-1.0:${linearDma}/lib/gstreamer-1.0:${gst_all_1.gstreamer.out}/lib/gstreamer-1.0
    runHook postInstall
  '';
  passthru = { inherit base; };
}
