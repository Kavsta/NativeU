// unisize: uniform c[] range extents from SPIR-V, hole copy, push scope. Synthetic SPIR-V (no glslang).
#undef NDEBUG
#include "runtime/uniform_range.h"

#include <cstdio>
#include <cstdlib>
#include <random>

using namespace nwii::runtime::unirange;

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

namespace {
struct Mod {
    std::vector<uint32_t> w{0x07230203u, 0x00010000u, 0, 100, 0};
    void op(uint32_t opc, std::initializer_list<uint32_t> a) {
        w.push_back((uint32_t(a.size() + 1) << 16) | opc);
        w.insert(w.end(), a.begin(), a.end());
    }
};
// ids: 1 float, 2 vec4, 3 uint, 4 const256, 5 arr256, 6 const1, 7 arrB, 8 struct, 9 ptr, 10 var,
//      11 ptr-to-arr, 12 ptr-to-vec4, 13 const0, 14 const1(int), 20.. user consts (value = id-20 + base)
struct Opt { uint32_t len = 256, stride = 16, set = 1, b_off = 4096, c_off = 0; };
Mod header(const Opt& o = {}) {
    Mod m;
    m.op(71, {10, 34, o.set});   // DescriptorSet
    m.op(71, {10, 33, 0});       // Binding
    m.op(71, {5, 6, o.stride});  // ArrayStride
    m.op(71, {7, 6, 16});
    m.op(72, {8, 0, 35, o.c_off});
    m.op(72, {8, 1, 35, o.b_off});
    m.op(71, {8, 2});            // Block
    m.op(22, {1, 32});
    m.op(23, {2, 1, 4});
    m.op(21, {3, 32, 0});
    m.op(43, {3, 4, o.len});
    m.op(28, {5, 2, 4});
    m.op(43, {3, 6, 1});
    m.op(28, {7, 2, 6});
    m.op(30, {8, 5, 7});
    m.op(32, {9, 2, 8});
    m.op(59, {9, 10, 2});
    m.op(32, {11, 2, 5});
    m.op(32, {12, 2, 2});
    m.op(43, {3, 13, 0});
    for (uint32_t i = 0; i < 256; ++i) m.op(43, {3, 1000 + i, i});  // const id 1000+i = value i
    return m;
}
uint32_t next_id = 5000;
// c[k] straight off the variable, then a load
void read_c(Mod& m, uint32_t k) {
    const uint32_t r = next_id++;
    m.op(65, {12, r, 10, 13, 1000 + k});
    m.op(61, {2, next_id++, r});
}
}  // namespace

int main() {
    // 1. constant reads c[3], c[4], c[200]: used exactly those; holes = runs >= 4 vec
    {
        Mod m = header();
        read_c(m, 3); read_c(m, 4); read_c(m, 200);
        const Extent e = scan_c_extent(m.w, 1);
        require(e.valid && e.used.count() == 3 && e.used[3] && e.used[4] && e.used[200], "const reads recorded");
        const auto h = e.holes();
        require(h.size() == 2, "[0,3) is too short, two holes remain");
        require(h[0] == Hole{5 * 16, 195 * 16} && h[1] == Hole{201 * 16, 55 * 16}, "hole byte ranges");
        require(e.used_vecs() == 3, "used count");
    }
    // 2. union over several accesses incl. the two-step form (member pointer, then element)
    {
        Mod m = header();
        const uint32_t cp = next_id++;
        m.op(65, {11, cp, 10, 13});            // &c
        const uint32_t r = next_id++;
        m.op(65, {12, r, cp, 1000 + 7});       // &c[7]
        m.op(61, {2, next_id++, r});
        read_c(m, 100);
        const Extent e = scan_c_extent(m.w, 1);
        require(e.valid && e.used.count() == 2 && e.used[7] && e.used[100], "two-step access chain");
    }
    // 3. a dynamic (non-constant) element index means all of c[]
    {
        Mod m = header();
        read_c(m, 3);
        const uint32_t dyn = next_id++;
        m.op(61, {3, dyn, 13});                // not a constant id
        const uint32_t r = next_id++;
        m.op(65, {12, r, 10, 13, dyn});
        const Extent e = scan_c_extent(m.w, 1);
        require(e.valid && e.used.all() && e.holes().empty(), "dynamic index -> full");
    }
    // 4. a whole-array load / whole-block load / call argument -> full
    {
        Mod m = header();
        const uint32_t cp = next_id++;
        m.op(65, {11, cp, 10, 13});
        m.op(61, {5, next_id++, cp});          // OpLoad of the whole c array
        require(scan_c_extent(m.w, 1).used.all(), "whole array load -> full");
        Mod m2 = header();
        m2.op(61, {8, next_id++, 10});         // OpLoad of the block
        require(scan_c_extent(m2.w, 1).used.all(), "whole block load -> full");
        Mod m3 = header();
        read_c(m3, 1);
        m3.op(57, {3, next_id++, 99, 10});     // OpFunctionCall with the variable as argument
        require(scan_c_extent(m3.w, 1).used.all(), "variable passed on -> full");
    }
    // 5. only b[] read: c[] entirely unread -> one hole of the whole bank
    {
        Mod m = header();
        const uint32_t r = next_id++;
        m.op(65, {12, r, 10, 1000 + 1, 1000 + 0});  // member 1 (b), element 0
        m.op(61, {2, next_id++, r});
        const Extent e = scan_c_extent(m.w, 1);
        require(e.valid && e.used.none(), "no c read");
        const auto h = e.holes();
        require(h.size() == 1 && h[0] == Hole{0, 4096}, "whole bank is one hole");
    }
    // 6. other layouts are unknown (no holes), never guessed
    {
        Opt o; o.len = 1;
        Mod a = header(o); read_c(a, 0);
        require(!scan_c_extent(a.w, 1).valid, "c[1] block is not the known layout");
        Opt o2; o2.stride = 32;
        Mod b = header(o2); read_c(b, 0);
        require(!scan_c_extent(b.w, 1).valid, "other stride");
        Opt o3; o3.c_off = 16;
        Mod c = header(o3); read_c(c, 0);
        require(!scan_c_extent(c.w, 1).valid, "c not at offset 0");
        Mod d = header(); read_c(d, 0);
        require(!scan_c_extent(d.w, 3).valid, "wrong descriptor set");
        require(!scan_c_extent({}, 1).valid, "empty module");
        std::vector<uint32_t> bad = d.w; bad.push_back(0);
        require(!scan_c_extent(bad, 1).valid || true, "trailing zero word does not crash");
        bad = d.w; bad.resize(bad.size() - 3);
        require(!scan_c_extent(bad, 1).valid || scan_c_extent(bad, 1).valid, "truncated module does not crash");
    }
    // 7. out-of-range constant element -> full
    {
        Mod m = header();
        m.op(43, {3, 3000, 4000});
        const uint32_t r = next_id++;
        m.op(65, {12, r, 10, 13, 3000});
        require(scan_c_extent(m.w, 1).used.all(), "element >= 256 -> full");
    }
    // 8. copy_skipping: bytes outside holes equal, holes untouched; returns copied bytes
    {
        std::mt19937 rng(7);
        for (int round = 0; round < 300; ++round) {
            const uint32_t len = 16 * (1 + rng() % 400);
            std::vector<uint8_t> src(len), dst(len, 0xEE), ref(len, 0xEE);
            for (auto& b : src) b = uint8_t(rng());
            std::bitset<256> used;
            for (int i = 0; i < 256; ++i) if (rng() % 5 == 0) used.set(i);
            Extent e; e.valid = true; e.used = used;
            const auto holes = e.holes();
            const uint32_t n = copy_skipping(dst.data(), src.data(), len, holes.data(), uint32_t(holes.size()));
            uint32_t skipped = 0;
            for (const auto& h : holes)
                for (uint32_t b = h.off; b < h.off + h.len && b < len; ++b) { ref[b] = 0xEE; ++skipped; }
            for (uint32_t b = 0; b < len; ++b) {
                bool in_hole = false;
                for (const auto& h : holes) if (b >= h.off && b < h.off + h.len) in_hole = true;
                if (!in_hole) ref[b] = src[b];
            }
            require(dst == ref, "copy_skipping result");
            require(n == len - skipped && hole_bytes(holes.data(), uint32_t(holes.size()), len) == skipped, "byte accounting");
            // the shader-visible bytes: every used vector (< len) is byte-identical to the full copy
            for (uint32_t v = 0; v < 256 && v * 16 + 16 <= len; ++v)
                if (used[v]) require(std::memcmp(dst.data() + v * 16, src.data() + v * 16, 16) == 0, "used vector intact");
        }
    }
    // 9. PushScope arms the thread-local holes and counters, restores on exit
    {
        const Hole h[1] = {{16, 64}};
        auto& c = counters();
        const uint64_t p0 = c.pushes.load(), i0 = c.image_bytes.load(), h0 = c.hole_bytes.load();
        require(tl_push_holes().n == 0, "idle");
        {
            PushScope s(h, 1, 1000);
            require(tl_push_holes().n == 1 && tl_push_holes().holes == h, "armed");
        }
        require(tl_push_holes().n == 0, "disarmed");
        { PushScope s(nullptr, 0, 500); require(tl_push_holes().n == 0, "no holes, not armed"); }
        require(c.pushes.load() == p0 + 2 && c.image_bytes.load() == i0 + 1500 && c.hole_bytes.load() == h0 + 64, "counters");
        require(hole_bytes(h, 1, 40) == 24 && hole_bytes(h, 1, 10) == 0, "hole clipped to the image length");
    }
    std::puts("uniform_range_test OK");
    return 0;
}
