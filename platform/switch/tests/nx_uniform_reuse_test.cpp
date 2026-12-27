// nxdrawfast: nx/uniform_reuse.h (NWIIU_NX_UNIFORM_REUSE) on a synthetic append-only ring.
#undef NDEBUG
#include "nx/uniform_reuse.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace nwii::nx::ureuse;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

static uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

int main() {
    require(parse(nullptr) == Mode::off && parse("0") == Mode::off && parse("1") == Mode::on &&
            parse("verify") == Mode::verify, "word");
    Table t;
    std::vector<uint8_t> ring(1 << 16, 0);
    uint32_t cursor = 0;
    uint64_t copies = 0, reused = 0;
    // a push = reuse an earlier slot with the same (hash, length), else append to the ring
    auto push = [&](const std::vector<uint8_t>& data) -> uint32_t {
        const uint64_t h = fnv(data.data(), data.size());
        const uint32_t size = (uint32_t(data.size()) + 255u) & ~255u;
        if (const Entry* e = t.find(h, uint32_t(data.size())); e != nullptr && e->size == size) {
            ++reused;
            return uint32_t(e->gpu);
        }
        const uint32_t off = cursor;
        std::memcpy(ring.data() + off, data.data(), data.size());
        cursor += size;
        ++copies;
        t.put(h, uint32_t(data.size()), size, off, ring.data() + off);
        return off;
    };
    std::vector<uint8_t> a(300, 1), b(300, 2), c(64, 3);
    const uint32_t oa = push(a), ob = push(b);
    require(push(a) == oa && push(b) == ob && push(a) == oa, "A B A B A reuses both slots");
    require(copies == 2 && reused == 3, "two copies, three reuses");
    require(std::memcmp(ring.data() + oa, a.data(), a.size()) == 0, "reused slot still holds A (append-only ring)");
    std::vector<uint8_t> a_short(a.begin(), a.begin() + 200);
    require(push(a_short) != oa, "same prefix, other length = new slot");
    push(c);
    {  // acquire: every entry stale
        t.clear();
        require(t.find(fnv(a.data(), a.size()), 300) == nullptr, "clear drops entries");
        cursor = 0;
        const uint64_t before = copies;
        push(b);
        require(copies == before + 1, "after clear the bytes are copied again");
    }
    {  // set pressure: many distinct images, table stays bounded, newest found, an old way replaced
        Table u;
        for (uint32_t i = 0; i < 1000; ++i) u.put(uint64_t(i) * 0x9E3779B97F4A7C15ull, 64, 256, i, nullptr);
        require(u.find(uint64_t(999) * 0x9E3779B97F4A7C15ull, 64) != nullptr, "newest entry present");
        uint32_t found = 0;
        for (uint32_t i = 0; i < 1000; ++i) found += u.find(uint64_t(i) * 0x9E3779B97F4A7C15ull, 64) != nullptr;
        require(found <= Table::kSets * Table::kWays, "table bounded to its ways");
        u.put(5, 64, 256, 1, nullptr);
        u.put(5, 64, 256, 2, nullptr);  // refresh in place
        require(u.find(5, 64)->gpu == 2, "same key refreshes the entry");
    }
    {  // generation wrap clears for real
        Table w;
        w.put(7, 16, 256, 9, nullptr);
        for (uint64_t i = 0; i < 4; ++i) w.clear();
        require(w.find(7, 16) == nullptr, "stale after clears");
    }
    std::puts("nx_uniform_reuse_test: ok");
    return 0;
}
