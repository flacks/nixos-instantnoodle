"""Exercise the actual live-window handshake with a delayed compositor."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

src = Path(sys.argv[1])
wl = (src / "wayland-hwc.cpp").read_text()
hwc = (src / "hwcomposer.cpp").read_text()


def function(text, name):
    begin = text.index(name)
    return text[begin:text.index("\n}", begin) + 2]


creation = function(wl, "window::create(struct display")
start = creation.index("window->async_configure =")
end = creation.index("    if (calibrating) {", start)
handshake = creation[start:end]
assert "if (!window->async_configure)" in creation[creation.index("window->background_pending = true;"):]
assert "wl_surface_attach(window->surface, window->bg_buffer" not in creation
assert "if (!window->configured)\n            continue;" in function(hwc, "static int hwc_set(")
layer = function(hwc, "int apply_hwc_layer_to_window(")
gate = layer[layer.index("if (!window->ready_for_layer()"):layer.index("buffer *buf")]
code = r"""
#include <cassert>
#include <string>
#include <atomic>
#include <cstdint>
struct procs { void (*invalidate)(const procs *); };
struct display { const struct procs* procs; int width=360, height=768, display=0; };
struct xdg_surface {};
struct window {
    struct display *display;
    std::string appID = "Waydroid";
    bool xdg_surface = true;
    std::atomic<bool> configured{false};
    bool async_configure=false, background_pending=false;
    int surface=0, bg_buffer=0, viewport=0;
    bool ready_for_layer();
};
struct layer { int acquireFenceFd; };
static std::string trace;
void close(int fd) { assert(fd==12); trace+='f'; }
void invalidate(const procs *) { trace+='i'; }
void xdg_surface_ack_configure(xdg_surface*, uint32_t) { trace+='a'; }
void wl_surface_commit(int) { trace+='c'; }
void wl_surface_attach(int,int,int,int) { trace+='b'; }
void wl_surface_damage(int,int,int,int,int) {}
int wl_fixed_from_int(int i) { return i; }
void wp_viewport_set_source(int,int,int,int,int) {}
void wp_viewport_set_destination(int,int,int) {}
void wl_shm_pool_destroy(int) {}
void munmap(int,int) {}
struct window *live;
int wl_display_roundtrip(int) {
    assert(!live->async_configure);
    trace+='r';
    live->configured=true;
    return 1;
}
""" + "void " + function(wl, "xdg_surface_handle_configure(void") + "\n" + function(
    wl, "bool window::ready_for_layer()") + """
window* start(window* window, bool calibrating) {
    live=window;
    auto display=window->display;
    int pool=0, shm_data=0;
""" + handshake + """
    return window;
}
int submit(window* window, layer *hwc_layer) {
""" + gate + r"""
    trace+='s';
    return 1;
}
int main() {
    procs p{invalidate};
    display d{&p};
    window w{&d};
    layer fence{12}, empty{-1};
    assert(start(&w,false)==&w);
    w.background_pending=true;
    for(int i=0; i<100; ++i) assert(!submit(&w,&empty));
    assert(!submit(&w,&fence));
    assert(trace=="cf");
    xdg_surface_handle_configure(&w,nullptr,1);
    assert(trace=="cfai");
    assert(submit(&w,&empty));
    xdg_surface_handle_configure(&w,nullptr,2);
    assert(submit(&w,&empty));
    assert(trace=="cfaibsas");
    trace.clear();
    window direct{&d};
    start(&direct,false);
    xdg_surface_handle_configure(&direct,nullptr,3);
    assert(submit(&direct,&empty));
    assert(trace=="cais");
    for(int i=0; i<4; ++i) {
        trace.clear();
        window other{&d};
        if(i==1) other.appID="test";
        if(i==2) other.xdg_surface=false;
        if(i==3) d.procs=nullptr;
        start(&other,i==0);
        assert(trace=="cr");
    }
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "test"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra",
                    "-Werror", "-x", "c++", "-", "-o", path], text=True, input=code, check=True)
    subprocess.run([path], timeout=5, check=True)
print("PASS: live full UI, deferred ACK, redraw, fences, direct surface and calibration")
