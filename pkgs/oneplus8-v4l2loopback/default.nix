{
  kernel,
  lib,
  source,
  rearFhdFps ? 0,
  frontVideo ? false,
  rearStill ? false,
  rearUhdFps ? 0,
}:

assert kernel.system == "aarch64-linux";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-v4l2loopback";
  # The boot kernel already checked each intermediate configuration. Match
  # that exact artifact here so building a module only needs the final kernel.
  postConfigure = ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    test -s ${kernel}/Module.symvers
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
  '';
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${kernel}/Module.symvers Module.symvers
    cp -r ${source} loopback
    chmod -R u+w loopback
    patch -d loopback -p1 < ${./mjpeg-buffer-size.patch}
    ${lib.optionalString (rearFhdFps != 0 || rearUhdFps != 0) ''
      for fhd in 0 30 60; do
        for uhd in 0 30 60; do
          for still in 0 1; do
            "$CC" -DPHONE_REAR_STILL=$still -std=c11 -Wall -Wextra -Werror -I${./.} -DPHONE_FHD_FPS=$fhd -DPHONE_UHD_FPS=$uhd \
              ${./phone-formats-test.c} -o phone-formats-test
            ./phone-formats-test
          done
        done
      done
      cp ${./phone-formats.h} loopback/phone-formats.h
      sed -i '1i #define PHONE_FHD_FPS ${toString rearFhdFps}\n#define PHONE_UHD_FPS ${toString rearUhdFps}\n#define PHONE_REAR_STILL ${
        if rearStill then "1" else "0"
      }\n#define PHONE_FRONT_VIDEO ${if frontVideo then "1" else "0"}' loopback/phone-formats.h
      patch --fuzz=0 -d loopback -p1 < ${./phone-formats.patch}
    ''}
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$PWD/loopback" modules
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    install -Dm644 loopback/v4l2loopback.ko \
      "$out/lib/modules/${kernel.modDirVersion}/extra/v4l2loopback.ko"
    install -Dm644 .config "$out/share/oneplus8-v4l2loopback/build.config"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-v4l2loopback/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "V4L2 compatibility device for the OnePlus 8 camera bridge";
    license = lib.licenses.gpl2Only;
  };
})
