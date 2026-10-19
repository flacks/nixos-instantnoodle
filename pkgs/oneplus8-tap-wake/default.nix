{ kernel, lib }:

assert kernel.system == "aarch64-linux";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-tap-wake";
  postPatch = (old.postPatch or "") + ''
    patch -p1 --fuzz=0 < ${./gesture-mode.patch}
  '';
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    test -s ${kernel}/Module.symvers
    grep -qx 'CONFIG_TOUCHSCREEN_S6SY761=m' "$buildRoot/.config"
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
  '';
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${kernel}/Module.symvers Module.symvers
    mkdir tap-wake
    cp ../drivers/input/touchscreen/s6sy761.c tap-wake/
    printf 'obj-m += s6sy761.o\n' > tap-wake/Makefile
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$PWD/tap-wake" modules
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/tap-wake"
    cp tap-wake/s6sy761.ko "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp tap-wake/s6sy761.c .config "$out/share/tap-wake/"
    printf '%s\n' '${kernel}' > "$out/share/tap-wake/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "OnePlus 8 low-power touch gesture driver trial";
    license = lib.licenses.gpl2Only;
  };
})
