{
  kernel,
  lib,
  source,
}:

assert kernel.system == "aarch64-linux";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-v4l2loopback";
  postConfigure = (old.postConfigure or "") + ''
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
