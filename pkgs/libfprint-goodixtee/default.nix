{
  libfprint,
  oneplus8-fingerprint-client,
}:
libfprint.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [ ./udev-misc.patch ];
  postPatch = (old.postPatch or "") + ''
    cp ${./goodixtee.c} libfprint/drivers/goodixtee.c
    cp ${./protocol.h} libfprint/drivers/goodixtee-protocol.h
    cp ${./touch.h} libfprint/drivers/goodixtee-touch.h
    cp ${./touch-state.h} libfprint/drivers/touch-state.h
    cp ${./pending.h} libfprint/drivers/goodixtee-pending.h
    substituteInPlace libfprint/drivers/goodixtee.c \
      --replace-fail '@G5_CLIENT@' '${oneplus8-fingerprint-client}/bin/oneplus8-fingerprint-client'
    cp ${./test-driver.c} tests/test-goodixtee.c
    cat >> tests/meson.build <<'EOF'
    goodixtee_test = executable('test-goodixtee', 'test-goodixtee.c',
      include_directories: include_directories('../libfprint/drivers'),
      dependencies: libfprint_private_dep,
      c_args: common_cflags + ['-DG5_USERS="${./test-users.conf}"',
        '-DG5_TOUCH_CONFIG="${./test-touch.ini}"'])
    test('goodixtee', goodixtee_test, suite: ['unit-tests'], env: envs)
    EOF
  '';
  postInstallCheck = (old.postInstallCheck or "") + ''
    mkdir goodixtee-parser-test
    cp ${./test-protocol.c} goodixtee-parser-test/test.c
    cp ${./protocol.h} goodixtee-parser-test/protocol.h
    $CC -Wall -Wextra -Werror goodixtee-parser-test/test.c \
      $(pkg-config --cflags --libs glib-2.0) -o goodixtee-protocol-test
    ./goodixtee-protocol-test
    cp ${./test-touch.c} goodixtee-parser-test/test-touch.c
    cp ${./touch-state.h} goodixtee-parser-test/touch-state.h
    $CC -Wall -Wextra -Werror goodixtee-parser-test/test-touch.c -o goodixtee-touch-test
    ./goodixtee-touch-test
  '';
})
