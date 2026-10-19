#include "control.h"
#include <cassert>
#include <cstring>
using namespace mobile_camera;
int main() {
    Packet request{}; request.sequence=17; request.mode=1; request.trigger=1;
    request.active_width=1280; request.active_height=960;
    request.width=320; request.height=240;
    assert(valid_request(request));
    auto response=request; response.ack=16; response.state=2;
    assert(!acknowledges(response,request));
    response.ack=17; assert(acknowledges(response,request));
    response.ack=0; assert(valid_reply(response,request));
    assert(!acknowledges(response,request));
    response.ack=17;
    response.sequence=18; assert(!acknowledges(response,request));
    request.mode=2; assert(!valid_request(request));
    request.mode=1; request.sequence=0; assert(!valid_request(request));
    request.sequence=17; request.reserved=1; assert(!valid_request(request));
    request.reserved=0; request.width=-1; assert(!valid_request(request));
    request.width=320; request.x=1300; assert(!valid_request(request));
    assert(sizeof(Packet)==64);
    assert(native_mode(4, 0) == 2); // Continuous by default.
    assert(native_mode(4, 1) == 1); // START in continuous mode locks using Auto.
    assert(native_mode(4, 2) == 2); // CANCEL returns to continuous AF.
    assert(native_mode(1, 2) == 1); // Auto CANCEL remains idle Auto.
    assert(native_mode(0, 1) == 0); // OFF never triggers the actuator.
}
