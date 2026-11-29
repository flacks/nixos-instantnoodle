// Exercise the front relay's MJPEG decode and Camera2 point-sampled SD output.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <jpeglib.h>
#include <libyuv/convert.h>
#include <libyuv/scale.h>

int main() {
    constexpr int sw = 1280, sh = 960, w = 640, h = 480;
    jpeg_compress_struct jpeg{};
    jpeg_error_mgr error{};
    jpeg.err = jpeg_std_error(&error);
    jpeg_create_compress(&jpeg);
    unsigned char* encoded = nullptr;
    unsigned long bytes = 0;
    jpeg_mem_dest(&jpeg, &encoded, &bytes);
    jpeg.image_width = sw;
    jpeg.image_height = sh;
    jpeg.input_components = 3;
    jpeg.in_color_space = JCS_YCbCr;
    jpeg_set_defaults(&jpeg);
    jpeg_set_quality(&jpeg, 95, TRUE);
    jpeg_start_compress(&jpeg, TRUE);
    std::vector<uint8_t> row(sw * 3);
    while (jpeg.next_scanline < sh) {
        for (int x = 0; x < sw; ++x) {
            row[x * 3] = jpeg.next_scanline < sh / 2 ? 40 : 200;
            row[x * 3 + 1] = x < sw / 2 ? 64 : 192;
            row[x * 3 + 2] = x < sw / 2 ? 208 : 48;
        }
        JSAMPROW scan = row.data();
        assert(jpeg_write_scanlines(&jpeg, &scan, 1) == 1);
    }
    jpeg_finish_compress(&jpeg);
    jpeg_destroy_compress(&jpeg);
    std::vector<uint8_t> y(sw * sh), u(y.size() / 4), v(u.size());
    assert(libyuv::MJPGToI420(encoded, bytes, y.data(), sw, u.data(), sw / 2, v.data(), sw / 2,
            sw, sh, sw, sh) == 0);
    free(encoded);
    std::vector<uint8_t> sy((w + 8) * h, 255), su((w / 2 + 8) * h / 2, 255), sv = su;
    assert(libyuv::I420Scale(y.data(), sw, u.data(), sw / 2, v.data(), sw / 2, sw, sh,
            sy.data(), w + 8, su.data(), w / 2 + 8, sv.data(), w / 2 + 8, w, h, libyuv::kFilterNone) == 0);
    for (int x : {w / 4, 3 * w / 4}) {
        for (int r : {h / 4, 3 * h / 4}) {
            int c = (r / 2) * (w / 2 + 8) + x / 2;
            assert(std::abs(sy[r * (w + 8) + x] - (r < h / 2 ? 40 : 200)) <= 2);
            assert(std::abs(su[c] - (x < w / 2 ? 64 : 192)) <= 2);
            assert(std::abs(sv[c] - (x < w / 2 ? 208 : 48)) <= 2);
            assert(sy[r * (w + 8) + w] == 255 && su[(r / 2) * (w / 2 + 8) + w / 2] == 255);
        }
    }
}
