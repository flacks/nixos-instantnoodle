# Evaluate with a kernel whose postBuild must never run for module-only targets.
{ pkgs, sourceTree ? ../. }:
let
  inherit (pkgs) lib;
  marker = "QUALIFICATION_KERNEL_ONLY_HOOK";
  inherited = {
    postBuild = "echo ${marker}; exit 23";
    postConfigure = "";
    postPatch = "";
    preBuild = "";
    meta = { };
  };
  kernel = {
    system = "aarch64-linux";
    version = "7.1.9";
    modDirVersion = "7.1.9";
    makeFlags = [ "CC=/nix/store/mock-ccache-links-wrapper/bin/cc" ];
    __toString = _: "/nix/store/mock-qualified-kernel";
    overrideAttrs = change: change inherited;
  };
  args = pkgs // {
    inherit kernel;
    qcomteeProbe = "/nix/store/mock-qcomtee";
    fetchurl = _: "/nix/store/mock-source";
  };
  names = [
    "aw8697-haptics/default.nix"
    "oneplus8-alert-slider/default.nix"
    "oneplus8-camera/actuator.nix"
    "oneplus8-camera/default.nix"
    "oneplus8-camera/rear-probe.nix"
    "oneplus8-camera/rear-stream.nix"
    "oneplus8-camera/ultrawide-stream.nix"
    "oneplus8-fingerprint-app-probe/default.nix"
    "oneplus8-fingerprint-lifecycle/default.nix"
    "oneplus8-fingerprint-lookup/default.nix"
    "oneplus8-fingerprint-power/default.nix"
    "oneplus8-sensor-smem-probe/default.nix"
    "oneplus8-venus/default.nix"
    "qcomtee-probe-module/default.nix"
    "qseecom-key-release/default.nix"
    "qseecom-keymaster-lookup/default.nix"
    "qseecom-tee-module/default.nix"
  ];
  modules = map (name:
    let module = lib.callPackageWith args (sourceTree + ("/pkgs/" + name)) { };
    in {
      inherit name;
      inheritedKernelCheck = lib.hasInfix marker module.postBuild;
      ownBuildPresent = lib.hasInfix "make $makeFlags" module.postBuild;
    }
  ) names;
in
assert lib.hasInfix marker inherited.postBuild;
assert lib.assertMsg
  (lib.all (module: !module.inheritedKernelCheck && module.ownBuildPresent) modules)
  "Module-only builds must keep their own build commands and exclude kernel-only hooks.";
{
  kernelStillHasCheck = true;
  inherit modules;
}
