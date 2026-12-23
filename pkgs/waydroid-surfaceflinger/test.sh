set -eu
# Run in an empty build directory. Keep the original signature and all stateful code.
run_callback() {
    sed -n '/^void SurfaceFlinger::onComposerHalVsync(/,/^}$/p' "$1" |
        sed '/^    const std::string tracePeriod = /,/^    ATRACE_FORMAT/d' >callback.inc
    test "$(grep -c '^void SurfaceFlinger::onComposerHalVsync(' callback.inc)" = 1
    grep -q 'Mutex::Autolock lock(mStateLock)' callback.inc
    "$CXX" -std=c++17 -Wall -Wextra -Werror -I. "$2" -o callback-test
    ./callback-test
}
run_callback "$1" "$2"
