{ lib, ... }: {
  mobile.oneplus8.apps.daily.enable = lib.mkDefault true;
  mobile.oneplus8.apps.reference.enable = lib.mkDefault true;
  mobile.oneplus8.sensors.enable = lib.mkDefault true;
  mobile.oneplus8.gnss.enable = lib.mkDefault true;
  mobile.oneplus8.haptics.enable = lib.mkDefault true;
  mobile.oneplus8.alertSlider.enable = lib.mkDefault true;
}
