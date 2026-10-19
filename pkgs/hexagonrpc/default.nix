{
  lib,
  stdenv,
  fetchFromGitHub,
  meson,
  ninja,
  pkg-config,
}:

stdenv.mkDerivation {
  pname = "hexagonrpc";
  version = "0.5.0";

  src = fetchFromGitHub {
    owner = "linux-msm";
    repo = "hexagonrpc";
    rev = "435ed1cd68e20f8a9fe4871233ed1f8ce7ccf9e8";
    hash = "sha256-njhDLpkEuA2PSPe9rpYvlDN4JLgkYCfgZ5oX/NFx2Ho=";
  };

  nativeBuildInputs = [
    meson
    ninja
    pkg-config
  ];

  patches = [
    ./sensor-firmware-paths.patch
    ./audio-pd.patch
    ./file-position.patch
  ];

  doCheck = true;

  postCheck = ''
    $CC -Wall -Wextra -Werror -Wno-unused-parameter \
      -I../include -I../hexagonrpcd \
      ${./file-position-test.c} \
      ../hexagonrpcd/{apps_std,interfaces,hexagonfs,hexagonfs_mapped,hexagonfs_virt_dir,rpcd_builder}.c \
      -o file-position-test
    mkdir -p position-fixture/{acdb,dsp/adsp}
    head -c 1284 /dev/zero > position-fixture/acdb/sample
    ./file-position-test "$PWD/position-fixture"

    $CC -shared -fPIC -Wall -Wextra -Werror \
      ${./audio-pd-ioctl-test.c} -o audio-pd-ioctl-test.so
    daemon="$PWD/hexagonrpcd/hexagonrpcd"
    for mode in audio sensor root; do
      args=()
      case "$mode" in
        audio) args=(-a) ;;
        sensor) args=(-s) ;;
      esac
      status=0
      RPC_TEST_MODE="$mode" LD_PRELOAD="$PWD/audio-pd-ioctl-test.so" \
        "$daemon" "''${args[@]}" -f /dev/null > ioctl-test.log 2>&1 || status=$?
      test "$status" = 4
      grep -q '^FastRPC initialization request verified$' ioctl-test.log
    done
    for conflict in '-a -s' '-a -c missing' '-s -c missing' '-a -d cdsp'; do
      status=0
      "$daemon" $conflict -f /does-not-exist > ioctl-test.log 2>&1 || status=$?
      test "$status" = 4
      grep -Eq 'Choose only one|AudioPD requires the adsp domain' ioctl-test.log
      if grep -q 'Could not open FastRPC node' ioctl-test.log; then
        exit 1
      fi
    done
  '';

  meta = {
    description = "FastRPC host services for Qualcomm Hexagon DSPs";
    homepage = "https://github.com/linux-msm/hexagonrpc";
    license = lib.licenses.gpl3Plus;
    mainProgram = "hexagonrpcd";
    platforms = lib.platforms.linux;
  };
}
