{ pkgs }:
let
  source = "https://raw.githubusercontent.com";
  base = "${source}/LineageOS/android_frameworks_base/1e98e743ad0498b80e0f4a2b168ad2ad64858da0";
  systemUI = "packages/SystemUI/src/com/android/systemui";
  view = "${systemUI}/navigationbar/NavigationBarInflaterView.java";
  inflater = pkgs.fetchurl {
    url = "${base}/${view}";
    hash = "sha256-7b3JtB3N8RJMaw3oQcxZI6WqMgK3I99na0oJaUzZyAo=";
  };
  tuner = pkgs.fetchurl {
    url = "${base}/${systemUI}/tuner/TunerService.java";
    hash = "sha256-IDOchLnGoVYupe13N3m1QvRrfPrJY+Pk0ZUosS4xwSo=";
  };
  settings = pkgs.fetchurl {
    url = "${source}/LineageOS/android_lineage-sdk/e2c5bd211e09c2481456f0713b2e137ee99d3934/sdk/src/java/lineageos/providers/LineageSettings.java";
    hash = "sha256-K/r85A9IYImUjr++goC/F7g/EJHqQbH96hkuFsWMkEA=";
  };
  waydroid = pkgs.fetchurl {
    url = "${source}/waydroid/android_vendor_waydroid/1b95b85221f4faaa357932fa5e93eacb7430f636/waydroid-patches/base-patches-33/frameworks/base/0031-navigationbar-Remove-HOME-and-RECENT-buttons-in-sing.patch";
    hash = "sha256-8Cc2SDF8AQNc++N/gHZShLavJbTu1pdVM6Q11BnsLZ0=";
  };
in
pkgs.runCommand "waydroid-navigation-hint"
  {
    nativeBuildInputs = with pkgs; [
      jdk_headless
      python3
      patch
    ];
  }
  ''
    install -Dm644 ${inflater} ${view}
    patch --fuzz=0 -p1 < ${waydroid}
    echo "a348070c54ae11dbe87e91356e718df94f2ee41b3ea1840d84d9d113002d6a0c  ${view}" | sha256sum -c -
    cp ${./test-hint.py} test-hint.py
    cp ${./Harness.java.in} Harness.java.in
    check_hint() {
      python3 test-hint.py ${view} ${tuner} ${settings}
    }
    if check_hint > baseline.log 2>&1; then
      echo "Expected a conflict between the two stock views" >&2
      exit 1
    fi
    if ! grep -Fxq 'untuned and attached views, overlay changes=8' baseline.log ||
       ! grep -Fq 'AssertionError: views disagree before tuning' baseline.log; then
      cat baseline.log >&2
      exit 1
    fi
    echo 'Reproduced eight conflicting overlay changes in stock System UI'
    patch --fuzz=0 -p1 < ${./navigation-hint-user-setting.patch}
    check_hint
    touch "$out"
  ''
