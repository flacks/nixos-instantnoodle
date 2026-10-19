{
  lib,
  stdenvNoCC,
  makeWrapper,
  python3,
  git,
  nix,
  nixos-rebuild,
}:

stdenvNoCC.mkDerivation {
  pname = "mobile-nixos-rebuild";
  version = "0.1.0";
  src = ../../scripts/mobile-nixos-rebuild;
  dontUnpack = true;
  dontBuild = true;
  nativeBuildInputs = [ makeWrapper ];
  installPhase = ''
    runHook preInstall
    install -Dm644 $src $out/libexec/mobile-nixos-rebuild.py
    makeWrapper ${python3}/bin/python3 $out/bin/mobile-nixos-rebuild \
      --add-flags "$out/libexec/mobile-nixos-rebuild.py" \
      --prefix PATH : ${
        lib.makeBinPath [
          git
          nix
          (nixos-rebuild.override { inherit nix; })
        ]
      }
    runHook postInstall
  '';
  meta = {
    description = "Standard Mobile NixOS rebuilds with native ccache preflight";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
    mainProgram = "mobile-nixos-rebuild";
  };
}
