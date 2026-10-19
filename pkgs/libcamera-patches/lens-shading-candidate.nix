# Candidate for the deployed software-ISP patch stack, without changing a phone.
{ libcamera }:

libcamera.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [ ./software-isp-lens-shading.patch ];
  doCheck = true;
  checkPhase = (old.checkPhase or "") + ''
    "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -I../include \
      ../test/lens-shading.cpp -o lens-shading-check
    ./lens-shading-check
    "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -DLIBCAMERA_BASE_PRIVATE \
      -include "$PWD/config.h" -I../include -Iinclude -I../test/libtest \
      ../test/lens-shading-cpu.cpp ../test/libtest/test.cpp \
      -Lsrc/libcamera -Lsrc/libcamera/base -lcamera -lcamera-base \
      -o lens-shading-cpu-check
    LD_LIBRARY_PATH="$PWD/src/libcamera:$PWD/src/libcamera/base" \
      ./lens-shading-cpu-check
    "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -DLIBCAMERA_BASE_PRIVATE \
      -include "$PWD/config.h" -I../include -Iinclude \
      -Iinclude/libcamera -Iinclude/libcamera/ipa -I../src/ipa \
      -I../src/ipa/simple -I../test/libtest \
      ../test/ipa/simple-lsc.cpp ../src/ipa/simple/algorithms/lsc.cpp \
      ../test/libtest/test.cpp src/ipa/libipa/libipa.a \
      -Lsrc/libcamera -Lsrc/libcamera/base -lcamera -lcamera-base \
      -o simple-lsc-check
    LD_LIBRARY_PATH="$PWD/src/libcamera:$PWD/src/libcamera/base" ./simple-lsc-check
    "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -DLIBCAMERA_BASE_PRIVATE \
      -include "$PWD/config.h" -I../include -Iinclude \
      ../test/lens-shading-gpu.cpp \
      -Lsrc/libcamera -Lsrc/libcamera/base -lcamera -lcamera-base \
      -lEGL -lGLESv2 -o lens-shading-gpu-check
  '';
  postInstall = (old.postInstall or "") + ''
    install -Dm755 lens-shading-gpu-check "$out/libexec/libcamera/lens-shading-gpu-check"
    mkdir -p "$out/share/libcamera/lens-shading-test-shaders"
    cp ../src/libcamera/shaders/{lens_shading.glsl,bayer_unpacked.frag,bayer_unpacked.vert,bayer_1x_packed.frag,identity.vert} \
      "$out/share/libcamera/lens-shading-test-shaders/"
  '';
})
