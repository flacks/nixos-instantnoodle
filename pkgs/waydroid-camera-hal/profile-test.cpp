#include <cassert>
#include <iostream>
#if __has_include("profile.h")
#include "profile.h"
int main() {
    auto rear = mobile_camera::profile(42);
    auto front = mobile_camera::profile(43);
    assert(rear && !rear->front && rear->autofocus && rear->orientation == 90);
    assert(front && front->front && !front->autofocus && front->orientation == 90);
    assert(!mobile_camera::profile(0));
    using mobile_camera::Rect;
    auto region=mobile_camera::focus_region(1280,960,{320,240,640,480},Rect{8,0,7984,6000});
    assert(region && region->x==2004 && region->y==1500 && region->width==3992 && region->height==3000);
    auto clipped=mobile_camera::focus_region(1280,960,{-100,-100,200,200},Rect{8,0,7984,6000});
    assert(clipped && clipped->x==8 && clipped->y==0 && clipped->width==624 && clipped->height==625);
    assert(!mobile_camera::focus_region(0,960,{0,0,100,100},Rect{8,0,7984,6000}));
    assert(!mobile_camera::focus_region(1280,960,{1300,0,20,20},Rect{8,0,7984,6000}));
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
