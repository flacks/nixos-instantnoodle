#include "phone-formats.h"
#include <assert.h>

int main(void)
{
    unsigned int n = 0;
    const struct phone_format *mode = phone_format_index(0, n++);
    assert(mode && mode == phone_format_size(0, 1280, 960));
    assert(phone_fps(mode, 0) == 15 && !phone_fps(mode, 1));
    const unsigned int candidates[][3] = {
        {1920, 1080, PHONE_FHD_FPS}, {3840, 2160, PHONE_UHD_FPS}
    };
    for (unsigned int i = 0; i < 2; ++i) {
        mode = phone_format_size(0, candidates[i][0], candidates[i][1]);
        if (candidates[i][2] == 0) {
            assert(!mode);
            continue;
        }
        assert(mode && phone_format_index(0, n++) == mode);
        assert(phone_fps(mode, 0) == 30);
        assert(phone_fps(mode, 1) == (mode->max_fps == 60 ? 60 : 0));
        assert(!phone_fps(mode, 2));
    }
#if PHONE_REAR_STILL
    mode = phone_format_index(0, n++);
    assert(mode && mode == phone_format_size(0, 3992, 3000));
    assert(phone_fps(mode, 0) == 15 && !phone_fps(mode, 1));
#else
    assert(!phone_format_size(0, 3992, 3000));
#endif
    assert(!phone_format_size(1, 3992, 3000));
    assert(!phone_format_index(0, n) && !phone_format_size(0, 1080, 1920));
    const unsigned int front[][3] = {
        {640, 480, 15}, {1280, 960, 15}, {1920, 1080, 30}, {2320, 1748, 30}
    };
    for (unsigned int i = 0; i < 4; ++i) {
        mode = phone_format_index(1, i);
        assert(mode && mode == phone_format_size(1, front[i][0], front[i][1]));
        assert(phone_fps(mode, 0) == front[i][2] && !phone_fps(mode, 1));
    }
    assert(!phone_format_index(1, 4) && !phone_format_size(1, 3840, 2160));
    assert(!phone_format_size(0, 2320, 1748));
    return 0;
}
