{ pkgs }:
let
  rev = "1e98e743ad0498b80e0f4a2b168ad2ad64858da0";
  source = pkgs.fetchurl {
    url = "https://raw.githubusercontent.com/LineageOS/android_frameworks_base/${rev}/services/core/java/com/android/server/display/LocalDisplayAdapter.java";
    hash = "sha256-SU/aBgEqEOOOQvWw0txzGq/mJicVwfvG172HQnL0CD8=";
  };
in
pkgs.runCommand "waydroid-display-modes"
  {
    nativeBuildInputs = [
      pkgs.jdk_headless
      pkgs.gnupatch
    ];
  }
  ''
    mkdir before after
    if (cd before && bash ${./test.sh} ${source} ${./fixture.java}) >before.log 2>&1; then
      echo 'Expected unpatched Android to read missing display settings' >&2
      exit 1
    fi
    cat before.log
    grep -Fq 'java.lang.NullPointerException: Cannot read field "defaultMode"' before.log
    grep -Fq 'at DisplayModesTest.updateDisplayModesLocked(' before.log
    cp ${source} LocalDisplayAdapter.java
    chmod u+w LocalDisplayAdapter.java
    patch --batch --fuzz=0 -o fixed.java LocalDisplayAdapter.java <${./missing-mode-specs.patch}
    (cd after && bash ${./test.sh} ../fixed.java ${./fixture.java}) >"$out"
    grep -F 'PASS missing mode settings' "$out"
  ''
