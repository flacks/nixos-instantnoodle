{ lib, stdenv }:
stdenv.mkDerivation {
  pname = "oneplus8-fingerprint-client";
  version = "0.18.0";
  src = ./.;
  postPatch = ''
    cp ${../oneplus8-fingerprint-power/control.h} control.h
  '';
  buildPhase = ''
    runHook preBuild
    $CC -std=gnu11 -O2 -Wall -Wextra -Werror client.c -o oneplus8-fingerprint-client
    $CC -std=gnu11 -O2 -Wall -Wextra -Werror keymaster.c -o oneplus8-gatekeeper-client
    $CC -std=gnu11 -O2 -Wall -Wextra -Werror gatekeeper-credential.c -o oneplus8-gatekeeper-credential
    runHook postBuild
  '';
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    $CC -std=gnu11 -Wall -Wextra -Werror -fsanitize=undefined \
      -fno-sanitize-recover=all test.c -o client-test
    ./client-test
    $CC -std=gnu11 -Wall -Wextra -Werror -fsanitize=undefined \
      -fno-sanitize-recover=all keymaster-test.c -o keymaster-test
    ./keymaster-test
    $CC -std=gnu11 -Wall -Wextra -Werror -fsanitize=undefined \
      -fno-sanitize-recover=all gatekeeper-test.c -o gatekeeper-test
    ./gatekeeper-test
    $CC -std=gnu11 -Wall -Wextra -Werror -fsanitize=undefined \
      -fno-sanitize-recover=all auth-token-test.c -o auth-token-test
    ./auth-token-test
    runHook postCheck
  '';
  installPhase = ''
    install -Dm755 oneplus8-fingerprint-client "$out/bin/oneplus8-fingerprint-client"
    install -Dm755 oneplus8-gatekeeper-client "$out/bin/oneplus8-gatekeeper-client"
    install -Dm755 oneplus8-gatekeeper-credential "$out/bin/oneplus8-gatekeeper-credential"
  '';
  meta = {
    description = "OnePlus 8 G5 userspace sensor, enrollment and matching diagnostics";
    license = lib.licenses.gpl2Only;
    platforms = lib.platforms.linux;
    mainProgram = "oneplus8-fingerprint-client";
  };
}
