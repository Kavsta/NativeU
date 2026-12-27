// nxdrawfast: runtime/draw_stages.h (NWIIU_NX_DRAW_STAGES sampler, encode/flush aggregation, line) and the
// CP-PROF sampling it switches on (cp_prof.h take/skip_draw, per-sampled-draw figures, scaled per-frame ms).
#undef NDEBUG
#include "runtime/cp_prof.h"
#include "runtime/draw_stages.h"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace nwii::runtime;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

static double field(const std::string& line, const std::string& key) {
    const auto p = line.find(key);
    require(p != std::string::npos, ("field missing: " + key).c_str());
    return std::atof(line.c_str() + p + key.size());
}

int main() {
    {  // word
        require(drawstages::parse(nullptr) == 0 && drawstages::parse("") == 0 && drawstages::parse("0") == 0 &&
                    drawstages::parse("x") == 0, "off forms");
        require(drawstages::parse("1") == 16, "1 = every 16th draw");
        require(drawstages::parse("4") == 4 && drawstages::parse("99999") == 4096, "explicit period, capped");
    }
    {  // sampler: first draw sampled, then 1 in n
        drawstages::Sampler s{4};
        int hits = 0, first = -1;
        for (int i = 0; i < 40; ++i)
            if (s.tick()) { ++hits; if (first < 0) first = i; }
        require(first == 0 && hits == 10, "1 in 4, starting at the first");
        drawstages::Sampler off{};
        require(!off.tick(), "period 0 never samples");
    }
    {  // aggregation and line
        drawstages::Agg a{8};
        const uint64_t e1[drawstages::kEnc] = {2000, 6000, 1000};  // ns: bind 2 us, uni 6 us, draw 1 us
        a.enc(e1);
        a.enc(e1);
        const uint64_t f1[drawstages::kFlush] = {100000, 400000, 2000000, 300000};
        a.flush(f1, 100, 4096);
        a.flush(f1, 100, 4096);
        std::string line;
        for (int i = 0; i < 2; ++i) line = a.swap(1234, 2);
        require(!line.empty(), "line after the window");
        require(line.rfind("nxdraw-stages: swap=1234 frames=2 sample=1/8", 0) == 0, "line head");
        require(field(line, " bind=") == 2.0 && field(line, " uni=") == 6.0 && field(line, " draw=") == 1.0,
                "encode us per sampled draw");
        require(field(line, "enc_us/draw: bind=2.00 uni=6.00 draw=1.00 sum=") == 9.0, "encode sum");
        require(field(line, " upload=") == 4.0 && field(line, " submit=") == 3.0, "flush us per carried draw (2 x 0.4 ms / 200 draws)");
        require(field(line, "draws/f=") == 100.0 && field(line, "flushes/f=") == 1.0 && field(line, "upload_kb/f=") == 4.0,
                "per-frame counts");
        require(a.enc_sampled == 0 && a.flushes == 0 && a.n == 8 && a.frames == 0, "reset keeps the period");
        drawstages::Agg off{};
        require(off.swap(1, 1).empty(), "off = no line");
    }
    {  // CP-PROF with sampling: per sampled draw + scaled per-frame ms; sample=1 keeps the old line
        cpprof::Prof p{cpprof::parse_window("1,10")};
        p.sample = 4;
        uint64_t t = 0;
        int sampled = 0;
        for (int i = 0; i < 40; ++i) {  // 40 draws: 10 sampled, each 100 ns of Shader
            if (p.take()) {
                ++sampled;
                p.begin_draw(t);
                p.mark(cpprof::Shader, t + 100);
                p.end_draw(t + 100);
            } else {
                p.skip_draw();
            }
            t += 1000;
        }
        require(sampled == 10 && p.sampled == 10 && p.counts[cpprof::Draws] == 40, "draws counted, 1 in 4 timed");
        std::string line;
        for (int i = 0; i < 10; ++i) line = p.swap(77);
        require(line.find("draws=4.0/f") != std::string::npos, "draws per frame from every draw");
        require(line.find("sample=1/4 sampled=10") != std::string::npos, "sample field");
        require(field(line, "draw_us=") == 0.1, "draw_us per sampled draw");
        // shader ms/f = 1000 ns * 4 / 10 frames = 400 ns = 0.0004 ms -> printed %.3f = 0.000; us/draw = 0.10
        require(line.find(" shader=0.000/0.10") != std::string::npos, "phase per sampled draw");
        require(p.sampled == 0, "window reset");
        cpprof::Prof q{cpprof::parse_window("1,10")};
        for (int i = 0; i < 4; ++i) {
            require(q.take(), "sample 1 takes every draw");
            q.begin_draw(0);
            q.mark(cpprof::Shader, 1000000);
            q.end_draw(1000000);
        }
        for (int i = 0; i < 10; ++i) line = q.swap(5);
        require(line.find("sample=") == std::string::npos, "no sample field when every draw is timed");
        require(line.find(" shader=0.400/1000.00") != std::string::npos, "unsampled phase figures unchanged");
    }
    std::puts("draw_stages_test: ok");
    return 0;
}
