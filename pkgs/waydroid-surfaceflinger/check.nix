{ pkgs }:
let
  rev = "915ad642e331e0f8ea107b5f5519f2c6f1e7e01c";
  source = pkgs.fetchurl {
    url = "https://raw.githubusercontent.com/LineageOS/android_frameworks_native/${rev}/services/surfaceflinger/SurfaceFlinger.cpp";
    hash = "sha256-4pyZU7CUv3WtuJHbJfu8qFmnTbc5EfZJs0dGJpAF7b0=";
  };
in
pkgs.runCommand "waydroid-surfaceflinger-vsync"
  {
    nativeBuildInputs = [
      pkgs.stdenv.cc
      pkgs.gnupatch
    ];
  }
  ''
    export CXX=c++
    check() { bash ${./test.sh} "$1" ${./callback-test.cpp}; }
    if check ${source} >before 2>&1; then
      echo 'Expected unpatched callback to use a missing display' >&2
      exit 1
    fi
    grep -Fx 'timestamp write through missing display' before
    cp ${source} original.cpp
    patch --batch --fuzz=0 -o fixed.cpp original.cpp <${./skip-detached-vsync.patch}
    check fixed.cpp >"$out"
  ''
