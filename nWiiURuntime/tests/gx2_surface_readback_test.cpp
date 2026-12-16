#include "runtime/gx2_surface_readback.h"
#include "test_support.h"

namespace {
using namespace nwii::runtime;

constexpr Gx2RtKey kScene{0xF4000800, 1280, 720, 0x1A, 0x384000, 1, 0, 1280};
constexpr Gx2RtKey kBloom{0xF5000000, 640, 360, 0x1A, 0xE1000, 1, 0, 640};
constexpr Gx2RtKey kUntouched{0xF6000000, 640, 360, 0x1A, 0xE1000, 1, 0, 640};

void test_policy_parsing() {
    test::require(parse_readback_policy(nullptr) == ReadbackPolicy::never, "unset");
    test::require(parse_readback_policy("") == ReadbackPolicy::never, "empty");
    test::require(parse_readback_policy("0") == ReadbackPolicy::never, "0");
    test::require(parse_readback_policy("never") == ReadbackPolicy::never, "never");
    test::require(parse_readback_policy("invalidate") == ReadbackPolicy::invalidate,
                  "invalidate");
    test::require(parse_readback_policy("always") == ReadbackPolicy::always, "always");
    test::require(parse_readback_policy("bogus") == ReadbackPolicy::never,
                  "unknown value is the safe default");
}

void test_signal_modes() {
    constexpr auto inv = ReadbackPolicy::invalidate;
    test::require(invalidate_signals_readback(inv, kInvalidateCpu | kInvalidateColorBuffer),
                  "CPU|COLOR_BUFFER signals");
    test::require(invalidate_signals_readback(inv, kInvalidateCpu | kInvalidateDepthBuffer),
                  "CPU|DEPTH_BUFFER signals");
    test::require(invalidate_signals_readback(inv, kInvalidateCpu | kInvalidateTexture),
                  "CPU|TEXTURE signals");
    test::require(!invalidate_signals_readback(inv, kInvalidateColorBuffer),
                  "GPU-only colour flush is not a CPU read");
    test::require(!invalidate_signals_readback(inv, kInvalidateCpu),
                  "CPU cache flush alone carries no surface");
    test::require(!invalidate_signals_readback(inv, kInvalidateTexture),
                  "texture cache invalidate before sampling is not a CPU read");
    test::require(invalidate_signals_readback(ReadbackPolicy::always, kInvalidateColorBuffer),
                  "always: any surface invalidate");
    test::require(!invalidate_signals_readback(ReadbackPolicy::never,
                                               kInvalidateCpu | kInvalidateColorBuffer),
                  "never ignores everything");
}

void test_readback_request() {
    constexpr auto inv = ReadbackPolicy::invalidate;
    constexpr auto always = ReadbackPolicy::always;
    constexpr uint32_t cpu = kInvalidateCpu;
    for (const auto bit : {kInvalidateTexture, kInvalidateColorBuffer, kInvalidateDepthBuffer}) {
        test::require(!readback_request_possible(inv, bit, 4096), "non-CPU surface update");
        test::require(!readback_request_possible(inv, bit | cpu, 0), "zero bytes");
        test::require(readback_request_possible(inv, bit | cpu, 1), "one-byte overlap may matter");
        test::require(readback_request_possible(inv, bit | cpu, ~0u), "full range keeps ordering");
        test::require(readback_request_possible(always, bit, 1), "always includes surface-only mode");
    }
    test::require(!readback_request_possible(inv, cpu, ~0u), "CPU only has no surface");
    test::require(!readback_request_possible(ReadbackPolicy::never, ~0u, ~0u), "disabled");
}

void test_array_readback() {
    constexpr Gx2RtKey key{0x10000, 64, 64, 7, 0xA000, 4, 0x100, 64, 3};
    constexpr auto mode = kInvalidateCpu | kInvalidateTexture;
    SurfaceCache cache;
    cache.on_gpu_write(key, 1, kRoleColor, 5);
    auto layer = readback_range(key, *cache.find(key));
    test::require(layer && layer->image == 0x14000 && layer->size == 0x2000 &&
                  layer->swizzle == 0x500, "use the selected layer's bytes and bank rotation");
    const auto first = rt_face_key(key, 0);
    cache.on_gpu_write(first, 2, kRoleColor, 5);
    auto keys = readback_set(cache, ReadbackPolicy::invalidate, mode, 0x13fff, 2);
    test::require(keys.size() == 1 && keys.front() == key, "partial read excludes other slices");
    cache.on_readback(key);
    keys = readback_set(cache, ReadbackPolicy::invalidate, mode, 0, ~0u);
    test::require(keys.size() == 1 && keys.front() == first, "only read layer becomes guest-valid");
    for (auto count : {0u, 2u, 7u, 4096u}) {
        cache.on_gpu_write(key, 3, kRoleColor, count);
        test::require(!readback_range(key, *cache.find(key)), "unknown or invalid layer layout");
    }
}

void test_pending_clear_readback() {
    SurfaceCache cache;
    constexpr auto inv = ReadbackPolicy::invalidate;
    constexpr uint32_t mode = kInvalidateCpu | kInvalidateColorBuffer;
    auto mask = kBloom;
    std::get<3>(mask) = 7;
    cache.on_gpu_write(kScene, 1, kRoleColor);
    cache.on_gpu_write(mask, 1, kRoleColor);
    cache.on_readback(mask);
    const auto order = cache.find(mask)->write_order;
    cache.on_pending_clear(mask);
    cache.on_pending_clear(kUntouched);
    test::require(cache.find(mask)->write_order == order && !cache.find(kUntouched),
                  "pending clear preserves scan ordering and does not create targets");
    auto keys = readback_set(cache, inv, mode, 0, ~0u);
    test::require(keys.size() == 2, "both stale after draw and deferred clear");
    for (const auto& k : keys) {
        if (readback_format_allowed("1,7", std::get<3>(k))) cache.on_readback(k);
    }
    keys = readback_set(cache, inv, mode, 0, ~0u);
    test::require(keys.size() == 1 && keys.front() == kScene, "filtered read keeps other format stale");
    cache.on_pending_clear(mask);
    keys = readback_set(cache, inv, mode, std::get<0>(mask) - 1, 2);
    test::require(keys.size() == 1 && keys.front() == mask, "immediate partial CPU read after clear");
}

void test_readback_set_sequences() {
    SurfaceCache cache;
    cache.on_gpu_write(kScene, 1, kRoleColor);
    cache.on_gpu_write(kBloom, 1, kRoleColor);
    cache.touch(kUntouched);  // guest-only
    constexpr uint32_t mode = kInvalidateCpu | kInvalidateColorBuffer;

    test::require(readback_set(cache, ReadbackPolicy::never, mode, 0xF4000800, 0x1000).empty(),
                  "default policy reads nothing back");
    auto set = readback_set(cache, ReadbackPolicy::invalidate, mode, 0xF4000800, 0x1000);
    test::require(set.size() == 1 && set[0] == kScene,
                  "only the surface overlapping the range is read back");
    set = readback_set(cache, ReadbackPolicy::invalidate, mode, 0xF3FFF000, 0x1000);
    test::require(set.empty(), "range ending at the image start does not overlap");
    set = readback_set(cache, ReadbackPolicy::invalidate, mode, 0, 0xFFFFFFFFu);
    test::require(set.size() == 2, "full-range sentinel reads back every GPU surface, not guest-only ones");
    test::require(readback_set(cache, ReadbackPolicy::invalidate, mode, 0xF4000800, 0).empty(),
                  "size 0 carries no range");
    cache.on_readback(kScene);
    set = readback_set(cache, ReadbackPolicy::invalidate, mode, 0, 0xFFFFFFFFu);
    test::require(set.size() == 1 && set[0] == kBloom,
                  "a surface already read back is not read back again");
    cache.on_gpu_write(kScene, 2, kRoleColor);
    set = readback_set(cache, ReadbackPolicy::invalidate, mode, 0, 0xFFFFFFFFu);
    test::require(set.size() == 2, "rendering again re-arms the readback");
}

void test_encode_linear_rgba8() {
    // 2x2 RGBA8, linear 2-pixel pitch
    const uint8_t rgba[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    std::vector<uint8_t> out(16, 0xEE);
    const auto linear = [](uint32_t x, uint32_t y, uint32_t bpe) {
        return (size_t{y} * 2 + x) * bpe;
    };
    test::require(encode_surface_pixels(rgba, 2, 2, 0x1A, out, linear), "encodes");
    test::require(out[0] == 1 && out[3] == 4 && out[12] == 13 && out[15] == 16,
                  "RGBA order for 0x1A");
    std::vector<uint8_t> bgra(16, 0);
    test::require(encode_surface_pixels(rgba, 2, 2, 0x19, bgra, linear), "encodes 0x19");
    test::require(bgra[0] == 3 && bgra[2] == 1 && bgra[1] == 2 && bgra[3] == 4,
                  "0x19 swaps R and B like the CPU clear path");
    std::vector<uint8_t> rg(8, 0);
    test::require(encode_surface_pixels(rgba, 2, 2, 0x07, rg, linear), "encodes RG8");
    test::require(rg[0] == 1 && rg[1] == 2 && rg[2] == 5 && rg[3] == 6, "RG8 keeps R,G");
}

void test_encode_rejects() {
    const uint8_t rgba[16] = {};
    std::vector<uint8_t> out(16);
    const auto linear = [](uint32_t x, uint32_t y, uint32_t bpe) {
        return (size_t{y} * 2 + x) * bpe;
    };
    test::require(!encode_surface_pixels(rgba, 2, 2, 0x816, out, linear),
                  "HDR format is unsupported");
    test::require(readback_bytes_per_element(0x80E) == 0, "R32F unsupported");
    std::vector<uint8_t> small(8);
    test::require(!encode_surface_pixels(rgba, 2, 2, 0x1A, small, linear),
                  "an image smaller than the surface is rejected, not overrun");
}
void test_format_filter() {
    test::require(readback_format_allowed("1+7", 0x07) && readback_format_allowed("1+7", 0x01) &&
                      !readback_format_allowed("1+7", 0x19), "+ separates ids too");
    test::require(readback_format_allowed(nullptr, 0x19) && readback_format_allowed("", 0x07),
                  "no list: every format");
    test::require(readback_format_allowed("1,7", 0x07) && readback_format_allowed("1,7", 0x01) &&
                      !readback_format_allowed("1,7", 0x19),
                  "list restricts to R8 and RG8");
    test::require(readback_format_allowed("1a", 0x1A) && !readback_format_allowed("1a", 0x01),
                  "hex multi-digit id, no prefix match");
    test::require(readback_format_allowed("7", 0x207) && !readback_format_allowed("x,", 0x07),
                  "high format bits ignored; junk matches nothing");
}
}  // namespace

int main() {
    test_format_filter();
    test_policy_parsing();
    test_signal_modes();
    test_readback_request();
    test_array_readback();
    test_pending_clear_readback();
    test_readback_set_sequences();
    test_encode_linear_rgba8();
    test_encode_rejects();
    return 0;
}
