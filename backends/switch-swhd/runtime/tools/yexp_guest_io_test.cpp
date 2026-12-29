// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (pmcs-hwfix, licence TBD by USER) host unit test of yexp/yexp_guest_io.h (bounced guest file I/O) and
// yexp/yexp_guest_guard.h (backed-range check of the GPU uploads). Synthetic data only, no game content.
//   c++ -std=c++20 -O2 -I runtime/src runtime/tools/yexp_guest_io_test.cpp -o /tmp/yexp_guest_io_test && /tmp/yexp_guest_io_test
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "yexp/yexp_guest_guard.h"
#include "yexp/yexp_guest_io.h"

namespace {
int g_fail = 0, g_checks = 0;
#define CHECK(x)                                                                \
    do {                                                                        \
        g_checks++;                                                             \
        if (!(x)) {                                                             \
            fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x);         \
            g_fail++;                                                           \
        }                                                                       \
    } while (0)

using namespace yexp;

uint8_t pattern(uint64_t i) { return uint8_t((i * 2654435761u) >> 13); }

// A file of `size` bytes; the "kernel" of the console: while a read runs, the pages of the buffer it was handed are
// out of the process (here: recorded), so the test fails if that buffer ever overlaps the guest destination.
struct FakeFile {
    explicit FakeFile(uint64_t s) : size(s) {}
    uint64_t size;
    int64_t fail_at = -1;  // the read whose offset is this fails (< 0: never)
    int64_t over_claim_at = -1;
    std::vector<uint64_t> offsets;
    std::vector<const uint8_t*> buffers;
    std::vector<size_t> asked;
    int64_t read(uint64_t at, uint8_t* buf, size_t n) {
        offsets.push_back(at);
        asked.push_back(n);
        buffers.push_back(buf);
        if (fail_at >= 0 && at == uint64_t(fail_at)) return -1;
        if (over_claim_at >= 0 && at == uint64_t(over_claim_at)) return int64_t(n) + 1;
        if (at >= size) return 0;
        const uint64_t k = std::min<uint64_t>(n, size - at);
        for (uint64_t i = 0; i < k; i++) buf[i] = pattern(at + i);
        return int64_t(k);
    }
};

bool overlaps(const uint8_t* a, size_t an, const uint8_t* b, size_t bn) { return a < b + bn && b < a + an; }

void test_parse() {
    using guest_io::parse_chunk;
    CHECK(parse_chunk(nullptr, true) == guest_io::kDefaultChunk);
    CHECK(parse_chunk("", true) == guest_io::kDefaultChunk);
    CHECK(parse_chunk(nullptr, false) == 0);
    CHECK(parse_chunk("", false) == 0);
    CHECK(parse_chunk("0", true) == 0);
    CHECK(parse_chunk("1", false) == guest_io::kDefaultChunk);
    CHECK(parse_chunk("64", true) == (64u << 10));
    CHECK(parse_chunk("256", true) == (256u << 10));
    CHECK(parse_chunk("2", true) == guest_io::kMinChunk);  // clamped up
    CHECK(parse_chunk("9000", true) == guest_io::kMaxChunk);  // clamped down
    CHECK(parse_chunk("99999999999", true) == guest_io::kDefaultChunk);  // junk: the default
    CHECK(parse_chunk("on", true) == guest_io::kDefaultChunk);
    CHECK(parse_chunk("on", false) == 0);
    CHECK(parse_chunk("-1", true) == guest_io::kDefaultChunk);
}

void test_read() {
    const size_t chunk = 64 << 10;
    std::vector<uint8_t> bounce(chunk, 0xEE);
    // 3.5 chunks + 17 bytes, asked for exactly that: every byte, sequential offsets, never the guest buffer
    {
        const uint64_t size = chunk * 3 + chunk / 2 + 17;
        FakeFile f{size};
        std::vector<uint8_t> dst(size + 64, 0xCC);
        const int64_t n = guest_io::read_bounced([&](uint64_t at, uint8_t* b, size_t k) { return f.read(at, b, k); },
                                                 dst.data(), size, bounce.data(), chunk);
        CHECK(n == int64_t(size));
        bool same = true;
        for (uint64_t i = 0; i < size; i++) same &= dst[i] == pattern(i);
        CHECK(same);
        CHECK(dst[size] == 0xCC);  // nothing past the request
        CHECK(f.offsets.size() == 4);
        for (size_t i = 0; i < f.offsets.size(); i++) CHECK(f.offsets[i] == i * chunk);
        bool never_guest = true;
        for (const uint8_t* b : f.buffers) never_guest &= !overlaps(b, chunk, dst.data(), dst.size());
        CHECK(never_guest);
    }
    // asked for more than the file has: a short count, the bytes after untouched
    {
        const uint64_t size = chunk + 5;
        FakeFile f{size};
        std::vector<uint8_t> dst(chunk * 4, 0xCC);
        uint64_t got = 99;
        const int64_t n = guest_io::read_bounced([&](uint64_t at, uint8_t* b, size_t k) { return f.read(at, b, k); },
                                                 dst.data(), chunk * 4, bounce.data(), chunk, &got);
        CHECK(n == int64_t(size));
        CHECK(got == size);
        CHECK(f.offsets.size() == 2);  // stops at the short chunk
        CHECK(dst[size - 1] == pattern(size - 1));
        CHECK(dst[size] == 0xCC);
    }
    // an exact multiple of the chunk: one read per chunk, no extra read past the end
    {
        FakeFile f{chunk * 2};
        std::vector<uint8_t> dst(chunk * 2);
        const int64_t n = guest_io::read_bounced([&](uint64_t at, uint8_t* b, size_t k) { return f.read(at, b, k); },
                                                 dst.data(), chunk * 2, bounce.data(), chunk);
        CHECK(n == int64_t(chunk * 2));
        CHECK(f.offsets.size() == 2);
    }
    // a request shorter than the file and not a chunk multiple: the last read asks only for the rest
    {
        FakeFile f{chunk * 8};
        const uint64_t want = chunk + 100;
        std::vector<uint8_t> dst(chunk * 4, 0xCC);
        const int64_t n = guest_io::read_bounced([&](uint64_t at, uint8_t* b, size_t k) { return f.read(at, b, k); },
                                                 dst.data(), want, bounce.data(), chunk);
        CHECK(n == int64_t(want));
        CHECK(f.asked.size() == 2 && f.asked[0] == chunk && f.asked[1] == 100);
        CHECK(dst[want - 1] == pattern(want - 1));
        CHECK(dst[want] == 0xCC);
    }
    // nothing asked: no read
    {
        FakeFile f{100};
        uint8_t d = 0;
        CHECK(guest_io::read_bounced([&](uint64_t at, uint8_t* b, size_t k) { return f.read(at, b, k); }, &d, 0,
                                     bounce.data(), chunk) == 0);
        CHECK(f.offsets.empty());
    }
    // an error on the first chunk: -1, nothing copied
    {
        FakeFile f{chunk * 3};
        f.fail_at = 0;
        std::vector<uint8_t> dst(chunk * 3, 0xCC);
        uint64_t got = 99;
        CHECK(guest_io::read_bounced([&](uint64_t at, uint8_t* b, size_t k) { return f.read(at, b, k); }, dst.data(),
                                     chunk * 3, bounce.data(), chunk, &got) == -1);
        CHECK(got == 0);
        CHECK(dst[0] == 0xCC);
    }
    // an error later: -1, *got = the bytes before it (fread's partial count), they are in dst
    {
        FakeFile f{chunk * 3};
        f.fail_at = int64_t(chunk * 2);
        std::vector<uint8_t> dst(chunk * 3, 0xCC);
        uint64_t got = 0;
        CHECK(guest_io::read_bounced([&](uint64_t at, uint8_t* b, size_t k) { return f.read(at, b, k); }, dst.data(),
                                     chunk * 3, bounce.data(), chunk, &got) == -1);
        CHECK(got == chunk * 2);
        CHECK(dst[chunk * 2 - 1] == pattern(chunk * 2 - 1));
        CHECK(dst[chunk * 2] == 0xCC);
    }
    // a reader that claims more than it was asked for: refused, nothing past the request copied
    {
        FakeFile f{chunk * 3};
        f.over_claim_at = int64_t(chunk);
        std::vector<uint8_t> dst(chunk * 3, 0xCC);
        uint64_t got = 0;
        CHECK(guest_io::read_bounced([&](uint64_t at, uint8_t* b, size_t k) { return f.read(at, b, k); }, dst.data(),
                                     chunk * 2, bounce.data(), chunk, &got) == -1);
        CHECK(got == chunk);
        CHECK(dst[chunk] == 0xCC);
    }
}

void test_write() {
    const size_t chunk = 64 << 10;
    std::vector<uint8_t> bounce(chunk);
    std::vector<uint8_t> src(chunk * 2 + 9);
    for (size_t i = 0; i < src.size(); i++) src[i] = pattern(i + 7);
    {
        std::vector<uint8_t> out;
        std::vector<const uint8_t*> bufs;
        const int64_t n = guest_io::write_bounced(
            [&](uint64_t at, const uint8_t* b, size_t k) {
                CHECK(at == out.size());
                bufs.push_back(b);
                out.insert(out.end(), b, b + k);
                return int64_t(k);
            },
            src.data(), src.size(), bounce.data(), chunk);
        CHECK(n == int64_t(src.size()));
        CHECK(out == src);
        CHECK(bufs.size() == 3);
        bool never_guest = true;
        for (const uint8_t* b : bufs) never_guest &= !overlaps(b, chunk, src.data(), src.size());
        CHECK(never_guest);
    }
    {  // a short write stops; an error after data reports the bytes before it
        uint64_t got = 0;
        int calls = 0;
        CHECK(guest_io::write_bounced([&](uint64_t, const uint8_t*, size_t k) { return calls++ ? int64_t(-1) : int64_t(k); },
                                      src.data(), src.size(), bounce.data(), chunk, &got) == -1);
        CHECK(got == chunk);
        calls = 0;
        CHECK(guest_io::write_bounced([&](uint64_t, const uint8_t*, size_t k) { return calls++ ? int64_t(3) : int64_t(k); },
                                      src.data(), src.size(), bounce.data(), chunk, &got) == int64_t(chunk + 3));
        CHECK(calls == 2);
        CHECK(guest_io::write_bounced([&](uint64_t, const uint8_t*, size_t k) { return int64_t(k + 1); }, src.data(),
                                      src.size(), bounce.data(), chunk, &got) == -1);
        CHECK(got == 0);
    }
}

// the Switch layout of platform/core_switch.cpp's kGuestRanges (+ a guest-mod range)
void add_switch_ranges(guest_guard::Ranges& r) {
    r.add(0x00000000, 0x05100000);
    r.add(0x10000000, 0x40000000);
    r.add(0x60000000, 0x10000000);
    r.add(0xC0000000, 0x02100000);
    r.add(0xE0000000, 0x02800000);
    r.add(0xF4000000, 0x02000000);
}

void test_guard() {
    guest_guard::Ranges none;
    CHECK(none.backed(0x05200000, 0x100));  // nothing registered (desktop): all backed
    CHECK(none.backed(0xFFFFFF00, 0x1000));
    guest_guard::Ranges r;
    add_switch_ranges(r);
    CHECK(r.count == 6);
    CHECK(r.backed(0x3DC81400, 0x100));  // the HW crash's uniform block: backed (that fault was the IPC unmap)
    CHECK(r.backed(0x10000000, 0x100));
    CHECK(r.backed(0x4FFFFF00, 0x100));   // ends exactly at the end of MEM2
    CHECK(!r.backed(0x4FFFFF01, 0x100));  // one byte past it
    CHECK(!r.backed(0x50000000, 4));
    CHECK(!r.backed(0x05100000, 0x10));  // the gap after low memory
    CHECK(r.backed(0x050FFFFF, 0));       // size 0 = 1 byte
    CHECK(!r.backed(0x05100000, 0));
    CHECK(!r.backed(0x0FFFFFF0, 0x20));  // starts in the gap, ends in MEM2
    CHECK(!r.backed(0x04F00000, 0x10000000));  // spans two ranges and the gap between
    CHECK(r.backed(0xF5FFFF00, 0x100));
    CHECK(!r.backed(0xFFFFFF00, 0x200));  // past 4 GiB: no wrap
    CHECK(!r.backed(0x70000000, 4));
    guest_guard::Ranges full;
    for (int i = 0; i < guest_guard::Ranges::kMax; i++) CHECK(full.add(uint64_t(i) << 20, 0x1000));
    CHECK(!full.add(0x7000000, 0x1000));
    CHECK(!full.backed(0x7000000, 4));
    guest_guard::Ranges empty_add;
    CHECK(!empty_add.add(0x1000, 0));
    CHECK(empty_add.count == 0);

    guest_guard::OnceLog log;
    CHECK(log.first(0x50000000));
    CHECK(!log.first(0x50000000));
    CHECK(log.first(0x50000100));
    CHECK(log.refused == 3);
    for (uint32_t i = 0; i < 100; i++) log.first(0x60000000 + i * 16);
    CHECK(log.used == guest_guard::OnceLog::kSlots);
    CHECK(!log.first(0x7FFFFFF0));  // table full: counted, not logged
    CHECK(log.refused == 104);
}

void bench_guard() {
    guest_guard::Ranges r;
    add_switch_ranges(r);
    std::vector<uint32_t> addrs(4096);
    uint32_t x = 12345;
    for (uint32_t& a : addrs) a = 0x10000000 + ((x = x * 1664525u + 1013904223u) % 0x3FF00000u);
    volatile uint32_t sink = 0;
    const int rounds = 2000;
    const auto t0 = std::chrono::steady_clock::now();
    for (int k = 0; k < rounds; k++)
        for (uint32_t a : addrs) sink = sink + r.backed(a, 0x100);
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() /
                      (double(rounds) * addrs.size());
    CHECK(sink == uint32_t(rounds) * addrs.size());
    // the deko3d backend makes a few hundred uploads per frame that miss its tables: well under a microsecond in all
    printf("guard: %.2f ns per check (MEM2 addresses, 6 ranges); 600 checks/frame = %.2f us\n", ns, ns * 600 / 1000);
}
}  // namespace

int main() {
    test_parse();
    test_read();
    test_write();
    test_guard();
    bench_guard();
    printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "PASS", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
