{
  lib,
  stdenvNoCC,
  python3,
  makeWrapper,
  coreutils,
  util-linux,
  systemd,
  nix,
}:

stdenvNoCC.mkDerivation {
  pname = "mobile-android-boot";
  version = "0.1.0";
  src = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./boot.py
      ./test_boot_trials.py
    ];
  };
  nativeBuildInputs = [ makeWrapper ];
  dontBuild = true;
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    ${python3}/bin/python3 test_boot_trials.py
    runHook postCheck
  '';
  installPhase = ''
    runHook preInstall
    mkdir -p $out/lib/mobile-android-boot $out/bin
    cp boot.py $out/lib/mobile-android-boot/boot.py
    makeWrapper ${python3}/bin/python3 $out/bin/mobile-android-boot \
      --add-flags "$out/lib/mobile-android-boot/boot.py" \
      --set PATH ${
        lib.makeBinPath [
          coreutils
          util-linux
          systemd
          nix
        ]
      }
    runHook postInstall
  '';
  meta = {
    description = "Install generation-bound Android boot images from NixOS Bootspec";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
    mainProgram = "mobile-android-boot";
  };
}
