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
    check_vsync() { bash ${./test.sh} vsync "$1" ${./callback-test.cpp}; }
    check_ids() { bash ${./test.sh} ids "$1" ${./display-ids-test.cpp}; }
    if check_vsync ${source} >before 2>&1; then
      echo 'Expected unpatched callback to use a missing display' >&2
      exit 1
    fi
    grep -Fx 'timestamp write through missing display' before
    cp ${source} original.cpp
    chmod u+w original.cpp
    patch --batch --fuzz=0 -o vsync.cpp original.cpp <${./skip-detached-vsync.patch}
    if check_ids vsync.cpp >before-ids 2>&1; then
      echo 'Expected the refresh guard alone to leave enumeration unprotected' >&2
      exit 1
    fi
    grep -Fx 'id read through missing display' before-ids
    patch --batch --fuzz=0 -o fixed.cpp vsync.cpp <${./skip-missing-display-ids.patch}
    check_vsync fixed.cpp >"$out"
    check_ids fixed.cpp >>"$out"
  ''
