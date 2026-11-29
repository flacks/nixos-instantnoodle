{
  kernel,
  lib,
  python3,
  requireFile,
}:

let
  settings = requireFile {
    name = "com.qti.sensormodule.ofilm_imx481.bin";
    sha256 = "06b0c2174b6724e54f3368709bea61dc81487766050ed64459a30d571779cac7";
    message = "Import the OnePlus 8 Ofilm IMX481 ODM sensor module with nix-store --add-fixed sha256.";
  };
in
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-camera-imx481-stream";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 ];
  postConfigure = ''
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${kernel}/Module.symvers "$buildRoot/Module.symvers"
    mkdir "$buildRoot/ultrawide"
    cp ${./imx481.c} "$buildRoot/ultrawide/imx481.c"
    python3 -B ${./imx481-mode.py} ${settings} > "$buildRoot/ultrawide/imx481-mode.inc"
    printf '%s\n' 'obj-m += imx481.o' > "$buildRoot/ultrawide/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/ultrawide" modules
  '';
  installPhase = ''
    install -Dm444 "$buildRoot/ultrawide/imx481.ko" \
      "$out/lib/modules/${kernel.modDirVersion}/extra/imx481.ko"
  '';
  preInstall = "";
  postInstall = "";
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Exact-kernel OnePlus 8 IMX481 single-mode ultrawide development module";
    license = lib.licenses.gpl2Only;
  };
})
