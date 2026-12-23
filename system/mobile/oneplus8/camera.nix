{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.camera;
  kernel = config.mobile.boot.stage-1.kernel.package;
  qcomteeProbe = import ../../../pkgs/qcomtee-probe-module { inherit kernel lib; };
  driver = import ../../../pkgs/oneplus8-camera {
    inherit kernel lib qcomteeProbe;
    inherit (pkgs) fetchurl;
  };
  rearProbe = import ../../../pkgs/oneplus8-camera/rear-probe.nix {
    inherit kernel lib qcomteeProbe;
  };
  ultrawideProbe = import ../../../pkgs/oneplus8-camera/rear-probe.nix {
    inherit kernel lib qcomteeProbe;
    ultrawide = true;
  };
  ultrawideStream = import ../../../pkgs/oneplus8-camera/ultrawide-stream.nix {
    inherit kernel lib;
    inherit (pkgs) python3 requireFile;
  };
  macroProbe = import ../../../pkgs/oneplus8-camera/rear-probe.nix {
    inherit kernel lib qcomteeProbe;
    sensor = "gc2375";
  };
  rearStream = import ../../../pkgs/oneplus8-camera/rear-stream.nix {
    inherit kernel lib qcomteeProbe;
    inherit (pkgs) python3;
  };
  actuator = import ../../../pkgs/oneplus8-camera/actuator.nix {
    inherit kernel lib qcomteeProbe;
  };
  venusLevel = import ../../../pkgs/oneplus8-venus {
    inherit kernel lib qcomteeProbe;
    h264Level52 = true;
  };
  # The OnePlus autofocus, exposure and GPU patches share the 0.7.2
  # simple IPA layout. Rebase them together before moving to 0.8's softisp.
  baseLibcamera = pkgs.libcamera.overrideAttrs (
    final: old: {
      version = "0.7.2";
      src = pkgs.fetchFromGitLab {
        domain = "gitlab.freedesktop.org";
        owner = "camera";
        repo = "libcamera";
        tag = "v${final.version}";
        hash = "sha256-vhFkeT1j2KKm+CVvGrtH5BEYJSEdaX7N7DRdA0a9EWk=";
      };
      patches =
        (old.patches or [ ])
        ++ [
          ../../../pkgs/oneplus8-camera/libcamera-imx471-gain.patch
          ../../../pkgs/oneplus8-camera/libcamera-imx586-gain.patch
          ../../../pkgs/libcamera-patches/native-range-size.patch
          ../../../pkgs/libcamera-patches/uhd-viewfinder-size.patch
          ../../../pkgs/libcamera-patches/simple-frame-controls.patch
          ../../../pkgs/libcamera-patches/sensor-mode-frame-rates.patch
        ]
        ++ lib.optional cfg.ultrawideStream.enable ../../../pkgs/oneplus8-camera/libcamera-imx481-gain.patch;
      doCheck = true;
      checkPhase = ''
        runHook preCheck
        # Run the upstream stream-format test without enabling virtual camera
        # pipelines and unrelated hardware tests in the production library.
        "$CXX" -std=c++20 -DLIBCAMERA_BASE_PRIVATE -include "$PWD/config.h" \
          -I../include -Iinclude -I../test/libtest \
          ../test/stream/stream_formats.cpp ../test/libtest/test.cpp \
          -Lsrc/libcamera -Lsrc/libcamera/base -lcamera -lcamera-base \
          -o stream-formats-check
        LD_LIBRARY_PATH="$PWD/src/libcamera:$PWD/src/libcamera/base" \
          ./stream-formats-check
        runHook postCheck
      '';
    }
  );
  autofocusLibcamera = baseLibcamera.overrideAttrs (old: {
    patches = old.patches ++ [
      ../../../pkgs/oneplus8-camera/libcamera-contrast-af.patch
      ../../../pkgs/libcamera-patches/focus-region-statistics.patch
      ../../../pkgs/libcamera-patches/focus-window-controls.patch
      ../../../pkgs/libcamera-patches/delivered-crop-geometry.patch
      ../../../pkgs/libcamera-patches/retain-regional-focus.patch
      ../../../pkgs/libcamera-patches/balanced-focus-statistics.patch
    ];
    postPatch = (old.postPatch or "") + ''
      cp ${../../../pkgs/oneplus8-camera/contrast_af.h} src/ipa/simple/algorithms/contrast_af.h
    '';
    checkPhase = old.checkPhase + ''
      cp ${../../../pkgs/oneplus8-camera/contrast_af.h} contrast_af.h
      "$CXX" -std=c++17 -Wall -Wextra -Werror -I. \
        ${../../../pkgs/oneplus8-camera/contrast_af_test.cpp} -o contrast-af-check
      ./contrast-af-check
      "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -DLIBCAMERA_BASE_PRIVATE \
        -include "$PWD/config.h" -I../include -Iinclude -I../test/libtest \
        ../test/swfocusstats.cpp ../test/libtest/test.cpp \
        -Lsrc/libcamera -Lsrc/libcamera/base -lcamera -lcamera-base \
        -o swfocusstats-check
      LD_LIBRARY_PATH="$PWD/src/libcamera:$PWD/src/libcamera/base" \
        ./swfocusstats-check
      "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -DLIBCAMERA_BASE_PRIVATE \
        -include "$PWD/config.h" -I../include -Iinclude \
        -Iinclude/libcamera -Iinclude/libcamera/ipa -I../src/ipa \
        -I../src/ipa/simple -I../test/libtest \
        ../test/ipa/simple-af.cpp ../src/ipa/simple/algorithms/af.cpp \
        ../test/libtest/test.cpp src/ipa/libipa/libipa.a \
        -Lsrc/libcamera -Lsrc/libcamera/base -lcamera -lcamera-base \
        -o simple-af-check
      LD_LIBRARY_PATH="$PWD/src/libcamera:$PWD/src/libcamera/base" \
        ./simple-af-check
      for check in debayer_geometry debayer_crop; do
        "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -DLIBCAMERA_BASE_PRIVATE \
          -include "$PWD/config.h" -I../include -Iinclude -I../test/libtest \
          "../test/$check.cpp" ../test/libtest/test.cpp \
          -Lsrc/libcamera -Lsrc/libcamera/base -lcamera -lcamera-base \
          -o "$check-check"
        LD_LIBRARY_PATH="$PWD/src/libcamera:$PWD/src/libcamera/base" \
          "./$check-check"
      done
    '';
  });
  sensorLibcamera = if cfg.autofocus.enable then autofocusLibcamera else baseLibcamera;
  processingLibcamera =
    if cfg.processing == "gpu" then
      sensorLibcamera.overrideAttrs (old: {
        # EGL debayering is detected by Meson when these headers are present.
        # NixOS's GLVND loader finds the selected driver through its vendor JSON.
        buildInputs = old.buildInputs ++ [ pkgs.libglvnd ];
        patches = old.patches ++ [
          ../../../pkgs/libcamera-patches/release-egl-resources.patch
          ../../../pkgs/libcamera-patches/overlap-gpu-statistics.patch
          ../../../pkgs/libcamera-patches/check-cached-output.patch
        ];
        checkPhase = old.checkPhase + ''
          "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -DLIBCAMERA_BASE_PRIVATE \
            -include "$PWD/config.h" -I../include -Iinclude -I../test/libtest \
            ../test/egl-resources.cpp ../test/libtest/test.cpp \
            -Lsrc/libcamera -Lsrc/libcamera/base -lcamera -lcamera-base \
            -lEGL -lGLESv2 -o egl-resources-check
          LD_LIBRARY_PATH="$PWD/src/libcamera:$PWD/src/libcamera/base" \
            ./egl-resources-check
        '';
      })
    else
      sensorLibcamera;
  shadingLibcamera =
    if cfg.lensShading.enable then
      import ../../../pkgs/libcamera-patches/lens-shading-candidate.nix {
        libcamera = processingLibcamera;
      }
    else
      processingLibcamera;
  exposureLibcamera =
    if cfg.exposureControls.enable then
      import ../../../pkgs/libcamera-patches/exposure-controls-candidate.nix {
        libcamera = shadingLibcamera;
      }
    else
      shadingLibcamera;
  cameraLibcamera =
    if cfg.processing == "gpu" && cfg.lensShading.enable then
      exposureLibcamera.overrideAttrs (old: {
        patches = old.patches ++ [
          ../../../pkgs/libcamera-patches/software-isp-nv12.patch
          ../../../pkgs/libcamera-patches/packed-bayer-focus-rows.patch
        ];
      })
    else
      exposureLibcamera;
  cameraPipewire = (pkgs.pipewire.override { libcamera = cameraLibcamera; }).overrideAttrs (old: {
    patches = (old.patches or [ ]) ++ [
      ../../../pkgs/pipewire-patches/libcamera-rectangle-controls.patch
      ../../../pkgs/pipewire-patches/libcamera-request-metadata.patch
      ../../../pkgs/pipewire-patches/gstreamer-camera-controls.patch
      ../../../pkgs/pipewire-patches/gstreamer-pixel-aspect.patch
      ../../../pkgs/pipewire-patches/camera-exposure-metadata.patch
      ../../../pkgs/pipewire-patches/libcamera-mode-frame-rates.patch
    ];
  });
  cameraAppUnwrapped =
    (pkgs.snapshot.override {
      libcamera = cameraLibcamera;
      pipewire = cameraPipewire;
    }).overrideAttrs
      (old: {
        patches = (old.patches or [ ]) ++ [
          ../../../pkgs/snapshot-patches/full-size-stills.patch
          ../../../pkgs/snapshot-patches/raw-camera-capture.patch
          ../../../pkgs/snapshot-patches/video-negotiation.patch
          ../../../pkgs/snapshot-patches/full-field-controls.patch
          ../../../pkgs/snapshot-patches/zoom-input-routing.patch
          ../../../pkgs/snapshot-patches/display-orientation.patch
          ../../../pkgs/snapshot-patches/photo-resolution.patch
          ../../../pkgs/snapshot-patches/front-display-orientation.patch
          ../../../pkgs/snapshot-patches/recording-controls-layout.patch
          ../../../pkgs/snapshot-patches/tap-focus.patch
          ../../../pkgs/snapshot-patches/retain-tap-focus.patch
          ../../../pkgs/snapshot-patches/native-zoom-preview.patch
          ../../../pkgs/snapshot-patches/serialize-native-zoom.patch
          ../../../pkgs/snapshot-patches/stable-recording-pixel-aspect.patch
          ../../../pkgs/snapshot-patches/background-camera-timeout.patch
          ../../../pkgs/snapshot-patches/focus-diagnostics.patch
          ../../../pkgs/snapshot-patches/video-recording-modes.patch
          ../../../pkgs/snapshot-patches/monotonic-live-timestamps.patch
          ../../../pkgs/snapshot-patches/isolate-preview-timing.patch
          ../../../pkgs/snapshot-patches/live-preview-scheduling.patch
        ];
        nativeCheckInputs = (old.nativeCheckInputs or [ ]) ++ [ pkgs.xorg.xorgserver ];
        doCheck = true;
        checkPhase = ''
          runHook preCheck
          export GST_PRESET_PATH=${pkgs.gst_all_1.gst-plugins-good}/share/gstreamer-1.0/presets
          bash ${../../../pkgs/snapshot-patches/check-controls.sh}
          runHook postCheck
        '';
      });
  cameraApp =
    if cfg.processing == "gpu" then
      pkgs.callPackage ../../../pkgs/snapshot-patches/gpu-crop-candidate.nix {
        cameraApp = cameraAppUnwrapped;
        exposureControls = cfg.exposureControls.enable;
        environment = {
          # IMX586 exposure × gain separates the observed bright (~533k)
          # and dim (~1049k) scenes. Continue physical Auto qualification.
          APERTURE_FLASH_AUTO_EXPOSURE = "750000";
          APERTURE_GL_CROP = "1";
          APERTURE_GL_CPU_CACHED = "1";
          APERTURE_GL_YUV = "1";
          APERTURE_GL_RENDER_NODE = "/dev/dri/by-path/platform-ae01000.display-controller-render";
          GST_GL_PLATFORM = "egl";
          GST_GL_API = "gles2";
        }
        // lib.optionalAttrs cfg.hardwareEncoding.enable {
          APERTURE_VENUS_ENCODING = "1";
          APERTURE_GL_NV12 = "1";
        };
      }
    else
      pkgs.callPackage ../../../pkgs/snapshot-patches/software-playback.nix {
        cameraApp = cameraAppUnwrapped;
      };
  calibration = cfg.autofocus.calibration;
  validCalibration = calibration != null && calibration.infinity < calibration.macro;
  rearTuning =
    if cfg.autofocus.enable then
      assert lib.assertMsg validCalibration
        "OnePlus 8 autofocus requires ordered factory lens calibration.";
      pkgs.writeText "imx586.yaml" (
        lib.replaceStrings
          [ "  - Agc:\n" ]
          [
            (
              "  - Agc:\n  - Af:\n"
              + "      minimum: ${toString calibration.infinity}\n"
              + "      maximum: ${toString calibration.macro}\n"
            )
          ]
          (builtins.readFile ../../../pkgs/oneplus8-camera-tuning/imx586.yaml)
      )
    else
      ../../../pkgs/oneplus8-camera-tuning/imx586.yaml;
  cameraTuning = pkgs.callPackage ../../../pkgs/oneplus8-camera-tuning {
    inherit rearTuning;
    ultrawide = cfg.ultrawideStream.enable;
    lensShadingCalibration = if cfg.lensShading.enable then cfg.lensShading.calibration else null;
  };
  cameraSpa = pkgs.linkFarm "oneplus8-camera-spa" [
    {
      name = "lib/spa-0.2/libcamera/libspa-libcamera.so";
      path = "${cameraPipewire}/lib/spa-0.2/libcamera/libspa-libcamera.so";
    }
  ];
  baseDtb =
    if config.mobile.oneplus8.haptics.enable then
      config.system.build.oneplus8HapticsDtb
    else
      "${kernel}/dtbs/qcom/sm8250-oneplus-instantnoodle.dtb";
  dtbSource = lib.fileset.toSource {
    root = ../../../pkgs/oneplus8-camera;
    fileset = lib.fileset.unions [
      ../../../pkgs/oneplus8-camera/dtb.py
      ../../../pkgs/oneplus8-camera/test_dtb.py
      ../../../pkgs/oneplus8-camera/front.dts
      ../../../pkgs/oneplus8-camera/rear-probe.dts
      ../../../pkgs/oneplus8-camera/rear-stream.dts
      ../../../pkgs/oneplus8-camera/rear-focus.dts
      ../../../pkgs/oneplus8-camera/macro-probe.dts
      ../../../pkgs/oneplus8-camera/ultrawide-probe.dts
      ../../../pkgs/oneplus8-camera/ultrawide-stream.dts
      ../../../pkgs/oneplus8-camera/rear-flash.dts
    ];
  };
  dtb =
    pkgs.runCommand
      "oneplus8-${
        if cfg.ultrawideStream.enable then
          "ultrawide-stream"
        else if cfg.ultrawideProbe.enable then
          "ultrawide-probe"
        else if cfg.macroProbe.enable then
          "macro-probe"
        else if cfg.rearStream.enable then
          "rear-stream"
        else if cfg.rearProbe.enable then
          "rear-probe"
        else
          "front"
      }-camera.dtb"
      {
        nativeBuildInputs = [
          pkgs.python3
          pkgs.dtc
        ];
        PYTHONPATH = lib.concatStringsSep ":" [
          dtbSource
          ../../../pkgs/oneplus8-input-discovery
        ];
      }
      ''
        python3 -B ${dtbSource}/test_dtb.py ${baseDtb}
        python3 -B ${dtbSource}/dtb.py ${baseDtb} "$out" \
          ${lib.optionalString cfg.macroProbe.enable "--macro-probe"} \
          ${lib.optionalString cfg.ultrawideStream.enable "--ultrawide-stream"} \
          ${lib.optionalString cfg.ultrawideProbe.enable "--ultrawide-probe"} \
          ${lib.optionalString cfg.rearProbe.enable "--rear-probe"} \
          ${lib.optionalString cfg.rearStream.enable "--rear-stream"} \
          ${lib.optionalString cfg.rearFocus.enable "--rear-focus"} \
          ${lib.optionalString (
            cfg.rearStream.enable && config.mobile.oneplus8.flash.enable
          ) "--rear-flash"}
      '';
in
{
  options.mobile.oneplus8.camera.enable =
    lib.mkEnableOption "OnePlus 8 IMX471 front camera development";
  options.mobile.oneplus8.camera.rearProbe.enable =
    lib.mkEnableOption "bounded IMX586 identification using the OnePlus 8 stock power sequence";
  options.mobile.oneplus8.camera.macroProbe.enable =
    lib.mkEnableOption "identify the OnePlus 8 GC2375 macro and release its power";
  options.mobile.oneplus8.camera.ultrawideProbe.enable =
    lib.mkEnableOption "identify the OnePlus 8 IMX481 ultrawide and release its power";
  options.mobile.oneplus8.camera.ultrawideStream.enable =
    lib.mkEnableOption "development OnePlus 8 IMX481 native RAW10 capture on CSIPHY3";
  options.mobile.oneplus8.camera.rearStream.enable =
    lib.mkEnableOption "development SM8250 C-PHY receiver and IMX586 rear capture";
  options.mobile.oneplus8.camera.rearFocus.enable =
    lib.mkEnableOption "development LC898217XC rear lens control";
  options.mobile.oneplus8.camera.hardwareEncoding.enable = lib.mkOption {
    type = lib.types.bool;
    default = false;
    description = ''
      Enable Camera's Venus H.264 path and GPU NV12 conversion, and default
      its hardware-encoding preference on. The user can still select software
      encoding. Requires the qualified Venus IOVA, power-domain, profile,
      rate-control and stream-restart kernel fixes. This option does not
      enable hardware decoding.
    '';
  };
  options.mobile.oneplus8.camera.processing = lib.mkOption {
    type = lib.types.enum [
      "cpu"
      "gpu"
    ];
    default = "cpu";
    description = ''
      Raw Bayer processing backend. GPU selects libcamera's EGL debayer with
      the same sensor helpers, tuning and autofocus. This does not enable
      Qualcomm ISP processing or hardware video encoding. GPU processing
      remains experimental until both cameras pass application capture checks.
    '';
  };
  options.mobile.oneplus8.camera.autofocus = {
    enable = lib.mkEnableOption "bounded rear-camera contrast autofocus";
    calibration = lib.mkOption {
      default = null;
      description = ''
        Factory infinity and macro DAC codes read from this handset's rear
        camera EEPROM. These limit the autofocus search; they are not distances
        or dioptres. Re-read the calibration if the camera module is replaced.
      '';
      type = lib.types.nullOr (
        lib.types.submodule {
          options = {
            infinity = lib.mkOption {
              type = lib.types.ints.between 0 1023;
              description = "Factory infinity lens position.";
            };
            macro = lib.mkOption {
              type = lib.types.ints.between 0 1023;
              description = "Factory macro lens position.";
            };
          };
        }
      );
    };
  };
  options.mobile.oneplus8.camera.exposureControls.enable =
    lib.mkEnableOption "development software-ISP exposure compensation and lock controls";
  options.mobile.oneplus8.camera.lensShading = {
    enable = lib.mkEnableOption "development factory rear-camera lens-shading correction";
    calibration = lib.mkOption {
      type = lib.types.nullOr lib.types.path;
      default = null;
      description = ''
        JSON containing this handset's complete 1109-byte IMX586 factory
        lens-shading measurement in the lsc field. The shared development
        profile explicitly selects stock LSC40 IFE root 35, ambient branch 0.
        Android's runtime branch selection and optical equivalence remain
        unqualified. Re-read this input if the camera module is replaced.
      '';
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = !cfg.exposureControls.enable || cfg.lensShading.enable;
        message = "Development exposure controls require the qualified factory shading stack.";
      }
      {
        assertion = config.boot.kernelPackages.kernel == kernel;
        message = "OnePlus 8 cameras require the same boot and module kernel.";
      }
      {
        assertion = !(cfg.ultrawideProbe.enable && cfg.ultrawideStream.enable);
        message = "Select one driver for the OnePlus 8 ultrawide sensor.";
      }
      {
        assertion = !(cfg.rearProbe.enable && cfg.rearStream.enable);
        message = "The OnePlus 8 rear identification probe and streaming driver are mutually exclusive.";
      }
      {
        assertion = !cfg.rearFocus.enable || cfg.rearStream.enable;
        message = "OnePlus 8 rear focus requires the rear streaming camera.";
      }
      {
        assertion = !cfg.autofocus.enable || (cfg.rearFocus.enable && validCalibration);
        message = "OnePlus 8 autofocus requires its lens driver and ordered factory calibration.";
      }
      {
        assertion = !cfg.hardwareEncoding.enable || cfg.processing == "gpu";
        message = "OnePlus 8 hardware video encoding requires GPU camera processing.";
      }
      {
        assertion =
          !cfg.lensShading.enable
          || (cfg.processing == "gpu" && cfg.autofocus.enable && cfg.lensShading.calibration != null);
        message = "OnePlus 8 lens-shading development requires the qualified GPU/autofocus patch stack and per-handset calibration.";
      }
    ];

    mobile.system.android.bootimg.dtb = lib.mkOverride 30 dtb;
    # CCI attaches to CAMCC's TITAN_TOP power domain before probing. Supply
    # that provider in stage 1, before the deferred-probe deadline expires.
    mobile.boot.stage-1.kernel.modules = [ "camcc-sm8250" ];
    mobile.kernel.structuredConfig = [
      (helpers: { UDMABUF = helpers.yes; })
    ];
    mobile.boot.stage-1.kernel.useStrictKernelConfig = false;
    boot.extraModulePackages = [
      driver
    ]
    ++ lib.optional cfg.hardwareEncoding.enable venusLevel
    ++ lib.optional cfg.macroProbe.enable macroProbe
    ++ lib.optional cfg.ultrawideStream.enable ultrawideStream
    ++ lib.optional cfg.ultrawideProbe.enable ultrawideProbe
    ++ lib.optional cfg.rearProbe.enable rearProbe
    ++ lib.optional cfg.rearStream.enable rearStream
    ++ lib.optional cfg.rearFocus.enable actuator;
    boot.kernelModules = [
      "imx471"
    ]
    ++ lib.optional cfg.macroProbe.enable "oneplus8-gc2375-probe"
    ++ lib.optional cfg.ultrawideStream.enable "imx481"
    ++ lib.optional cfg.ultrawideProbe.enable "oneplus8-imx481-probe"
    ++ lib.optional cfg.rearProbe.enable "oneplus8-imx586-probe"
    ++ lib.optional cfg.rearStream.enable "imx586"
    ++ lib.optional cfg.rearFocus.enable "lc898217xc";
    services.udev.extraRules = ''
      SUBSYSTEM=="misc", KERNEL=="udmabuf", GROUP="video", MODE="0660", TAG+="uaccess"
    '';
    # Snapshot discovers cameras through PipeWire. Select the camera plugin
    # built with the sensor helper, then use the retained audio providers.
    systemd.user.services.wireplumber.environment =
      lib.mkIf
        (
          config.services.pipewire.enable
          && config.services.pipewire.wireplumber.enable
          && !config.services.pipewire.systemWide
        )
        (
          {
            SPA_PLUGIN_DIR = "${cameraSpa}/lib/spa-0.2:${config.services.pipewire.package}/lib/spa-0.2";
            LIBCAMERA_IPA_CONFIG_PATH = cameraTuning;
          }
          // lib.optionalAttrs (cfg.processing == "gpu") {
            LIBCAMERA_SOFTISP_MODE = lib.mkDefault "gpu";
          }
        );
    # Snapshot uses the PipeWire node description both in its lens menu and
    # to remember the selection. Keep the existing main and front labels.
    services.pipewire.wireplumber.extraConfig = lib.mkIf cfg.ultrawideStream.enable {
      "60-oneplus8-ultrawide" = {
        "monitor.libcamera.rules" = [
          {
            matches = [
              {
                "factory.name" = "api.libcamera.source";
                "device.product.name" = "imx481";
              }
            ];
            actions.update-props."node.description" = "Built-in Ultrawide Camera";
          }
        ];
      };
    };
    environment.sessionVariables.LIBCAMERA_IPA_CONFIG_PATH = cameraTuning;
    # Unqualified kernels keep hardware encoding disabled. Qualified profiles
    # default to Venus while allowing the user to select software encoding.
    programs.dconf.profiles.user.databases = [
      {
        settings."org/gnome/Snapshot".enable-hardware-encoding = cfg.hardwareEncoding.enable;
        locks = lib.optional (!cfg.hardwareEncoding.enable) "/org/gnome/Snapshot/enable-hardware-encoding";
      }
    ];
    environment.systemPackages = [
      pkgs.v4l-utils
      cameraLibcamera
      cameraApp
    ];
    system.build.oneplus8CameraModule = driver;
    system.build.oneplus8CameraMacroProbe = macroProbe;
    system.build.oneplus8CameraUltrawideStream = ultrawideStream;
    system.build.oneplus8CameraUltrawideProbe = ultrawideProbe;
    system.build.oneplus8CameraRearProbe = rearProbe;
    system.build.oneplus8CameraRearStream = rearStream;
    system.build.oneplus8CameraActuator = actuator;
    system.build.oneplus8CameraDtb = dtb;
    system.build.oneplus8VenusH264Level = venusLevel;
    system.build.oneplus8CameraLibcamera = cameraLibcamera;
    system.build.oneplus8CameraAutofocusLibcamera = autofocusLibcamera;
    system.build.oneplus8CameraPipewire = cameraPipewire;
    system.build.oneplus8CameraApp = cameraApp;
    system.build.oneplus8CameraTuning = cameraTuning;
  };
}
