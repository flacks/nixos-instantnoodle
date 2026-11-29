"""Run the actual Wayland scaling callbacks against a single changing output."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]).read_text()


def function(name):
    start = source.rindex("static ", 0, source.index(f"{name}("))
    end = source.index("\n}", start) + 2
    return source[start:end]


callbacks = "\n".join(function(name) for name in (
    "host_density", "publish_display_scale", "update_display_scale",
    "output_handle_scale", "fractional_scale_handle_preferred_scale",
))
code = r"""
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
using std::lround;
struct wl_output {};
struct wp_fractional_scale_v1 {};
struct display {
    int width = 0, height = 0;
    std::atomic<double> scale{1.0};
    bool has_preferred_scale = false, viewporter = true;
};
std::map<std::string, std::string> properties;
void property_set(const char *key, const char *value) { properties[key] = value; }
int hotplugs = 0;
void do_hotplug(display *) { ++hotplugs; }
""" + callbacks + r"""
int main() {
    display d;
    output_handle_scale(&d, nullptr, 2);
    assert(d.scale == 2 && hotplugs == 0);
    d.width = 540;
    d.height = 1153;
    for (int s : {1, 3, 2}) {
        output_handle_scale(&d, nullptr, s);
        assert(d.scale == s && properties["waydroid.host_density"] == std::to_string(180*s));
    }
    for (unsigned units : {240u, 120u, 360u, 180u, 270u, 240u}) {
        fractional_scale_handle_preferred_scale(&d, nullptr, units);
        auto previous = hotplugs;
        output_handle_scale(&d, nullptr, 3);
        fractional_scale_handle_preferred_scale(&d, nullptr, units);
        assert(hotplugs == previous && d.scale == units/120.0);
        assert(properties["waydroid.host_density"] == std::to_string(lround(180*d.scale)));
    }
    fractional_scale_handle_preferred_scale(&d, nullptr, 0);
    assert(d.scale == 2);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp) / "test"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-x", "c++",
                    "-", "-o", out], input=code, text=True, check=True)
    subprocess.run([out], check=True)
