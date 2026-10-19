{
  lib,
  stdenvNoCC,
  fetchurl,
  unzip,
  e2fsprogs,
  python3,
}:
let
  archive =
    (builtins.fromJSON (builtins.readFile ../../../pkgs/waydroid-hwcomposer/archives.json)).vendor;
in
stdenvNoCC.mkDerivation {
  pname = "waydroid-camera-rear-adapter";
  version = "2026-09-27";
  src = fetchurl archive;
  dontUnpack = true;
  dontConfigure = true;
  nativeBuildInputs = [
    unzip
    e2fsprogs
    python3
  ];
  buildPhase = ''
    unzip -p "$src" vendor.img > vendor.img
    debugfs -R 'dump /lib/camera.device@3.4-external-impl.so stock.so' vendor.img
    debugfs -R 'dump /etc/external_camera_config.xml stock.xml' vendor.img
    python3 ${./patch-rear-metadata.py} stock.so rear.so
    python3 ${./config.py} stock.xml rear.xml
  '';
  doCheck = true;
  checkPhase = ''
    cp ${./test-config.py} test-config.py
    cp ${./config.py} config.py
    python3 test-config.py
    python3 - <<'PY'
    import hashlib
    from pathlib import Path
    before, after = Path('stock.so').read_bytes(), Path('rear.so').read_bytes()
    assert len(before) == len(after)
    assert sum(a != b for a, b in zip(before, after)) == 1
    assert hashlib.sha256(after).hexdigest() == '42069b5e905661d876c6332fef14f196a0df4a82f25275157f1e0f24b41bb4b5'
    PY
  '';
  installPhase = ''
    install -Dm644 rear.so "$out/lib/camera.device@3.4-external-impl.so"
    install -Dm644 rear.xml "$out/etc/external_camera_config.xml"
  '';
  dontFixup = true;
  allowedReferences = [ ];
  passthru.supportedImages = builtins.fromJSON (
    builtins.readFile ../../../pkgs/waydroid-hwcomposer/supported-images.json
  );
  meta = {
    description = "Hash-pinned rear-facing adapter for the qualified Android 13 external camera HAL";
    license = lib.licenses.asl20;
    platforms = lib.platforms.linux;
  };
}
