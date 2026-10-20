# Optional tool closure only; no scripts run and no device is accessed.
{ pkgs }:
pkgs.symlinkJoin {
  name = "oneplus8-root-migration-tools";
  paths = with pkgs; [
    python3
    cryptsetup
    e2fsprogs
    util-linux
    rsync
    kmod
    coreutils
    bash
  ];
}
