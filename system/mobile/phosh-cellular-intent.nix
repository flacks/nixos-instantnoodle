{ lib, ... }:
{
  # Preserve the original Phosh argument override interface used by GNOME and
  # the lean phone profile. This is the same early composition qualified on
  # the phones; applying the leaf through callPackage drops that interface.
  nixpkgs.overlays = lib.mkBefore [
    (final: previous: {
      phosh = import ../../pkgs/phosh-cellular-intent {
        phosh = previous.phosh;
        inherit (final) lib python3;
      };
    })
  ];
}
