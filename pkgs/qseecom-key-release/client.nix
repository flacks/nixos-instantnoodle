{
  stdenv,
  pkg-config,
  cryptsetup,
  openssl,
}:
stdenv.mkDerivation {
  pname = "qcom-keymaster-luks-open";
  version = "0.1";
  dontUnpack = true;
  nativeBuildInputs = [ pkg-config ];
  buildInputs = [
    cryptsetup
    openssl
  ];
  buildPhase = ''
    cp ${./client.c} client.c
    cp ${./client-io.h} client-io.h
    $CC -std=c11 -O2 -Wall -Wextra -Werror client.c \
      $(pkg-config --cflags --libs libcryptsetup libcrypto) -o qcom-keymaster-luks-open
  '';
  doCheck = true;
  checkPhase = ''
    cp ${./client-io-test.c} client-io-test.c
    $CC -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
      -fno-sanitize-recover=all client-io-test.c -o client-io-test
    ./client-io-test
    ! ./qcom-keymaster-luks-open
    ! ./qcom-keymaster-luks-open /envelope /source ../invalid
    ! ./qcom-keymaster-luks-open /envelope /source valid --key-file=/elsewhere
  '';
  installPhase = ''
    mkdir -p $out/bin
    cp qcom-keymaster-luks-open $out/bin/
  '';
  meta.description = "Opt-in OnePlus 8 hardware-backed LUKS2 activation client";
}
