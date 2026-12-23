# Extract the unmodified framework from the same OTA as the compositor.
{ pkgs }:
let
  archives = builtins.fromJSON (builtins.readFile ../../waydroid-hwcomposer/archives.json);
  images = builtins.fromJSON (builtins.readFile ../../waydroid-hwcomposer/supported-images.json);
in
pkgs.runCommand "waydroid-display-policy-trial-20260927"
  {
    nativeBuildInputs = with pkgs; [
      unzip
      e2fsprogs
      python3
    ];
  }
  ''
    unzip -p ${pkgs.fetchurl archives.system} system.img > system.img
    echo '${images."system.img"}  system.img' | sha256sum -c -
    debugfs -R 'dump /system/framework/services.jar original.jar' system.img
    build() { python3 -IB ${./build-jar.py} "$@"; }
    if build /dev/null bad.jar; then exit 1; fi
    test ! -e bad.jar
    build original.jar services.jar
    python3 -IB ${./check-jar.py} original.jar services.jar
    install -Dm644 services.jar "$out/framework/services.jar"
  ''
