// nxperf: bench row formatting + fingerprint (synthetic windows).
#undef NDEBUG
#include "nx/bench.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::nx::bench;
    Window w;
    w.swap_end = 300; w.frames = 300; w.wall_ms = 300 * 20.0; w.guest_ms = 300 * 12.0; w.present_ms = 300 * 6.0;
    w.draw_ms = 300 * 3.0; w.instructions = 300ull * 2'000'000; w.dispatches = 300ull * 50'000; w.fallbacks = 300ull * 7;
    uint64_t fp = kFnvOffset;
    const std::string a = row("A", w, fp);
    require(a.rfind("A,300,300,20.000,12.000,6.000,3.000,2.000,50.00,7.0,", 0) == 0, a.c_str());
    require(fp != kFnvOffset, "fingerprint advances");
    // Same windows in a fresh state give the same fingerprint (A/B gate), different counters give another.
    uint64_t fp2 = kFnvOffset;
    row("B", w, fp2);
    require(fp2 == fp, "tag and timings do not enter the fingerprint");
    Window w2 = w; w2.fallbacks += 1;
    uint64_t fp3 = kFnvOffset;
    row("A", w2, fp3);
    require(fp3 != fp, "a counter difference changes the fingerprint");
    // Timing noise does not change it.
    Window w3 = w; w3.wall_ms *= 1.3; w3.guest_ms *= 0.9;
    uint64_t fp4 = kFnvOffset;
    row("A", w3, fp4);
    require(fp4 == fp, "timing noise is outside the fingerprint");
    // nxcount columns
    {
        Window x = w;
        x.wait_ms = 300 * 5.0;
        x.exits[0] = 300ull * 20000; x.exits[1] = 300ull * 3000; x.exits[2] = 300ull * 40000; x.exits[3] = 300ull * 1000;
        x.exits[4] = 300ull * 2; x.exits[5] = 300ull * 190; x.exits[6] = 300ull * 2800;
        x.draws = 300 * 350; x.dk_cmds = 300ull * 350 * 12; x.uniform_bytes = 300ull * 350 * 512;
        x.uniform_pushes = 300ull * 350 * 2; x.ubo_binds = 300ull * 350 * 3; x.pipeline_skips = 300ull * 100;
        x.threads = format_threads({{0x10000000u, 300ull * 2'500'000}, {0x20000000u, 300ull * 500'000}}, 300);
        uint64_t fpx = kFnvOffset;
        const std::string r = row("A", x, fpx);
        require(fpx == fp, "nxcount columns are outside the fingerprint");
        require(r.find(",5.000,7.000,20.00,3.00,40.00,1.00,2.0,190.0,2800.0,12.0,512.0,2.00,3.00,100.0,350.0,10000000:2.500;20000000:0.500") != std::string::npos, r.c_str());
        // header and row have the same number of columns
        const auto commas = [](const std::string& t) { return std::count(t.begin(), t.end(), ','); };
        require(commas(r) == commas(csv_header()), "row columns match the header");
        // busy never negative; no draws -> zero per-draw ratios, no division by zero
        Window y = w; y.wait_ms = 300 * 99.0;
        uint64_t fpy = kFnvOffset;
        const std::string ry = row("A", y, fpy);
        require(ry.find(",99.000,0.000,") != std::string::npos, "busy clamps at 0");
        require(ry.find(",0.0,0.0,0.00,0.00,0.0,") != std::string::npos, "no draws: zero ratios");
        // nxpktcache: draw-packet hit rates, last 4 columns (0 when no lookups)
        Window z = x;
        z.pkt_look[0] = 400, z.pkt_hit[0] = 100, z.pkt_look[1] = 1000, z.pkt_hit[1] = 875, z.pkt_look[3] = 3,
        z.pkt_hit[3] = 3;
        uint64_t fpz = kFnvOffset;
        const std::string rz = row("A", z, fpz);
        require(fpz == fp, "pkt columns are outside the fingerprint");
        const auto ends = [](const std::string& t, const std::string& e) {
            return t.size() >= e.size() && t.compare(t.size() - e.size(), e.size(), e) == 0;
        };
        require(ends(rz, ",25.0,87.5,0.0,100.0,0.00"), rz.c_str());
        require(ends(r, ",0.0,0.0,0.0,0.0,0.00"), "no lookups: zeros");
        // nxctxkeep: nochain_k_f is the last fixed column
        Window n = x;
        n.nochain = 300ull * 15750;
        uint64_t fpn = kFnvOffset;
        require(ends(row("A", n, fpn), ",0.0,0.0,0.0,0.0,15.75"), "nochain_k_f column");
        require(fpn == fp, "nochain_k_f is outside the fingerprint");
        require(commas(rz) == commas(csv_header()), "pkt columns match the header");
        // nxsync28: thr columns, only with the word
        Window t = z;
        t.thr = thr_columns(3000.0, 1500.0, 600.0, 30.0, 0.0, 300);
        uint64_t fpt = kFnvOffset;
        const std::string rt = row("A", t, fpt);
        require(fpt == fp, "thr columns are outside the fingerprint");
        require(ends(rt, ",10.000,5.000,2.000,0.100,0.000"), rt.c_str());
        require(commas(rt) == commas(std::string(csv_header()) + csv_thr_header()), "thr columns match the header");
        // format_threads: top 4 only
        std::vector<std::pair<uint32_t, uint64_t>> many;
        for (uint32_t i = 0; i < 6; ++i) many.emplace_back(i + 1, 1000000);
        const std::string ft = format_threads(many, 1);
        require(std::count(ft.begin(), ft.end(), ';') == 3, "top 4 threads");
    }
    Window empty;
    uint64_t fp5 = kFnvOffset;
    require(row("A", empty, fp5).empty() && fp5 == kFnvOffset, "empty window: no row, fingerprint untouched");
    require(std::string(csv_header()).find("fp") != std::string::npos, "header");
    return 0;
}
