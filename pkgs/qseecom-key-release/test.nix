{
  runCommand,
  stdenv,
  openssl,
}:
runCommand "qseecom-key-release-protocol-test"
  {
    nativeBuildInputs = [ stdenv.cc ];
    buildInputs = [ openssl ];
  }
  ''
    cp ${./protocol.h} protocol.h
    cp ${./test.c} test.c
    cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=undefined \
      -fno-sanitize-recover=all test.c -lcrypto -o test
    ./test > $out
  ''
