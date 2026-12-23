// Compile the unmodified method body against a checked display handle.
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

static void check(bool ok, const char* reason) {
    if (!ok) {
        std::fprintf(stderr, "%s\n", reason);
        std::exit(1);
    }
}

using PhysicalDisplayId = int;
using Ids = std::vector<PhysicalDisplayId>;
struct Display {
    PhysicalDisplayId id;
    PhysicalDisplayId getPhysicalId() const { return id; }
};
struct Handle {
    const Display* display;
    explicit operator bool() const { return display != nullptr; }
    const Display* operator->() const {
        check(display != nullptr, "id read through missing display");
        return display;
    }
};

struct SurfaceFlinger {
    const Display* current = nullptr;
    std::vector<std::pair<PhysicalDisplayId, int>> mPhysicalDisplayTokens;
    Handle getDefaultDisplayDeviceLocked() const { return {current}; }
    Ids getPhysicalDisplayIdsLocked() const;
};

#include "display-ids.inc"

int main() {
    SurfaceFlinger sf;
    const Display first{11}, replacement{22};
    const auto list = [&] { return sf.getPhysicalDisplayIdsLocked(); };
    check(list().empty(), "no devices at startup");
    sf.current = &first;
    sf.mPhysicalDisplayTokens = {{11, 1}};
    check(list() == Ids{11}, "one display");
    sf.current = nullptr;
    check(list().empty(), "stale token during replacement");
    sf.mPhysicalDisplayTokens = {{33, 3}, {22, 2}, {44, 4}};
    check(list().empty(), "no default yet, avoid promoting another token");
    sf.current = &replacement;
    check(list() == Ids{22, 33, 44}, "reattach with default first and no duplicate");
    sf.mPhysicalDisplayTokens.clear();
    check(list() == Ids{22}, "live default before its token is registered");
    std::puts("PASS: no default, stale tokens, reattach, default ordering, deduplication");
}
