{ pkgs }:
let
  rev = "1e98e743ad0498b80e0f4a2b168ad2ad64858da0";
  source = "https://raw.githubusercontent.com/LineageOS/android_frameworks_base/${rev}";
  path = "packages/SystemUI/src/com/android/systemui/navigationbar";
  controller = pkgs.fetchurl {
    url = "${source}/${path}/NavigationBarController.java";
    hash = "sha256-9kd876cN8AQvuRJvPwuo4ULJ5Fm0BPNUWi40/nNhNHU=";
  };
  handler = pkgs.fetchurl {
    url = "${source}/${path}/gestural/EdgeBackGestureHandler.java";
    hash = "sha256-Cqq+SNZppoMTMFFvvqfMuiY2TmKZkyIjMve3lqEbO5A=";
  };
in
pkgs.runCommand "waydroid-back-rotation"
  {
    nativeBuildInputs = [
      pkgs.jdk_headless
      pkgs.gnupatch
      pkgs.python3
    ];
  }
  ''
    install -m644 ${controller} NavigationBarController.java
    cp ${handler} EdgeBackGestureHandler.java
    run_case() {
      python3 -IB ${./extract.py} ${./fixture.java} >BackRotation.java
      javac BackRotation.java
      java -ea BackRotation "$1"
    }
    run_case original
    patch --batch --fuzz=0 NavigationBarController.java <${./refresh-back-bounds.patch}
    run_case fixed >"$out"
    grep -Fx "PASS Back bounds after navigation bar recreation" "$out"
  ''
