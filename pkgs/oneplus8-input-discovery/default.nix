{
  lib,
  stdenvNoCC,
  python3,
  dtc,
  makeWrapper,
}:

stdenvNoCC.mkDerivation {
  pname = "oneplus8-input-discovery";
  version = "0.1";
  src = ./.;
  nativeBuildInputs = [
    python3
    dtc
    makeWrapper
  ];
  dontBuild = true;
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    python3 -B test_prepare.py
    runHook postCheck
  '';
  installPhase = ''
    runHook preInstall
    install -Dm644 prepare.py $out/libexec/oneplus8-input-discovery.py
    makeWrapper ${python3}/bin/python3 $out/bin/oneplus8-input-discovery \
      --add-flags "-B $out/libexec/oneplus8-input-discovery.py" \
      --prefix PATH : ${lib.makeBinPath [ dtc ]}
    runHook postInstall
  '';
  meta = {
    description = "Prepare a narrowly scoped OnePlus 8 input bus diagnostic image";
    mainProgram = "oneplus8-input-discovery";
    platforms = lib.platforms.linux;
  };
}
