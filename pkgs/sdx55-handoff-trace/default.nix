{
  lib,
  stdenvNoCC,
  python3,
  makeWrapper,
}:
stdenvNoCC.mkDerivation {
  pname = "sdx55-handoff-trace";
  version = "0.1.0";
  src = lib.cleanSource ./.;
  nativeBuildInputs = [
    python3
    makeWrapper
  ];
  dontBuild = true;
  doCheck = true;
  checkPhase = ''
    python3 -B test.py
    python3 -B test_kernel_log.py
  '';
  installPhase = ''
    mkdir -p "$out/bin" "$out/share/sdx55-handoff-trace"
    install -m 0444 trace.py kernel_log.py "$out/share/sdx55-handoff-trace/"
    makeWrapper ${python3}/bin/python3 "$out/bin/sdx55-handoff-trace" \
      --add-flags "-B $out/share/sdx55-handoff-trace/trace.py"
  '';
  meta = {
    description = "Bounded embedded SDX55 transport-state observation";
    license = lib.licenses.mit;
    platforms = [ "aarch64-linux" ];
  };
}
