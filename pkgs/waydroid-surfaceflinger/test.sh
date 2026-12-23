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

# Check display enumeration separately so a failure in one method cannot
# hide the original null dereference in the other.
run_display_ids() {
    sed -n '/^std::vector<PhysicalDisplayId> SurfaceFlinger::getPhysicalDisplayIdsLocked() const {$/,/^}$/p' "$1" >display-ids.inc
    test "$(grep -c 'SurfaceFlinger::getPhysicalDisplayIdsLocked()' display-ids.inc)" = 1
    "$CXX" -std=c++17 -Wall -Wextra -Werror -I. "$2" -o display-ids-test
    ./display-ids-test
}
case "$1" in
    vsync) run_callback "$2" "$3" ;;
    ids) run_display_ids "$2" "$3" ;;
    *) exit 2 ;;
esac
