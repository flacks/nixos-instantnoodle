#include "phone-formats.h"
#include <assert.h>

int main(void)
{
    unsigned int n = 0;
    const struct phone_format *mode = phone_format_index(n++);
    assert(mode && mode == phone_format_size(1280, 960));
    assert(phone_fps(mode, 0) == 15 && !phone_fps(mode, 1));
    const unsigned int candidates[][3] = {
        {1920, 1080, PHONE_FHD_FPS}, {3840, 2160, PHONE_UHD_FPS}
    };
    for (unsigned int i = 0; i < 2; ++i) {
        mode = phone_format_size(candidates[i][0], candidates[i][1]);
        if (candidates[i][2] == 0) {
            assert(!mode);
            continue;
        }
        assert(mode && phone_format_index(n++) == mode);
        assert(phone_fps(mode, 0) == 30);
        assert(phone_fps(mode, 1) == (mode->max_fps == 60 ? 60 : 0));
        assert(!phone_fps(mode, 2));
    }
    assert(!phone_format_index(n) && !phone_format_size(1080, 1920));
    return 0;
}
