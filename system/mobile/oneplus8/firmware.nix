{ lib, pkgs, ... }:

{
  # The pinned device bundle supplies QCA6390, Adreno and all SM8250 remoteprocs,
  # including Venus. The modem/sensor modules add their separate firmware. Do
  # not include firmware for every other PC and phone in the stage-2 closure.
  hardware.enableRedistributableFirmware = lib.mkForce false;
  hardware.firmware = [ pkgs.wireless-regdb ];
}
