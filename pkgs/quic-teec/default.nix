{
  stdenv,
  lib,
  fetchFromGitHub,
  cmake,
  libcbor,
}:

stdenv.mkDerivation {
  pname = "quic-teec";
  version = "0.1.0-unstable-2026-07-25";

  src = fetchFromGitHub {
    owner = "qualcomm";
    repo = "quic-teec";
    rev = "736419e25a2036aac3292a10a93e394a90750ca3";
    hash = "sha256-HVtw2RT3LxwcRifzX9XT7nNsWPCJesVbuAhjPSgscus=";
  };

  nativeBuildInputs = [ cmake ];
  buildInputs = [ libcbor ];
  cmakeFlags = [ "-DBUILD_UNITTEST=ON" ];

  postPatch = ''
    # The libcbor fallback must also advertise the actual static-link dependency.
    substituteInPlace libqcomtee/CMakeLists.txt \
      --replace-fail 'set(pc_req_private qcbor)' 'set(pc_req_private libcbor)'
  '';

  postInstall = ''
    install -Dm755 tests/qcomteetest "$out/bin/qcomteetest"
  '';

  # These are hardware integration tests. Build them, but do not run them on
  # the builder. The -d mode only queries the QTEE diagnostics service; it
  # reports errors in its output, so exit status alone is not acceptance.
  doCheck = false;

  meta = {
    description = "Qualcomm userspace clients for the Linux TEE subsystem";
    homepage = "https://github.com/qualcomm/quic-teec";
    license = lib.licenses.bsd3;
    platforms = lib.platforms.linux;
  };
}
