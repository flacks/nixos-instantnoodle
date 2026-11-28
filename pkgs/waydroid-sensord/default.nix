{
  lib,
  stdenv,
  pkg-config,
  glib,
  libgbinder,
  libglibutil,
  libssc,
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
    libssc
  ];
  buildPhase = ''
    runHook preBuild
    $CXX -std=c++17 -O2 -Wall -Wextra -Werror -pthread \
      $(pkg-config --cflags glib-2.0 gio-2.0) \
      -I${libgbinder.dev}/include/gbinder -I${libglibutil.dev}/include/gutil \
      -I${libssc}/include/libssc \
      waydroid-sensord.cpp -o waydroid-sensord \
      -lgbinder -lglibutil $(pkg-config --libs glib-2.0 gio-2.0) \
      -L${libssc}/lib -Wl,--no-as-needed -lssc -Wl,--as-needed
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
    description = "Waydroid sensor HAL serving the host compass and raw sensor vectors";
    license = with lib.licenses; [ asl20 bsd3 gpl3Only ];
  };
}
