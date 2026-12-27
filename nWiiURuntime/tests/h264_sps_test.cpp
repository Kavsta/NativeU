// pmnx: SPS picture size for the blank-frame H.264 path (Switch has no decoder).
#include "runtime/h264_sps.h"

#include <cstdio>
#include <vector>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

int main() {
    using namespace nwii::runtime::h264sps;
    // 1280x720 High profile SPS (VideoToolbox encoder output, also the H.264 prewarm's SPS)
    const std::vector<uint8_t> sps720{0x27, 0x64, 0x00, 0x1F, 0xAC, 0x56, 0x50, 0x14, 0x01, 0x6E, 0x40};
    auto s = parse_sps_nal(sps720);
    CHECK(s && s->width == 1280 && s->height == 720);
    // 1920x1080 High profile (1088 coded, cropped by 8) with emulation-prevention bytes, in an Annex B stream
    // with an AUD in front and a PPS + slice after it.
    const std::vector<uint8_t> stream{
        0, 0, 0, 1, 0x09, 0xF0,
        0, 0, 0, 1, 0x67, 0x64, 0x00, 0x28, 0xAC, 0xD9, 0x40, 0x78, 0x02, 0x27, 0xE5, 0xC0, 0x44, 0x00, 0x00, 0x03,
        0x00, 0x04, 0x00, 0x00, 0x03, 0x00, 0xF0, 0x3C, 0x60, 0xC6, 0x58,
        0, 0, 1, 0x68, 0xEB, 0xE3, 0xCB, 0x22, 0xC0,
        0, 0, 1, 0x65, 0x88, 0x84, 0x00};
    s = find_size(stream);
    CHECK(s && s->width == 1920 && s->height == 1080);
    // no SPS -> nothing
    const std::vector<uint8_t> slice_only{0, 0, 1, 0x65, 0x88, 0x84, 0x00, 0x33};
    CHECK(!find_size(slice_only));
    // truncated SPS -> nothing (no read past the end)
    const std::vector<uint8_t> cut{0, 0, 1, 0x67, 0x64, 0x00};
    CHECK(!find_size(cut));
    CHECK(output_pitch(1280) == 1280 && output_pitch(1920) == 2048 && output_pitch(854) == 1024);
    if (g_failures == 0) std::printf("h264_sps_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
