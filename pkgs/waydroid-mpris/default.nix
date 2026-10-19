{
  lib,
  stdenvNoCC,
  androidenv,
  jdk_headless,
  python3,
  dbus,
  waydroid,
}:
let
  # Build tools only. The owner already accepts this SDK license in the
  # development configuration; the phones never receive the SDK or a JDK.
  sdk =
    ((androidenv.override { licenseAccepted = true; }).composeAndroidPackages {
      platformVersions = [ "33" ];
      buildToolsVersions = [ "35.0.0" ];
      includeCmake = false;
      includeNDK = false;
    }).androidsdk;
  sdkRoot = "${sdk}/libexec/android-sdk";
  python = python3.withPackages (p: [ p.dbus-next ]);
in
stdenvNoCC.mkDerivation {
  pname = "waydroid-mpris";
  version = "0.1.0";
  src = ./.;
  nativeBuildInputs = [
    jdk_headless
    python
    dbus
  ];
  dontConfigure = true;
  buildPhase = ''
    mkdir classes dex
    javac -source 8 -target 8 -Xlint:-options \
      -classpath ${sdkRoot}/platforms/android-33/android.jar \
      -d classes MediaBridge.java
    java -cp ${sdkRoot}/build-tools/35.0.0/lib/d8.jar com.android.tools.r8.D8 \
      --min-api 33 --lib ${sdkRoot}/platforms/android-33/android.jar \
      --output dex $(find classes -name '*.class' -print)
    python - <<'PY'
    import ast, json
    from pathlib import Path
    tree = ast.parse(Path('${waydroid.src}/tools/helpers/lxc.py').read_text())
    value = next(ast.literal_eval(n.value) for n in tree.body if isinstance(n, ast.Assign)
                 and any(isinstance(t, ast.Name) and t.id == 'ANDROID_ENV' for t in n.targets))
    Path('android-env.json').write_text(json.dumps(value, sort_keys=True))
    PY
    python -m py_compile bridge.py transport.py
  '';
  doCheck = true;
  checkPhase = ''
    python test-model.py
    dbus-run-session --config-file=${dbus}/share/dbus-1/session.conf -- python test-dbus.py
  '';
  installPhase = ''
    mkdir -p "$out/libexec"
    cp bridge.py transport.py android-env.json "$out/libexec/"
    cp dex/classes.dex "$out/libexec/media.dex"
  '';
  # Guard the runtime closure: bytecode and Python source have no toolchain refs.
  allowedReferences = [ ];
  passthru.python = python;
  meta = {
    description = "Event-driven Android media controls on the desktop MPRIS bus";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
  };
}
