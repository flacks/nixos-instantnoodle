{
  lib,
  stdenv,
  fetchFromGitHub,
}:

stdenv.mkDerivation {
  pname = "qsee-supplicant";
  version = "0.3.0";

  src = fetchFromGitHub {
    owner = "wrobelda";
    repo = "qsee-supplicant";
    rev = "36e06680cf7f690fccbdcd07abc2a64c4bb061d8";
    hash = "sha256-UGnO3io7uC22a1hDXpVwliWchkErDRLPcjXV3Xqv868=";
  };

  patches = [
    ./fs-read-error-result.patch
    ./gpfs-write-status.patch
    ./gpfs-bounded-io.patch
    ./single-attempt.patch
    ./rpmb-service.patch
    ./utc-service.patch
  ];

  # Keep protocol fixtures and notification sockets inside the build directory.
  postPatch = ''
    cp ${./rpmb.c} src/rpmb.c
    cp ${./rpmb.h} include/rpmb.h
    cp ${./rpmb-check.c} src/rpmb-check.c
    cp ${./test-rpmb.c} tests/test_rpmb.c
    cp ${./utc.c} src/utc.c
    cp ${./test-utc.c} tests/test_utc.c
    substituteInPlace tests/test_protocol.c tests/test_notify.c \
      --replace-fail '"/tmp/' '"'"$NIX_BUILD_TOP"'/'
  '';

  enableParallelBuilding = true;
  doCheck = true;
  checkTarget = "check";
  makeFlags = [
    "PREFIX=$(out)"
    "SBINDIR=$(out)/bin"
  ];
  # Service policy and paths belong to the eventual NixOS module.
  installTargets = [
    "install-bin"
    "install-doc"
  ];
  postInstall = ''
    install -Dm644 ${./RPMB.md} "$out/share/doc/qsee-supplicant/RPMB.md"
    install -Dm644 ${./UTC.md} "$out/share/doc/qsee-supplicant/UTC.md"
    install -Dm644 LICENSE "$out/share/doc/qsee-supplicant/LICENSE"
    install -Dm644 LICENSES/BSD-3-Clause-Clear.txt \
      "$out/share/doc/qsee-supplicant/LICENSES/BSD-3-Clause-Clear.txt"
  '';

  meta = {
    description = "Filesystem, optional RPMB and UTC listeners for the QSEECOM TEE driver";
    homepage = "https://github.com/wrobelda/qsee-supplicant";
    license = with lib.licenses; [
      bsd2
      bsd3Clear
    ];
    platforms = lib.platforms.linux;
    mainProgram = "qsee-supplicant";
  };
}
