// The included callback comes from the pinned Lineage source, without the trace preamble.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>

namespace hal {
using HWDisplayId = unsigned long;
using VsyncPeriodNanos = uint32_t;
}

static void check(bool ok, const char* why) {
    if (!ok) {
        std::fprintf(stderr, "%s\n", why);
        std::exit(1);
    }
}

struct Display {
    int64_t last = 0;
    void onVsync(int64_t timestamp) { last = timestamp; }
};

struct Handle {
    Display* device;
    explicit operator bool() const { return device != nullptr; }
    Display* operator->() const {
        check(device != nullptr, "timestamp write through missing display");
        return device;
    }
};

struct Composer {
    bool mapped = true;
    bool accepts = true;
    int events = 0;
    std::optional<int> toPhysicalDisplayId(hal::HWDisplayId id) {
        if (!mapped) return std::nullopt;
        return int(id);
    }
    bool onVsync(hal::HWDisplayId, int64_t) {
        ++events;
        return accepts;
    }
};

struct Scheduler {
    int samples = 0;
    bool flush = false;
    void addResyncSample(int64_t, std::optional<hal::VsyncPeriodNanos>, bool* flushed) {
        ++samples;
        *flushed = flush;
    }
};
struct VsyncModulator { void onRefreshRateChangeCompleted() {} };
struct Mutex { struct Autolock { explicit Autolock(Mutex&) {} }; };

struct SurfaceFlinger {
    Mutex mStateLock;
    int token = 1;
    int mActiveDisplayToken = 1;
    int changes = 0;
    Composer hw;
    Display display;
    Scheduler scheduler;
    Scheduler* mScheduler = &scheduler;
    bool present = true;
    Composer& getHwComposer() { return hw; }
    int getPhysicalDisplayTokenLocked(int) { return token; }
    Handle getDisplayDeviceLocked(int t) { return {t && present ? &display : nullptr}; }
    void modulateVsync(void (VsyncModulator::*)()) { ++changes; }
    void onComposerHalVsync(hal::HWDisplayId, int64_t, std::optional<hal::VsyncPeriodNanos>);
};

#include "callback.inc"

int main() {
    SurfaceFlinger sf;
    auto tick = [&](int t) { sf.onComposerHalVsync(0, t, std::nullopt); };
    tick(1);
    check(sf.display.last == 1 && sf.scheduler.samples == 1, "active display");
    sf.token = 0;
    tick(2);
    sf.token = 1;
    sf.present = false;
    tick(3);
    check(sf.display.last == 1 && sf.scheduler.samples == 1 && sf.hw.events == 1, "stale ticks");
    sf.present = true;
    sf.scheduler.flush = true;
    sf.onComposerHalVsync(0, 4, 16666667);
    check(sf.display.last == 4 && sf.scheduler.samples == 2 && sf.changes == 1, "reattached display");
    sf.token = 2;
    tick(5);
    check(sf.display.last == 5 && sf.scheduler.samples == 2 && sf.hw.events == 3, "secondary display");
    sf.token = 1;
    sf.hw.accepts = false;
    tick(6);
    check(sf.display.last == 6 && sf.scheduler.samples == 2 && sf.hw.events == 4, "rejected tick");
    sf.hw.mapped = false;
    sf.hw.accepts = true;
    tick(7);
    check(sf.display.last == 6 && sf.scheduler.samples == 2 && sf.hw.events == 5, "unmapped id");
    std::puts("PASS: active, detached token, detached device, reattach, secondary, rejected, unmapped");
}
