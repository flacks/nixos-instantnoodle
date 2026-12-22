"""Run the actual lookup body with a competing lookup at unlock, without Android."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile


source = Path(sys.argv[1]).read_text()
start = source.index("sp<IServiceManager1_2> defaultServiceManager1_2(bool useHostHwBinder) {")
lookup = source[start : source.index("\n}", start) + 2]
if lookup.count("std::mutex") != 3:
    raise ValueError("Unexpected manager mutex declaration or guard")

stubs = r"""
#include <cassert>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <unistd.h>

static bool locked, deny, interrupt, nextHost;
static int waits, proxies;

struct CheckedLock {
    void lock() { assert(!locked); locked = true; }
    void unlock();
};

namespace android::hidl::manager::V1_2 {
struct BnHwServiceManager {};
struct BpHwServiceManager {};
}
struct IServiceManager1_2 {};
template<class T> struct sp {
    int endpoint = 0;
    int proxy = 0;
    sp(std::nullptr_t = nullptr) {}
    bool operator==(std::nullptr_t) const { return endpoint == 0; }
};
#define LOG(level) std::cerr
#define access(path, mode) (deny ? -1 : 0)
void waitForHwServiceManager() { ++waits; }
struct ProcessState {
    static ProcessState *self(bool host) {
        static ProcessState guestBinder{1}, hostBinder{2};
        return host ? &hostBinder : &guestBinder;
    }
    int getContextObject(std::nullptr_t) { return id; }
    int id;
};
template<class T, class P, class N> sp<T> fromBinder(int id) {
    sp<T> result;
    // fromBinder creates a new proxy even on the same remote endpoint.
    result.endpoint = id;
    result.proxy = ++proxies;
    return result;
}
"""

test = r"""
void CheckedLock::unlock() {
    assert(locked);
    locked = false;
    // Simulate the next caller completing before the first caller runs again.
    if (interrupt) {
        interrupt = false;
        auto next = defaultServiceManager1_2(nextHost);
        assert(next.endpoint == (nextHost ? 2 : 1));
        assert(next.proxy == proxies);
    }
}

bool overlap(bool useHost) {
    int before = proxies;
    nextHost = useHost;
    interrupt = true;
    auto guest = defaultServiceManager1_2(false);
    assert(!interrupt && !locked && proxies == before + 2);
    return guest.endpoint == 1 && guest.proxy == before + 1;
}

int main() {
    bool other = overlap(true);
    bool same = overlap(false);
    assert(waits == 3);
    if (!other) puts("FAIL guest lookup returned the competing host manager");
    if (!same) puts("FAIL guest lookup returned the next guest proxy");
    if (!other || !same) return 1;
    deny = true;
    auto denied = defaultServiceManager1_2(false);
    assert(denied.endpoint == 0 && waits == 3 && !locked);
    deny = false;
    auto again = defaultServiceManager1_2(false);
    assert(again.endpoint == 1 && waits == 4 && !locked);
    puts("PASS distinct manager references across unlock, denial and retry");
}
"""

with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "lookup.cpp"
    path.write_text(stubs + lookup.replace("std::mutex", "CheckedLock") + test)
    binary = Path(tmp) / "lookup"
    subprocess.run(
        [os.environ.get("CXX", "c++"), "-Wall", "-Wextra", "-Werror", "-std=c++17",
         "-UNDEBUG", path, "-o", binary],
        check=True,
    )
    sys.exit(subprocess.run([binary], timeout=3).returncode)
