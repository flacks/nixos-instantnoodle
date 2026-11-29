# GPU capture package, also usable without enabling its runtime flags for tests.
# Supply the device's base Snapshot package to retain its camera providers.
{
  callPackage,
  cameraApp,
  environment ? { },
  exposureControls ? false,
  gst_all_1,
  lib,
}:
let
  base = gst_all_1.gst-plugins-base.overrideAttrs (old: {
    patches = (old.patches or [ ]) ++ [
      ../gstreamer-patches/oneplus8-camera-gl-sync.patch
      ../gstreamer-patches/gldownload-linear-caps.patch
      ../gstreamer-patches/gldownload-release-completed-inputs.patch
      ../gstreamer-patches/gldownload-planar-caps.patch
      ../gstreamer-patches/gldmabuf-failure-cleanup.patch
      ../gstreamer-patches/glupload-direct-rgba.patch
    ];
  });
  gst = gst_all_1 // {
    gst-plugins-base = base;
  };
  plugin = callPackage ../gstreamer-patches/aperture-linear-dma.nix { gst_all_1 = gst; };
  app = (cameraApp.unwrapped or cameraApp).override { gst_all_1 = gst; };
  # Synthetic capture tests must not discover or instantiate device codecs.
  # Hardware encoder qualification has separate fixtures and recovery controls.
  testPlugins = lib.concatStringsSep "," [
    "coreelements"
    "app"
    "videotestsrc"
    "opengl"
    "aperturelinear"
    "videoconvertscale"
    "videocrop"
    "videorate"
    "videofilter"
    "camerabin"
    "encoding"
    "playback"
    "typefindfunctions"
    "jpeg"
    "jpegformat"
    "matroska"
    "isomp4"
    "vpx"
    "openh264"
    "videoparsersbad"
    "gtk4"
    "pipewire"
    "taglib"
    "gio"
    "audiotestsrc"
    "audioconvert"
    "audioresample"
    "audiorate"
    "audioparsers"
    "volume"
    "opus"
    "vorbis"
    "ogg"
    "autodetect"
    "rawparse"
    "multifile"
    "debug"
  ];
  candidate = app.overrideAttrs (old: {
    patches =
      old.patches
      ++ [
        ./gpu-source-crop.patch
        ./selfie-mirroring.patch
        ./preserve-rgb-transfer.patch
        ./venus-recording.patch
        ./gpu-nv12.patch
        ./venus-source-timing.patch
        ./nv12-preview-planes.patch
        ./venus-display-check.patch
        ./venus-repeat-recording.patch
        ./photo-flash.patch
        ./pending-preview-start.patch
        ./recording-source-modes.patch
        ./recording-startup.patch
        ./recording-native-nv12.patch
        ./recording-shutter-caps.patch
        ./remember-camera.patch
      ]
      ++ lib.optionals exposureControls [
        ./exposure-controls.patch
        ./exposure-toolbar.patch
        ./exposure-slider.patch
      ];
    buildInputs = old.buildInputs ++ [ plugin ];
    preFixup = (old.preFixup or "") + ''
      gappsWrapperArgs+=(
        --prefix LD_LIBRARY_PATH : "${base}/lib"
        --prefix GST_PLUGIN_PATH_1_0 : "${base}/lib/gstreamer-1.0:${plugin}/lib/gstreamer-1.0"
      )
    '';
    postCheck = (old.postCheck or "") + ''
      mkdir -p "$out/libexec/camera-tests"
      camera_test_count=0
      for camera_test_file in "$PWD"/cargo-target/*/release/deps/aperture-*; do
        if test -f "$camera_test_file" && test -x "$camera_test_file"; then
          cp "$camera_test_file" "$out/libexec/camera-tests/aperture"
          camera_test_count=$((camera_test_count + 1))
        fi
      done
      echo "Retained $camera_test_count Aperture test executable(s)"
      test "$camera_test_count" -eq 1
      cp data/resources/resources.gresource "$out/libexec/camera-tests/resources.gresource"
      mkdir -p "$out/libexec/camera-tests/data"
      cp data/*.gschema.xml data/gschemas.compiled "$out/libexec/camera-tests/data/"
    '';
    postFixup = (old.postFixup or "") + ''
      makeWrapper "$out/libexec/camera-tests/aperture" "$out/bin/camera-gpu-tests" \
        "''${gappsWrapperArgs[@]}" \
        --set GST_PLUGIN_LOADING_WHITELIST "${testPlugins}" \
        --set GSETTINGS_BACKEND memory \
        --set GSETTINGS_SCHEMA_DIR "$out/libexec/camera-tests/data" \
        --set SNAPSHOT_TEST_RESOURCE "$out/libexec/camera-tests/resources.gresource"
      # Separate entry point for an explicitly selected, ignored device test.
      # An external runner verifies the device, power state and deadline.
      makeWrapper "$out/libexec/camera-tests/aperture" "$out/bin/camera-venus-tests" \
        "''${gappsWrapperArgs[@]}" \
        --set GST_PLUGIN_LOADING_WHITELIST "${testPlugins},video4linux2,lame,voaacenc,faad,fdkaac,libav" \
        --set GSETTINGS_BACKEND memory \
        --set GSETTINGS_SCHEMA_DIR "$out/libexec/camera-tests/data" \
        --set SNAPSHOT_TEST_RESOURCE "$out/libexec/camera-tests/resources.gresource"
    '';
    passthru = (old.passthru or { }) // {
      inherit base plugin;
    };
  });
in
callPackage ./software-playback.nix {
  cameraApp = candidate;
  inherit environment;
}
