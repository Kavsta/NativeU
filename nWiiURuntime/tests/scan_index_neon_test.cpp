// nxcapdiet commit 1, NWIIU_NX_SCAN_NEON: the NEON index min / max kernel equals
// the scalar loop on random buffers (all index layouts, counts 0..4099, every
// tail length, unaligned starts, min and max at every lane position), and
// scan_index_range under each mode equals drawprep::read_indices_impl (base
// vertex wrap included). Negative control: a kernel that drops its tail is caught.
#include "runtime/scan_neon.h"
#include "runtime/snap_plan.h"
#include "test_support.h"

#include <cstdio>
#include <vector>

namespace sn = nwii::runtime::scanneon;
namespace rt = nwii::runtime::rthread;
namespace drawprep = nwii::runtime::drawprep;

namespace {
uint32_t g_seed = 0x5eed1234u;
uint32_t next() {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}
constexpr uint32_t kTypes[] = {0, 4, 1, 2};
uint32_t isize(uint32_t t) { return sn::is_u16(t) ? 2 : 4; }

// Writes index value v at position i of layout t.
void put(uint8_t* p, uint32_t t, uint32_t i, uint32_t v) {
    if (sn::is_u16(t)) {
        uint16_t w = static_cast<uint16_t>(v);
        if (t == 4) w = static_cast<uint16_t>(w << 8 | w >> 8);
        std::memcpy(p + 2 * i, &w, 2);
    } else {
        if (t != 1) v = __builtin_bswap32(v);
        std::memcpy(p + 4 * i, &v, 4);
    }
}

// Negative control: the kernel with its scalar tail dropped.
sn::MinMax neon_no_tail(uint32_t t, const uint8_t* p, uint32_t n) {
    const uint32_t lanes = sn::is_u16(t) ? 8 : 4;
    return sn::neon(t, p, n - n % lanes);
}

template <class Kernel>
uint32_t random_mismatches(Kernel kernel, int rounds) {
    std::vector<uint8_t> buf;
    uint32_t bad = 0;
    for (int r = 0; r < rounds; ++r) {
        const uint32_t t = kTypes[r % 4];
        uint32_t n;
        switch (r % 5) {
            case 0: n = next() % 4100; break;           // counts 0..4099
            case 1: n = static_cast<uint32_t>(r % 70); break;  // every short length / tail
            case 2: n = 32 * (1 + next() % 40) + r % 32; break;  // full blocks + each tail
            default: n = next() % 300; break;
        }
        const uint32_t misalign = next() % 16;  // unaligned starts
        buf.assign(misalign + size_t{n} * isize(t) + 16, 0);
        uint8_t* p = buf.data() + misalign;
        // values: full-range noise, or a narrow band so min/max sit at one position
        const bool narrow = (r & 8) != 0;
        for (uint32_t i = 0; i < n; ++i) put(p, t, i, narrow ? 1000 + next() % 50 : next());
        if (narrow && n != 0) {
            put(p, t, next() % n, 3);           // single minimum at a random position
            put(p, t, next() % n, 0xFFFFFFF0u);  // single maximum (0xFFF0 for u16)
        }
        if (!(kernel(t, p, n) == sn::scalar(t, p, n))) ++bad;
    }
    return bad;
}
}  // namespace

static void test_random_buffers() {
    const uint32_t bad = random_mismatches([](uint32_t t, const uint8_t* p, uint32_t n) { return sn::neon(t, p, n); },
                                           20000);
    test::require(bad == 0, "NEON min/max equals scalar on 20000 random buffers");
}

static void test_every_position() {
    // min and max at each lane of each vector and of the tail, all layouts and lengths 0..80
    std::vector<uint8_t> buf(16 + 80 * 4 + 16);
    for (const uint32_t t : kTypes)
        for (uint32_t n = 0; n <= 80; ++n)
            for (uint32_t pos = 0; pos < std::max<uint32_t>(n, 1); ++pos)
                for (uint32_t misalign : {0u, 1u, 3u}) {
                    uint8_t* p = buf.data() + misalign;
                    for (uint32_t i = 0; i < n; ++i) put(p, t, i, 500 + (i * 7) % 13);
                    if (n != 0) put(p, t, pos, 2);
                    test::require(sn::neon(t, p, n) == sn::scalar(t, p, n), "min at every position");
                    if (n != 0) put(p, t, pos, 0xFFFFFFFEu);
                    test::require(sn::neon(t, p, n) == sn::scalar(t, p, n), "max at every position");
                }
    // byte order really matters: 0x0102 big-endian vs host order
    const uint8_t two[4] = {0x01, 0x02, 0x03, 0x00};
    test::require(sn::neon(4, two, 2) == sn::MinMax{0x0102, 0x0300}, "u16 big-endian read");
    test::require(sn::neon(0, two, 2) == sn::MinMax{0x0003, 0x0201}, "u16 host-order read");
    test::require(sn::neon(0, two, 0) == sn::scalar(0, two, 0) && sn::neon(1, two, 0) == sn::MinMax{}, "n = 0: same empty min/max as scalar");
}

static void test_negative_control() {
    if (!sn::kHaveNeon) {
        std::puts("scan_index_neon_test: no NEON on this host, negative control skipped");
        return;
    }
    test::require(random_mismatches(neon_no_tail, 4000) > 0, "negative control: a kernel without its tail is caught");
}

static void test_scan_index_range_modes() {
    std::vector<uint32_t> scratch;
    for (const int mode : {sn::kOff, sn::kOn, sn::kVerify}) {
        sn::set_mode_for_test(mode);
        const uint64_t bad0 = sn::counters().bad.load(), checked0 = sn::counters().checked.load();
        for (int round = 0; round < 3000; ++round) {
            drawprep::DrawDesc d;
            d.indexed = true;
            d.index_type = kTypes[round % 4];
            d.count = 1 + next() % 700;
            d.offset = round % 7 == 0 ? 0xFFFFFF00u + next() % 0x100 : next() % 5000;  // wrap pass too
            d.indices = 0x1000;
            std::vector<uint8_t> bytes(d.count * drawprep::index_size(d));
            for (auto& b : bytes) b = static_cast<uint8_t>(next());
            const drawprep::BulkView view{bytes.data(), d.indices};
            const auto want = drawprep::read_indices_impl(view, d, scratch);
            const auto got = rt::scan_index_range(d, bytes.data());
            test::require(got.empty == want.empty && got.min_index == want.min_index && got.max_index == want.max_index,
                          "scan_index_range equals read_indices_impl in every mode");
        }
        if (mode == sn::kVerify) {
            test::require(sn::counters().checked.load() - checked0 >= 3000, "verify compares every scan");
            test::require(sn::counters().bad.load() == bad0, "verify: scanbad = 0");
        } else {
            test::require(sn::counters().checked.load() == checked0, "only verify counts");
        }
    }
    sn::set_mode_for_test(sn::kOff);
}

static void test_parse() {
    test::require(sn::parse_mode(nullptr) == sn::kOff, "unset = off");
    test::require(sn::parse_mode("0") == sn::kOff, "0 = off");
    test::require(sn::parse_mode("1") == sn::kOn, "1 = on");
    test::require(sn::parse_mode("verify") == sn::kVerify, "verify");
    test::require(sn::parse_mode("yes") == sn::kOff, "unknown = off");
}

int main() {
    test_parse();
    test_random_buffers();
    test_every_position();
    test_negative_control();
    test_scan_index_range_modes();
    std::printf("scan_index_neon_test: ok (neon=%d)\n", sn::kHaveNeon ? 1 : 0);
    return 0;
}
