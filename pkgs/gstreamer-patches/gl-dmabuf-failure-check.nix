# Compile the real private pool and cache with AddressSanitizer. Runtime checks
# need EGL and run outside the build sandbox; no camera or codec is opened.
{
  lib,
  stdenv,
  pkg-config,
  makeWrapper,
  libglvnd,
  gst_all_1,
  applyFix ? true,
}:
let
  base = gst_all_1.gst-plugins-base;
in
stdenv.mkDerivation {
  pname = "gl-dmabuf-failure-check";
  inherit (base) version src;
  patches = (base.patches or [ ]) ++ lib.optional applyFix ./gldmabuf-failure-cleanup.patch;
  nativeBuildInputs = [
    pkg-config
    makeWrapper
  ];
  buildInputs = [
    gst_all_1.gstreamer
    base
    libglvnd
  ];
  dontConfigure = true;
  dontStrip = true;
  buildPhase = ''
    runHook preBuild
    $CC -std=gnu11 -O1 -g -fsanitize=address -fno-omit-frame-pointer \
      -Wall -Wextra -Werror -Wno-unused-parameter \
      -I. -idirafter gst-libs \
      ${./gl-dmabuf-failure-check.c} \
      ext/gl/gstgldmabufbufferpool.c gst-libs/gst/gl/egl/gsteglimagecache.c \
      $(pkg-config --cflags --libs gstreamer-gl-1.0 gstreamer-allocators-1.0) \
      -o gl-dmabuf-failure-check
    runHook postBuild
  '';
  installPhase = ''
    runHook preInstall
    install -Dm755 gl-dmabuf-failure-check $out/bin/gl-dmabuf-failure-check
    wrapProgram $out/bin/gl-dmabuf-failure-check \
      --set-default GST_GL_PLATFORM egl \
      --set-default GST_GL_API gles2 \
      --set-default GST_GL_WINDOW surfaceless \
      --set-default ASAN_OPTIONS detect_leaks=0
    runHook postInstall
  '';
  # EGL drivers retain process-global allocations. Per-pool buffer and caps
  # lifetimes are checked explicitly; ASan still checks invalid memory access.
}
