{
  version,
  lib,
  buildPackages ? null,
}:
let
  stable = version == "7.3.7";
  retired = [
    "pci-host-common-d3cold.patch"
    "reserve-low-iova.patch"
    "sm8250-clock-frequencies.patch"
    "sm8250-power-domains.patch"
    "ufs-clock-query-order.patch"
  ];
  patch =
    original:
    let
      candidate = ./patches + "/${baseNameOf original}";
    in
    if stable && builtins.pathExists candidate then candidate else original;
in
{
  inherit stable patch;
  patches =
    originals:
    if stable then
      map patch (builtins.filter (p: !(builtins.elem (baseNameOf p) retired)) originals)
    else
      originals;
  fixtures =
    delta: original:
    if stable then
      buildPackages.applyPatches {
        name = "oneplus8-linux-7.3-${lib.removeSuffix ".patch" (baseNameOf delta)}";
        src = original;
        patches = [ delta ];
        patchFlags = [
          "-p1"
          "--fuzz=0"
        ];
      }
    else
      original;
}
