#include <cassert>
#include <iostream>
#include <vector>
#if __has_include("profile.h")
#include "profile.h"
int main() {
    auto rear = mobile_camera::profile(42);
    auto front = mobile_camera::profile(43);
    assert(rear && !rear->front && rear->autofocus && rear->orientation == 90);
    assert(front && front->front && !front->autofocus && front->orientation == 90);
    assert(rear->focal_length_mm == 4.745f && rear->f_number == 1.75f);
    assert(front->focal_length_mm == 3.74f && front->f_number == 2.45f);
    assert(!mobile_camera::profile(0));
    struct Rate { uint32_t durationNumerator, durationDenominator; };
    struct Format { uint32_t fourcc, width, height; std::vector<Rate> frameRates; };
    std::vector<Format> modes{{V4L2_PIX_FMT_MJPEG, 1280, 960, {{1, 15}}}};
    assert(mobile_camera::needs_front_sd_output(true, modes));
    assert(!mobile_camera::needs_front_sd_output(false, modes));
    modes[0].frameRates = {{1, 10}};
    assert(!mobile_camera::needs_front_sd_output(true, modes));
    modes[0].frameRates = {{2, 30}};
    modes[0].fourcc = V4L2_PIX_FMT_NV12;
    assert(!mobile_camera::needs_front_sd_output(true, modes));
    modes[0].fourcc = V4L2_PIX_FMT_MJPEG;
    modes.push_back({V4L2_PIX_FMT_MJPEG, 640, 480, {{1, 15}}});
    assert(!mobile_camera::needs_front_sd_output(true, modes));
    using mobile_camera::Rect;
    const Rect native{8, 0, 7984, 6000};
    auto region = mobile_camera::focus_region(1280, 960, {320, 240, 640, 480}, native, 1280, 960);
    assert(region && region->x==2004 && region->y==1500 && region->width==3992 && region->height==3000);
    auto clipped = mobile_camera::focus_region(1280, 960, {-100, -100, 200, 200}, native, 1280, 960);
    assert(clipped && clipped->x==8 && clipped->y==0 && clipped->width==624 && clipped->height==625);
    assert(!mobile_camera::focus_region(0, 960, {0, 0, 100, 100}, native, 1280, 960));
    assert(!mobile_camera::focus_region(1280, 960, {1300, 0, 20, 20}, native, 1280, 960));
    // CameraX places a 4:3 preview in the center 2880x2160 of the
    // advertised 3840x2160 array. The relay delivers the full sensor field.
    auto photo = mobile_camera::focus_region(3840, 2160, {835, 900, 640, 360}, native, 1280, 960);
    assert(photo && photo->x == 992 && photo->width == 1775 && photo->y == 2500 && photo->height == 1000);
    auto edge = mobile_camera::focus_region(3840, 2160, {320, 0, 320, 360}, native, 1280, 960);
    assert(edge && edge->x == 8 && edge->width == 444);
    assert(!mobile_camera::focus_region(3840, 2160, {0, 0, 320, 360}, native, 1280, 960));
    auto wide = mobile_camera::focus_region(3840, 2160, {960, 540, 1920, 1080},
                                          {160, 840, 7680, 4320}, 1920, 1080);
    assert(wide && wide->x == 2080 && wide->y == 1920 && wide->width == 3840 && wide->height == 2160);
    auto letterbox = mobile_camera::focus_region(1280, 960, {0, 120, 1280, 720},
                                               {160, 840, 7680, 4320}, 1920, 1080);
    assert(letterbox && letterbox->x == 160 && letterbox->y == 840 &&
           letterbox->width == 7680 && letterbox->height == 4320);
    assert(!mobile_camera::focus_region(1280, 960, {0, 0, 100, 100}, native, 0, 960));
    assert(mobile_camera::af_state(1,true,false,2)==3); // stale focused metadata cannot complete a new tap
    assert(mobile_camera::af_state(1,true,true,2)==4);
    assert(mobile_camera::af_state(1,true,true,3)==5);
    assert(mobile_camera::af_state(4,false,true,1)==1);
    assert(mobile_camera::af_state(4,false,true,2)==2);
    assert(mobile_camera::af_state(0,false,true,2)==0);
    std::cout << "Camera profile checks passed\n";
}
#else
int main() { std::cerr << "Two-camera profiles are missing\n"; return 1; }
#endif
