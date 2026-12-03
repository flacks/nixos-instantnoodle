{
  config,
  lib,
  pkgs,
  ...
}:
let
  cfg = config.mobile.oneplus8.waydroidCamera;
  camera = config.mobile.oneplus8.camera;
  rearRateOption =
    resolution:
    lib.mkOption {
      type = lib.types.enum [
        0
        30
        60
      ];
      default =
        if
          camera.enable && camera.rearStream.enable && camera.processing == "gpu" && camera.lensShading.enable
        then
          60
        else
          0;
      defaultText = lib.literalMD "60 on the rear streaming camera with GPU processing and factory lens shading, otherwise 0";
      description = "Maximum rear ${resolution} Camera2 frame rate. Zero disables the mode and 60 also advertises 30 fps.";
    };
  rearVideo = cfg.rearFhdFps != 0 || cfg.rearUhdFps != 0;
  phosh = config.services.xserver.desktopManager.phosh;
  kernel = config.boot.kernelPackages.kernel;
  loopback = pkgs.callPackage ../../../pkgs/oneplus8-v4l2loopback {
    inherit kernel;
    inherit (cfg)
      rearFhdFps
      rearUhdFps
      frontVideo
      rearStill
      ;
    source = pkgs.linuxPackages.v4l2loopback.src;
  };
  moduleBuildId = pkgs.runCommand "waydroid-camera-module-build-id" { } ''
    ${pkgs.binutils}/bin/objcopy --dump-section .note.gnu.build-id="$out" \
      ${loopback}/lib/modules/*/extra/v4l2loopback.ko /dev/null
    test -s "$out"
  '';
  adapter = pkgs.callPackage ../../../pkgs/waydroid-camera-hal {
    inherit rearVideo;
    inherit (cfg) hardwareEncoding frontVideo rearStill;
  };
  encoder = pkgs.callPackage ../../../pkgs/waydroid-venus-encoder {
    inherit (adapter) androidArm32;
    enableFhdProfile = cfg.rearFhdFps != 0;
    enableFrontProfile = cfg.frontVideo;
    enableUhdProfile = cfg.rearUhdFps != 0;
  };
  encoderNode = "${pkgs.python3}/bin/python3 ${../waydroid-camera/encoder-node.py}";
  demand = pkgs.callPackage ../waydroid-camera/demand-package.nix { };
  producer = pkgs.callPackage ../../../pkgs/waydroid-camera-producer { };
  nodesCheck =
    pkgs.runCommand "waydroid-camera-nodes-check" { nativeBuildInputs = [ pkgs.python3 ]; }
      ''
        python3 ${../waydroid-camera/test-nodes.py} ${config.virtualisation.waydroid.package}/lib/waydroid/tools/helpers/lxc.py
        touch "$out"
      '';
  images = pkgs.writeText "waydroid-camera-qualified-images.json" (
    builtins.toJSON adapter.supportedImages
  );
  plugins =
    with pkgs.gst_all_1;
    lib.makeSearchPath "lib/gstreamer-1.0" [
      (lib.getLib gstreamer)
      gst-plugins-base
      gst-plugins-good
      config.system.build.oneplus8CameraPipewire
    ];
  pipelineCheck = pkgs.runCommand "waydroid-camera-pipeline-check" { } ''
    export GST_PLUGIN_SYSTEM_PATH_1_0=${lib.escapeShellArg plugins}
    export GST_PLUGIN_PATH_1_0=
    export GST_REGISTRY="$TMPDIR/camera-registry.bin"
    for element in pipewiresrc videorate glupload glcolorscale glcolorconvert gldownload jpegenc fdsink ${lib.optionalString rearVideo "appsink"}; do
      ${lib.getBin pkgs.gst_all_1.gstreamer}/bin/gst-inspect-1.0 "$element" > /dev/null
    done
    touch "$out"
  '';
  feed = pkgs.writeShellScript "waydroid-camera-rear-feed" ''
    export CAMERA_PRODUCER=${producer}/bin/camera-producer
    export FFMPEG=${lib.getBin pkgs.ffmpeg-headless}/bin/ffmpeg
    export GST_PLUGIN_SYSTEM_PATH_1_0=${lib.escapeShellArg plugins}
    ${builtins.readFile ../waydroid-camera/rear-feed.sh}
  '';
  frontFeed = pkgs.writeShellScript "waydroid-camera-front-feed" ''
    export CAMERA_TARGET=libcamera_input._base_soc_0_cci_ac50000_i2c-bus_0_camera_10
    export CAMERA_WIDTH=2320
    export CAMERA_HEIGHT=1748
    export LOOPBACK_DEVICE=/dev/video43
    export CAMERA_CONTROL_SOCKET=-
    exec ${feed} "$@"
  '';
  overlay = "${pkgs.python3}/bin/python3 ${../waydroid-camera/overlay.py}";
  planarFlags = lib.concatStringsSep " " (
    lib.optional rearVideo "--planar-rear" ++ lib.optional cfg.frontVideo "--planar-front"
  );
  startDemand = pkgs.writeShellScript "waydroid-camera-demand-start" ''
    desktop_uid=$(${pkgs.coreutils}/bin/id -u)
    export XDG_RUNTIME_DIR="/run/user/$desktop_uid"
    export DBUS_SESSION_BUS_ADDRESS="unix:path=$XDG_RUNTIME_DIR/bus"
    exec ${pkgs.python3}/bin/python3 ${demand}/libexec/demand.py \
      --watcher ${demand}/bin/camera-client-events --feed ${feed} \
      --front-device /dev/video43 --front-feed ${frontFeed} ${planarFlags}
  '';
in
{
  options.mobile.oneplus8.waydroidCamera.rearStill =
    lib.mkEnableOption "3992×3000 rear Android JPEG capture";
  options.mobile.oneplus8.waydroidCamera.frontVideo =
    lib.mkEnableOption "native front camera streams and a 1080p30 Android recording profile";
  options.mobile.oneplus8.waydroidCamera.hardwareEncoding = lib.mkOption {
    type = lib.types.bool;
    default = camera.hardwareEncoding.enable && rearVideo;
    defaultText = lib.literalMD "enabled with native hardware encoding and a rear video mode";
    description = "Expose the Venus H.264 encoder to the qualified Android media service.";
  };
  options.mobile.oneplus8.waydroidCamera.rearFhdFps = rearRateOption "1920×1080";
  options.mobile.oneplus8.waydroidCamera.rearUhdFps = rearRateOption "3840×2160";
  options.mobile.oneplus8.waydroidCamera.enable =
    lib.mkEnableOption "the Android 13 rear and front camera relay"
    // {
      default = config.mobile.androidApps.enable;
      defaultText = lib.literalExpression "config.mobile.androidApps.enable";
    };
  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = !cfg.rearStill || (rearVideo && camera.processing == "gpu");
        message = "The full-field rear Android JPEG requires the GPU camera stack and a planar rear relay.";
      }
      {
        assertion = !cfg.frontVideo || (rearVideo && cfg.hardwareEncoding && camera.processing == "gpu");
        message = "The front camera video profile requires the GPU camera stack, planar relay and Android hardware encoder.";
      }
      {
        assertion =
          config.mobile.androidApps.enable
          && config.mobile.androidApps.legacyGpuAllocator
          && config.mobile.oneplus8.camera.rearStream.enable
          && phosh.enable;
        message = "The OnePlus 8 Android camera relay requires Waydroid, the legacy GPU allocator, the rear sensor, and Phosh.";
      }
    ];
    mobile.androidApps.extraPatches = [
      ../waydroid-camera/nodes.patch
      ../waydroid-camera/desktop.patch
    ];
    boot.extraModulePackages = [ loopback ];
    # Android opens these private relays directly. Keep them out of desktop camera pickers.
    services.pipewire.wireplumber.extraConfig."53-oneplus8-waydroid-camera"."monitor.v4l2.rules" = [
      {
        matches = [
          {
            "api.v4l2.path" = "/dev/video42";
            "device.description" = "AndroidRearCamera";
          }
          {
            "api.v4l2.path" = "/dev/video43";
            "device.description" = "AndroidFrontCamera";
          }
        ];
        actions.update-props."device.disabled" = true;
      }
    ];
    system.extraDependencies = [
      nodesCheck
      pipelineCheck
    ];
    systemd.services.waydroid-camera-prepare = {
      description = "Prepare the Android rear and front camera relays";
      before = [ "waydroid-container.service" ];
      partOf = [ "waydroid-container.service" ];
      # ExecStopPost also runs after a later ExecStart step fails. Each owner
      # must get a cleanup attempt even if another detects an unmanaged file.
      postStop = ''
        result=0
        ${encoderNode} || result=1
        ${overlay} --encoder --disable || result=1
        ${overlay} --disable || result=1
        exit "$result"
      '';
      serviceConfig = {
        Type = "oneshot";
        RemainAfterExit = true;
        ExecStart = [
          "${pkgs.python3}/bin/python3 ${../waydroid-camera/prepare.py} --user ${phosh.user} --module ${loopback} --build-id ${moduleBuildId} --insmod ${pkgs.kmod}/bin/insmod --udevadm ${pkgs.systemd}/bin/udevadm --v4l ${pkgs.v4l-utils}/bin/v4l2-ctl ${planarFlags}"
          "${overlay} --package ${adapter} --images ${images}"
          (
            if cfg.hardwareEncoding then
              "${overlay} --encoder --package ${encoder} --images ${images}"
            else
              "${overlay} --encoder --disable"
          )
          "${encoderNode} --state /var/lib/waydroid/.mobile-venus-encoder/state.json"
        ];
        TimeoutStartSec = 120;
      };
    };
    systemd.services.waydroid-container = {
      requires = [ "waydroid-camera-prepare.service" ];
      after = [ "waydroid-camera-prepare.service" ];
    };
    systemd.services.waydroid-camera-demand = {
      description = "Release the Android camera when no client streams";
      wantedBy = [ "waydroid-container.service" ];
      after = [
        "waydroid-container.service"
        "phosh.service"
      ];
      bindsTo = [ "waydroid-container.service" ];
      partOf = [ "waydroid-container.service" ];
      unitConfig = {
        StartLimitIntervalSec = 60;
        StartLimitBurst = 5;
      };
      environment = {
        WAYLAND_DISPLAY = "wayland-0";
        GST_GL_PLATFORM = "egl";
      };
      serviceConfig = {
        User = phosh.user;
        SupplementaryGroups = [
          "video"
          "render"
        ];
        ExecStart = startDemand;
        Restart = "on-failure";
        RestartSec = 3;
        TimeoutStopSec = 15;
        NoNewPrivileges = true;
      };
    };
    system.build.oneplus8WaydroidCameraAdapter = adapter;
    system.build.oneplus8WaydroidCameraDemand = demand;
    system.build.oneplus8WaydroidCameraProducer = producer;
    system.build.oneplus8WaydroidCameraLoopback = loopback;
    system.build.oneplus8WaydroidCameraNodesCheck = nodesCheck;
    system.build.oneplus8WaydroidVenusEncoder = encoder;
    system.build.oneplus8WaydroidCameraPipelineCheck = pipelineCheck;
  };
}
