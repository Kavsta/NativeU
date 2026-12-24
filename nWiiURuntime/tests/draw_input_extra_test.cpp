// yoshiroll2: NWIIU_DRAW_INPUT_DUMP extra fields (runtime/draw_input_extra.h), synthetic inputs.
#include "runtime/draw_input_extra.h"
#include "test_support.h"

#include <cstdio>

namespace ie = nwii::runtime::inputextra;

int main() {
    nwii::runtime::LatteVertexInput a{};
    a.semantic = 0;
    a.buffer = 1;
    a.offset = 0x2C0;
    a.data_format = 0x23;
    a.num_format = 2;
    a.is_signed = true;
    a.endian = 2;
    nwii::runtime::LatteVertexInput b = a;
    b.semantic = 3;
    b.buffer = 2;
    b.offset = 12;
    b.is_signed = false;
    const nwii::runtime::LatteVertexInput list[] = {a, b};
    test::require(ie::inputs_json(list) == "[[0,1,704,35,2,1,2],[3,2,12,35,2,0,2]]",
                  "inputs json");
    test::require(ie::inputs_json({}) == "[]", "empty inputs");

    test::require(ie::fetch_shader_json(0x1000ABCDu, 64, 0x0123456789abcdefull) ==
                      "{\"addr\":\"1000ABCD\",\"size\":64,\"fnv\":\"0123456789abcdef\"}",
                  "fetch shader json");

    const ie::FetchBlockInfo fb[] = {{5, 0x20000000u, 65536, 1536, 1, true},
                                     {7, 0, 0, 0, 0, false}};
    test::require(ie::fetch_blocks_json(fb) ==
                      "[{\"b\":5,\"valid\":1,\"addr\":\"20000000\",\"size\":65536,\"copied\":1536,"
                      "\"fnv\":\"0000000000000001\"},{\"b\":7,\"valid\":0,\"addr\":\"00000000\","
                      "\"size\":0,\"copied\":0,\"fnv\":\"0000000000000000\"}]",
                  "fetch blocks json");

    nwii::runtime::Gx2StreamOutState so{};
    so.enabled = true;
    so.base[0] = 0x26DC0000u;
    so.size[0] = 0x10000;
    so.offset[0] = 12696;
    so.draw_mask = 1;
    test::require(ie::stream_out_json(so) ==
                      "{\"en\":1,\"mask\":1,\"buf\":[[\"26DC0000\",65536,12696],[\"00000000\",0,0],"
                      "[\"00000000\",0,0],[\"00000000\",0,0]]}",
                  "stream-out json");
    std::puts("draw_input_extra_test OK");
    return 0;
}
