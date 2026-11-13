# Author: Jean Lucas <jean@4ray.co>
{ lib, pkgs, ... }:
let
  # The mobile baseline is 261. Do not replace newer systemd packages with a
  # stale backport; if a 261 maintenance update includes it, patching fails
  # visibly so this temporary carry can be retired.
  needsBackport =
    lib.versionAtLeast pkgs.systemd.version "261" && lib.versionOlder pkgs.systemd.version "262";
in
{
  systemd.package = lib.mkIf needsBackport (
    lib.mkDefault (pkgs.callPackage ../../pkgs/systemd-wake-timers { })
  );
}
