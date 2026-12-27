{
  feedbackd,
  fullRange ? false,
}:
feedbackd.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [ ./alert-strength.patch ];
  postPatch = (old.postPatch or "") + ''
    echo '#define ONEPLUS8_FULL_RANGE ${if fullRange then "1" else "0"}' > src/oneplus8-rumble.h
    cat ${./oneplus8-rumble.h} >> src/oneplus8-rumble.h
  '';
  postCheck = (old.postCheck or "") + ''
    $CC -std=c11 -Wall -Wextra -Werror -UNDEBUG -I../src ${./test-alert.c} -o check-alert
    ./check-alert
    $CC -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -UNDEBUG -I../src \
      ${./test-device.c} $(pkg-config --cflags --libs gudev-1.0 gio-2.0) -o check-device
    ./check-device
    echo "Checked alert gain curve and vibration device lifecycle"
  '';
})
