{ package, lib }:

# Backport the merged fix for treating a kernel pidfd as a /proc/PID directory.
# Without it, audio services restarted after the portal starts lose realtime
# scheduling, including WirePlumber's Bluetooth transport thread.
# https://github.com/flatpak/xdg-desktop-portal/pull/1713
# The upstream release containing this change needs no local backport.
if lib.versionAtLeast package.version "1.22" then
  package
else
  package.overrideAttrs (old: {
    patches = (old.patches or [ ]) ++ [ ./pidns.patch ];
  })
