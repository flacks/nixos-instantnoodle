# Development controls for the qualified software-ISP stack.
{ libcamera }:

libcamera.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [
    ./software-isp-exposure-controls.patch
    ./exposure-at-sensor-limits.patch
  ];
  doCheck = true;
  checkPhase = (old.checkPhase or "") + ''
    "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -DLIBCAMERA_BASE_PRIVATE \
      -include "$PWD/config.h" -I../include -Iinclude \
      -Iinclude/libcamera -Iinclude/libcamera/ipa -I../src/ipa \
      -I../src/ipa/simple -I../test/libtest \
      ../test/ipa/simple-exposure.cpp ../src/ipa/simple/algorithms/agc.cpp \
      ../test/libtest/test.cpp src/ipa/libipa/libipa.a \
      -Lsrc/libcamera -Lsrc/libcamera/base -lcamera -lcamera-base \
      -o simple-exposure-check
    LD_LIBRARY_PATH="$PWD/src/libcamera:$PWD/src/libcamera/base" ./simple-exposure-check
  '';
})
