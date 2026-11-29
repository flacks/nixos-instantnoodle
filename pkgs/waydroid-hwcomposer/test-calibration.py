#!/usr/bin/env python3
"""Run the Android HWC startup ordering and failure paths with a fake dispatcher."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sources = Path(sys.argv[1])
wayland = (sources / "wayland-hwc.cpp").read_text()
composer = (sources / "hwcomposer.cpp").read_text()


def block(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


# Bind the exercised functions to their real caller. The background dispatcher
# must never already exist when calibrate_display runs.
assert "pthread_create" not in block(wayland, "create_display(const char *gralloc)")
startup = block(composer, "static int hwc_open")
assert startup.index("calibrate_display(pdev)") < startup.index("pthread_create")
calibrate = block(wayland, "int calibrate_display(")
destroy = block(wayland, "destroy_display(struct display *display)")
thread_cleanup = destroy.split("if (display->wm_base)", 1)[0] + "}"
error_cleanup = block(startup[startup.index("ret = calibrate_display(pdev);"):], "if (ret != 0)")
window_setup = block(wayland, "window::create(struct display *display")
assert "if (wl_display_roundtrip(display->display) < 0 && calibrating)" in window_setup
assert "if (roundtrip < 0)" in window_setup

fake = r"""
#include <cassert>
#include <cerrno>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#define ALOGE(...) ((void)0)
constexpr int SIGTERM = 15;
struct display;
struct window {
    ~window();
    static std::unique_ptr<window> create(struct display*, bool, const char*, const char*,
                                          std::initializer_list<int>);
};
struct Windows {
    std::unique_ptr<window> current;
    void add(const char*, std::unique_ptr<window> w) { current = std::move(w); }
};
struct display { void* display = nullptr; Windows windows; unsigned long wayland_thread = 0;
                 int egl_go = 0, egl_done = 0; };
struct waydroid_hwc_composer_device_1 { struct display* display; bool should_compose = false;
                                       int timeline_fd = 0; };
std::string trace;
bool background, configure_ok;
int thread_error;
window::~window() { trace += 'w'; }
std::unique_ptr<window> window::create(struct display* d, bool, const char*, const char*,
                                       std::initializer_list<int>) {
    assert(!d->wayland_thread);
    trace += 'c';
    return configure_ok ? std::make_unique<window>() : nullptr;
}
bool property_get_bool(const char*, bool) { return background; }
void property_set(const char*, const char*) { trace += 'v'; }
void* hwc_wayland_thread(void*) { return nullptr; }
int fake_start(unsigned long* id, void*, void*(*)(void*), void*) {
    trace += 't';
    *id = 17; // POSIX permits an unusable output value on failure.
    return thread_error;
}
#define pthread_create fake_start
#define pthread_t unsigned long
void fake_kill(unsigned long id, int) { assert(id == 17); trace += 'k'; }
void fake_join(unsigned long id, void*) { assert(id == 17); trace += 'j'; }
#define pthread_kill fake_kill
#define pthread_join fake_join
void sem_destroy(int*) { trace += 's'; }
void fake_close(int) { trace += 'f'; }
#define close fake_close
"""
main = r"""
int try_start(waydroid_hwc_composer_device_1* pdev) {
    const int ret = calibrate_display(pdev);
    ERROR_CLEANUP
    return ret;
}
int main() {
    for (bool bg : {false, true}) {
        for (bool ok : {false, true}) for (int error : {0, EAGAIN}) {
            struct display d{};
            auto* pdev = new waydroid_hwc_composer_device_1{&d};
            background = bg; configure_ok = ok; thread_error = error; trace.clear();
            int ret = try_start(pdev);
            if (!ok) {
                assert(ret == -ENODEV && trace == "cssf" && !d.wayland_thread);
            } else if (error) {
                assert(ret == -EAGAIN && trace == (bg ? "cwtssf" : "ctwssf") && !d.wayland_thread);
            } else {
                assert(ret == 0 && trace == (bg ? "cwt" : "ctv"));
                assert(bool(d.windows.current) == !bg);
                destroy_display(&d);
                assert(trace == (bg ? "cwtkj" : "ctvkj"));
                delete pdev;
            }
        }
    }
}
""".replace("ERROR_CLEANUP", error_cleanup)
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    src = root / "test.cpp"
    src.write_text(fake + calibrate + "\nvoid\n" + thread_cleanup + "\n" + main)
    exe = root / "test"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
