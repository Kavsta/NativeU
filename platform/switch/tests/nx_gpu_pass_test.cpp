// nxgpu: per-pass GPU cost aggregation (nx/gpu_pass.h), synthetic timestamps.
#include "nx/gpu_pass.h"

#include <cstdio>
#include <cstdlib>
#include <random>

static void require(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); }
}

int main() {
    using namespace nwii::nx::gpupass;
    require(enabled_from_env("1") && !enabled_from_env("0") && !enabled_from_env(nullptr) && !enabled_from_env("11"), "word");
    Key shadow{1024, 1024, 5, 0, true, false, 0}, main{1280, 720, 1, 1, true, false, 0xabcd}, post{1280, 720, 1, 1, false, false, 0x77};
    {
        Agg a;  // sums per label, ordered by ns
        a.add(shadow, 1000, 3000, 10);
        a.add(shadow, 5000, 6000, 5);
        a.add(main, 7000, 19000, 100);
        a.add(post, 20000, 20500, 1);
        require(a.total_ns() == 2000 + 1000 + 12000 + 500 && a.passes() == 4 && a.rows() == 3, "totals");
        const auto t = a.top(2);
        require(t.size() == 2 && t[0].key.w == 1280 && t[0].ns == 12000 && t[0].draws == 100, "top1");
        require(t[1].key.w == 1024 && t[1].ns == 3000 && t[1].passes == 2 && t[1].draws == 15, "top2 merged");
        require(a.top(10).size() == 3, "top clamps");
    }
    {
        Agg a;  // bad pairs ignored, counted
        a.add(main, 0, 10, 1);
        a.add(main, 10, 0, 1);
        a.add(main, 50, 40, 1);
        a.add(main, 10, 10, 2);  // zero-length is valid
        require(a.bad() == 3 && a.passes() == 1 && a.total_ns() == 0 && a.top(5)[0].draws == 2, "bad");
    }
    {
        Agg a;  // ties: more passes first, then key order (deterministic)
        a.add(post, 100, 200, 1);
        a.add(main, 100, 150, 1);
        a.add(main, 300, 350, 1);
        const auto t = a.top(2);
        require(t[0].key.fs == 0xabcd && t[1].key.fs == 0x77, "tie order");
    }
    {
        Agg a;  // row cap folds extra labels into "other", totals stay exact
        uint64_t sum = 0;
        for (uint32_t i = 0; i < Agg::kMaxRows + 40; ++i) { Key k{i + 1, 1, 0, 1, false, false, 0}; a.add(k, 10, 20 + i, 1); sum += 10 + i; }
        require(a.rows() == Agg::kMaxRows + 1 && a.total_ns() == sum && a.passes() == Agg::kMaxRows + 40, "cap");
        require(report(a, 1, 1).find("other") != std::string::npos || a.top(1)[0].key.w != 0, "cap report");
    }
    {
        Agg a;  // report text
        a.add(shadow, 1000, 1000 + 4000000, 40);
        a.add(main, 0 + 1, 1 + 8000000, 200);
        const std::string r = report(a, 2.0, 2);
        require(r.find("pass_ms_f=6.00") != std::string::npos && r.find("passes_f=1.0") != std::string::npos, "report head");
        require(r.find("| 1: 1280x720 f=1 c=1 D fs=0000abcd 4.00ms/f x0.5 d=100.0") != std::string::npos, "report row1");
        require(r.find("| 2: 1024x1024 f=5 c=0 D fs=00000000 2.00ms/f x0.5 d=20.0") != std::string::npos, "report row2");
        Key cs{0, 0, 0, 0, false, true, 0};
        Agg c;
        c.add(cs, 5, 1005, 0);
        require(label(c.top(1)[0], 1).rfind("CS 0x0", 0) == 0, "compute label");
        a.reset();
        require(a.total_ns() == 0 && a.rows() == 0 && a.passes() == 0, "reset");
    }
    {   // random schedules: aggregate == brute-force sum per key
        std::mt19937_64 rng(7);
        Agg a;
        uint64_t sum = 0, n = 0;
        for (int i = 0; i < 2000; ++i) {
            Key k{uint32_t(rng() % 4 + 1), 1, int32_t(rng() % 3), 1, false, false, rng() % 5};
            const uint64_t b = rng() % 1000 + 1, d = rng() % 500;
            a.add(k, b, b + d, 1);
            sum += d; ++n;
        }
        uint64_t s2 = 0;
        for (const auto& r : a.top(1000)) s2 += r.ns;
        require(s2 == sum && a.total_ns() == sum && a.passes() == n, "random");
    }
    {   // nxscalectl: rows merged without the shader key, top rows by draws, copy / blit rows
        Agg a;
        a.add(Key{960, 540, 4, 2, true, false, 0x11}, 1, 1000001, 10);
        a.add(Key{960, 540, 4, 2, true, false, 0x22}, 1, 2000001, 5);
        a.add(Key{512, 512, 4, 1, true, false, 0x33}, 1, 500001, 200);
        Key copy{};
        copy.op = 1;
        a.add(copy, 1, 250001, 0);
        Key blit{};
        blit.w = 1280, blit.h = 720, blit.op = 2;
        a.add(blit, 1, 125001, 0);
        const std::string m = report_merged(a, 1.0, 8);
        require(m.find("merged | 1: 960x540 f=4 c=2 D 3.00ms/f x2.0 d=15.0") != std::string::npos, "merged row");
        require(m.find("by_draws | 1: 512x512 f=4 c=1 D 0.50ms/f x1.0 d=200.0 | 2: 960x540") != std::string::npos,
                "most draws first");
        require(m.find("COPY 0.25ms/f x1.0") != std::string::npos && m.find("BLIT 1280x720 0.12ms/f") != std::string::npos,
                "copy and blit labels");
        require(report(a, 1.0, 8).find("COPY ") != std::string::npos, "first line names copies too");
        require(samplers_line({3, 0, 1, 0, 7}) == "live aniso1=3 aniso2=0 aniso4=1 aniso8=0 aniso16=7", "samplers");
        require(aniso_slot(0.0f) == 0 && aniso_slot(1.0f) == 0 && aniso_slot(2.0f) == 1 && aniso_slot(16.0f) == 4,
                "aniso buckets");
    }
    std::puts("nx_gpu_pass_test OK");
    return 0;
}
