// nxdrawfast: nx/membench.h (word parse, op counts, ring walk, flush accounting, rows, ratio) on synthetic memory.
#undef NDEBUG
#include "nx/membench.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace nwii::nx::membench;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

int main() {
    {  // word
        require(!parse(nullptr).on && !parse("").on && !parse("0").on && !parse("x").on, "off forms");
        const Opts a = parse("1");
        require(a.on && !a.exit_after && a.budget == (1u << 20), "1 = run + continue, 1 MiB per cell");
        const Opts b = parse("exit");
        require(b.on && b.exit_after, "exit = run + end");
        require(parse("exit,256k").budget == 256u * 1024u, "budget k");
        require(parse("1,2m").budget == 2u << 20, "budget m");
        require(parse("1,10").budget == (1u << 20), "too small budget ignored");
    }
    require(ops_for(40, 1u << 20) == (1u << 20) / 40, "ops = budget / size");
    require(ops_for(4096, 4096) == 64, "at least 64 ops");

    std::vector<uint8_t> mem(64 * 1024, 0), src(4096);
    for (size_t i = 0; i < src.size(); ++i) src[i] = uint8_t(i * 7 + 1);
    uint64_t t = 0;
    auto now = [&] { return t += 1000; };  // every read advances 1 us
    {  // copy: bytes land, ring stays inside the region, no flushes
        Region r{"host", mem.data(), uint32_t(mem.size()), false};
        std::vector<std::pair<uint32_t, uint32_t>> fl;
        const Cell c = run(r, Mode::copy, 40, src.data(), 40 * 100, now, [&](uint32_t o, uint32_t l) { fl.push_back({o, l}); });
        require(c.ops == 100 && c.bytes == 4000 && c.flushes == 0 && fl.empty(), "copy counts");
        require(c.ns == 1000, "one clock pair around the loop");
        require(std::memcmp(mem.data(), src.data(), 40) == 0 && std::memcmp(mem.data() + 48, src.data(), 40) == 0,
                "slots are 16-aligned steps with the source bytes");
        require(c.ns_per_op() == 10.0 && c.mbps() == 4000.0, "rates");
    }
    {  // flushN: one clean per copy at the copy's offset; flush1: cleans cover every written byte, once per ring pass
        std::fill(mem.begin(), mem.end(), 0);
        Region r{"hostc", mem.data(), 4096, true};  // ring = 4096: 64-byte copies, 64 per pass
        std::vector<std::pair<uint32_t, uint32_t>> fl;
        Cell c = run(r, Mode::flushN, 64, src.data(), 64 * 70, now, [&](uint32_t o, uint32_t l) { fl.push_back({o, l}); });
        require(c.ops == 70 && c.flushes == 70 && fl.size() == 70, "flushN = one per op");
        require(fl[0].first == 0 && fl[0].second == 64 && fl[64].first == 0 && fl[65].first == 64, "flushN offsets wrap");
        fl.clear();
        c = run(r, Mode::flush1, 64, src.data(), 64 * 130, now, [&](uint32_t o, uint32_t l) { fl.push_back({o, l}); });
        require(c.ops == 130, "flush1 ops");
        require(fl.size() == 3 && c.flushes == 3, "flush1: two full passes + the tail");
        require(fl[0].first == 0 && fl[0].second == 4096 && fl[1].second == 4096 && fl[2].first == 0 && fl[2].second == 128,
                "flush1 ranges cover the written bytes");
    }
    {  // st32 writes words, rd reads them back, step larger than the ring = empty cell
        std::fill(mem.begin(), mem.end(), 0);
        Region r{"buffer", mem.data(), 1024, false};
        Cell c = run(r, Mode::st32, 64, src.data(), 64 * 64, now, [](uint32_t, uint32_t) {});
        uint32_t w0 = 0;
        std::memcpy(&w0, mem.data() + 4, 4);
        require(c.ops == 64 && w0 != 0, "st32 stores words");
        c = run(r, Mode::rd, 64, src.data(), 64 * 64, now, [](uint32_t, uint32_t) {});
        require(c.ops == 64 && c.bytes == 64 * 64, "rd counts");
        c = run(r, Mode::copy, 4096, src.data(), 1u << 20, now, [](uint32_t, uint32_t) {});
        require(c.ops == 0 && c.bytes == 0, "copy larger than the region is skipped");
    }
    {  // run_all: modes per region kind, rows, summary ratio
        std::vector<uint8_t> a(1u << 16), b(1u << 16);
        std::vector<Region> rs{{"host", a.data(), uint32_t(a.size()), false}, {"hostc", b.data(), uint32_t(b.size()), true}};
        std::vector<size_t> flush_regions;
        uint64_t tt = 0;
        auto clk = [&] { return tt += 500; };
        const auto cells = run_all(rs, src.data(), 8192, clk, [&](size_t ri, uint32_t, uint32_t) { flush_regions.push_back(ri); });
        const size_t n_sizes = sizeof(kSizes) / sizeof(kSizes[0]);
        require(cells.size() == (3 + 5) * n_sizes, "3 modes uncached + 5 cached per size");
        for (size_t ri : flush_regions) require(ri == 1, "only the cached region is flushed");
        require(find(cells, "host", Mode::flush1, 64) == nullptr, "no flush modes on uncached memory");
        require(find(cells, "hostc", Mode::flush1, 64) != nullptr, "flush1 on cached memory");
        require(ratio(cells, "host", "hostc", 64) > 0.0, "ratio from both cells");
        require(ratio(cells, "host", "nope", 64) == 0.0, "missing cell = 0");
        const std::string row = tsv_row(cells[0]);
        require(row.rfind("host\tcopy\t40\t", 0) == 0, "row starts with pool, mode, size");
        require(tsv_header().find("ns_per_op") != std::string::npos, "header");
        const std::string s = summary_line(cells, "host", "hostc");
        require(s.find(" 40=") != std::string::npos && s.find(" 4096=") != std::string::npos, "summary has every size");
    }
    std::puts("nx_membench_test: ok");
    return 0;
}
