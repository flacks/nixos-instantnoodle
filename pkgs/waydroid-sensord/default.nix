{
  lib,
  stdenv,
  pkg-config,
  glib,
  libgbinder,
  libglibutil,
}:

stdenv.mkDerivation {
  pname = "waydroid-sensord";
  version = "0.1.0";
  src = lib.cleanSource ./.;
  nativeBuildInputs = [ pkg-config ];
  buildInputs = [
    glib
    libgbinder
    libglibutil
  ];
  buildPhase = ''
    runHook preBuild
    $CXX -std=c++17 -O2 -Wall -Wextra -Werror -pthread \
      $(pkg-config --cflags glib-2.0 gio-2.0) \
      -I${libgbinder.dev}/include/gbinder -I${libglibutil.dev}/include/gutil \
      waydroid-sensord.cpp -o waydroid-sensord \
      $(pkg-config --libs glib-2.0 gio-2.0) -lgbinder -lglibutil
    runHook postBuild
  '';
  doCheck = true;
  checkPhase = ''
    ./waydroid-sensord --self-test
  '';
  installPhase = ''
    install -Dm755 waydroid-sensord "$out/bin/waydroid-sensord"
  '';
  meta = {
    description = "Waydroid sensor HAL served over hwbinder from iio-sensor-proxy";
    license = with lib.licenses; [ asl20 bsd3 ];
  };
}
