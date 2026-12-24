// nxL1B: KeyLess must order exactly like std::less (synthetic keys only).
#include "runtime/gx2_draw_prep.h"
#include "runtime/gx2_rt_sample.h"
#include "runtime/key_less.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <map>
#include <random>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace {
using nwii::runtime::Gx2RtKey;
using nwii::runtime::KeyLess;
using nwii::runtime::drawprep::StreamKey;

std::mt19937 rng(0x4B455953);

// Few distinct values, so equal prefixes and fully equal keys are common; the
// large ones catch a signed or truncating compare.
uint32_t word() {
    constexpr uint32_t v[]{0, 1, 2, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF};
    return v[rng() % 6];
}
uint64_t wide() {
    constexpr uint64_t v[]{0, 1, 0x100000000ull, 0x8000000000000000ull, ~0ull};
    return v[rng() % 5];
}
Gx2RtKey surface() {
    Gx2RtKey k{};
    for (auto& w : k) w = rng() % 4 ? 1u : word();
    return k;
}

template <class Make>
void check(Make make, const char* what) {
    using Key = decltype(make());
    const std::less<Key> less;
    const KeyLess fast;
    std::set<Key> expected;
    std::set<Key, KeyLess> got;
    int equal = 0;
    for (int i = 0; i < 20000; ++i) {
        const Key a = make();
        const Key b = i % 16 == 0 ? a : make();
        equal += a == b;
        test::require(fast(a, b) == less(a, b) && fast(b, a) == less(b, a), what);
        const int c = nwii::runtime::key_compare(a, b);
        test::require((c < 0) == less(a, b) && (c > 0) == less(b, a) && (c == 0) == (a == b), what);
        if (i < 2000) {
            expected.insert(a);
            got.insert(a);
        }
        test::require((got.find(b) != got.end()) == (expected.count(b) != 0), what);
    }
    test::require(equal >= 1000, what);
    test::require(std::vector<Key>(expected.begin(), expected.end()) ==
                      std::vector<Key>(got.begin(), got.end()),
                  what);
}

void test_composite_keys_match_std_less() {
    using Texture = std::pair<Gx2RtKey, uint32_t>;
    check([] { return surface(); }, "surface key");
    check([] { return Texture{surface(), word()}; }, "texture key");
    check([] { return std::tuple{surface(), word(), word()}; }, "depth map key");
    check([] { return std::tuple{surface(), word(), rng() % 2 != 0}; }, "layered target key");
    check([] { return std::tuple{Texture{surface(), word()}, word(), word(), word()}; },
          "cube texture key");
    check([] { return std::pair{word(), word()}; }, "u32 pair");
    check([] { return std::pair{wide(), wide()}; }, "u64 pair");
    check(
        [] {
            std::array<uint32_t, 7> state{};
            for (auto& w : state) w = rng() % 4 ? 0u : word();
            return std::tuple{word(), word(), word(), wide(), wide(), word(), state};
        },
        "pipeline key");
}

void test_stream_key_order() {
    const auto make = [] {
        StreamKey k;
        for (uint32_t* f : {&k.address, &k.stride, &k.offset, &k.data_format, &k.endian,
                            &k.num_format, &k.is_signed, &k.first, &k.count, &k.available}) {
            *f = rng() % 4 ? 1u : word();
        }
        return k;
    };
    for (int i = 0; i < 20000; ++i) {
        const StreamKey a = make();
        const StreamKey b = i % 16 == 0 ? a : make();
        test::require((a < b) == (a.tuple() < b.tuple()) && (b < a) == (b.tuple() < a.tuple()),
                      "stream key");
    }
}

// The upper bound of rt_first_layer is inclusive.
void test_first_layer_range() {
    const Gx2RtKey base{0xF4000000, 64, 64, 0x1A, 0x4000, 4, 0, 64};
    for (uint32_t face = 0; face < 6; ++face) {
        std::map<Gx2RtKey, int, KeyLess> targets{{base, 0},
                                                  {nwii::runtime::rt_face_key(base, face), 1}};
        for (uint32_t layers = 1; layers <= 6; ++layers) {
            const auto it = nwii::runtime::rt_first_layer(targets, base, layers);
            test::require((it != targets.end()) == (face < layers), "first layer range");
        }
    }
}
}  // namespace

int main() {
    test_composite_keys_match_std_less();
    test_stream_key_order();
    test_first_layer_range();
    return 0;
}
