// nxbench v2: route, scene state machine, window accounting, chain file + argv, report writer, save copy.
#undef NDEBUG
#include "nx/fake_hid.h"
#include "nx/selfbench.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>

static void require(bool c, const std::string& m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m.c_str()); std::exit(1); }
}
static bool near(double a, double b) { return std::fabs(a - b) < 0.01; }

using namespace nwii::nx::selfbench;

static void config_words() {
    std::map<std::string, std::string> env;
    const auto get = [&](const char* k) { return env.count(k) ? env[k].c_str() : nullptr; };
    require(!config(get).on && config(get).timeout_s == 600, "default off, 600 s");
    env["NWIIU_NX_BENCH"] = "0";
    require(!config(get).on, "0 = off");
    env["NWIIU_NX_BENCH"] = "1";
    env["NWIIU_NX_BENCH_TIMEOUT_S"] = "900";
    require(config(get).on && config(get).timeout_s == 900, "on, 900 s");
    env["NWIIU_NX_BENCH_TIMEOUT_S"] = "abc";
    require(config(get).timeout_s == 600, "bad timeout = default");
}

static void route_shape() {
    nwii::nx::FakeHidRoute route;
    route.parse(kRoute);
    require(route.rejected == 0 && route.segs == 6 && route.swap_clock, "route parses");
    for (const auto& d : kScenes) require(d.segment > 0 && d.segment < route.segs, std::string("segment of ") + d.name);
    // no input in the title and select windows
    for (int s = 0; s < 2; ++s)
        for (uint64_t at = 0; at < kScenes[s].settle + kScenes[s].window; ++at)
            require(route.seg[kScenes[s].segment].buttons_at(at) == 0, std::string("no input in ") + kScenes[s].name);
    // hub and level: something is held in every 100 swaps of the window
    for (int s = 2; s < 4; ++s) {
        const nwii::nx::FakeHid& seg = route.seg[kScenes[s].segment];
        const uint64_t from = kScenes[s].settle, to = from + kScenes[s].window;
        for (uint64_t a = from; a + 100 <= to; a += 100) {
            bool held = false;
            for (uint64_t at = a; at < a + 100; ++at) held = held || (seg.buttons_at(at) & (nwii::nx::hid_bit::Left | nwii::nx::hid_bit::Right)) != 0;
            require(held, std::string(kScenes[s].name) + " walks near " + std::to_string(a));
        }
        // net walk zero over the window: as long right as left
        int64_t net = 0;
        for (uint64_t at = from; at < to; ++at) {
            const uint64_t b = seg.buttons_at(at);
            net += (b & nwii::nx::hid_bit::Right) ? 1 : 0;
            net -= (b & nwii::nx::hid_bit::Left) ? 1 : 0;
        }
        require(net == 0, std::string(kScenes[s].name) + " net walk " + std::to_string(net));
    }
    // the hub walk stops with its window: only the map navigation follows
    const nwii::nx::FakeHid& hub = route.seg[4];
    for (uint64_t at = 1400; at < 1500; ++at) require(hub.buttons_at(at) == 0, "hub walk ends at 1400");

    nwii::nx::FakeHid h;  // optional 4th number: the press stops at that time
    h.parse("A:10:20:5:50");
    require(h.count == 1 && h.buttons_at(30) != 0 && h.buttons_at(50) == 0 && h.buttons_at(70) == 0, "until");
    h.parse("A:10:20:5");
    require(h.count == 1 && h.buttons_at(70) != 0, "no until = forever");
    route.parse("swap:;@x|A:0:0:1");
    require(route.on_file("/a/x", 77) && route.seg_t0[1] == 77, "segment start recorded");
}

static void scenes_ok() {
    Bench b;
    b.cfg.on = true;
    uint64_t t0[8]{};
    const auto none = b.step(10, 0, 0, t0);
    require(!none.start && !none.end && !none.done, "waiting");
    t0[1] = 320;
    require(!b.step(469, 1000, 1, t0).start, "settling");
    auto s = b.step(471, 2000, 1, t0);
    require(s.start && s.scene == 0 && b.scene[0].start == 471 && b.scene[0].anchor == 320, "title starts");
    require(!b.step(769, 3000, 1, t0).end, "scoring");
    s = b.step(770, 4000, 1, t0);
    require(s.end && s.scene == 0 && b.scene[0].end == 770 && std::string(b.scene[0].status) == "ok", "title ends at 320+150+300");
    t0[2] = 850;
    require(b.step(950, 5000, 2, t0).start && b.step(1070, 6000, 2, t0).end, "select");
    t0[3] = 1100;
    require(!b.step(1200, 7000, 3, t0).start, "play style is not a scene");
    t0[4] = 2000;
    require(b.step(2800, 8000, 4, t0).start && b.step(3400, 9000, 4, t0).end, "hub");
    t0[5] = 4600;
    require(b.step(4900, 10000, 5, t0).start, "level starts");
    s = b.step(5800, 11000, 5, t0);
    require(s.end && s.done && b.done && std::string(b.status()) == "ok", "all done");
}

static void scenes_fail() {
    {  // the next anchor opens inside the window: that scene is not comparable, the next one still runs
        Bench b;
        b.cfg.on = true;
        uint64_t t0[8]{};
        t0[1] = 300;
        b.step(450, 0, 1, t0);
        t0[2] = 600;
        const auto s = b.step(600, 100, 2, t0);
        require(s.end && std::string(b.scene[0].status) == "cut-short", "cut short");
        require(b.step(700, 200, 2, t0).start && b.scene[1].start == 700, "select still runs");
        require(b.step(820, 300, 2, t0).end && std::string(b.status()) == "title:cut-short", "overall");
    }
    {  // no progress for timeout_s: current scene and all later ones fail
        Bench b;
        b.cfg.on = true;
        b.cfg.timeout_s = 20;
        uint64_t t0[8]{};
        b.step(1, 1000, 0, t0);
        t0[1] = 5;
        require(!b.step(2, 19000, 1, t0).done, "segment change is progress");
        require(!b.step(3, 38000, 1, t0).done, "20 s after the segment");
        const auto s = b.step(4, 39000, 1, t0);
        require(s.done && std::string(b.scene[0].status) == "route-timeout" &&
                    std::string(b.scene[3].status) == "missing" && std::string(b.status()) == "title:route-timeout",
                "timeout");
    }
}

static void accounting() {
    Counters a, z;
    a.tick = 1000;  // 1000 ticks per ms below
    z.tick = a.tick + 4000 * 1000;
    a.swaps = 100;
    z.swaps = 200;
    z.draws = 86000;
    z.dl_calls = 500;
    z.main_instr = 250000000;
    z.uniform_bytes = 1024 * 3000;
    z.ax_frames = 800;
    z.gpu_wait_ticks = 200 * 1000;
    z.hold_main_ns = 300000000;
    z.samples = 400;
    z.input_samples = 100;
    z.thread_ticks[0] = 3000 * 1000;
    z.counts.v[0] = 250;  // nxcnt: per swap over the window
    a.thread_ok[0] = z.thread_ok[0] = true;
    SceneResult r;
    score(r, a, z, 1000.0, {40, 40, 40, 100}, true);
    require(r.swaps == 100 && near(r.ms_mean, 40) && near(r.fps, 25), "mean is window wall / swaps");
    require(near(r.ms_p50, 40) && near(r.ms_p90, 100) && near(r.ms_p99, 100), "percentiles");
    require(near(r.draws_f, 860) && near(r.dl_f, 5) && near(r.main_instr_m_f, 2.5) && near(r.uniform_kb_f, 30), "fingerprint");
    require(near(r.cpu_ms_f[0], 30) && r.cpu_ms_f[1] < 0, "thread on-CPU ms/f, na without a counter");
    require(near(r.ax_frames_f, 8) && near(r.gpu_wait_ms_f, 2) && near(r.gate_hold_main_ms_f, 3), "waits");
    require(near(r.input_active_pct, 25), "input");
    require(r.nxcnt.find("=2.5") != std::string::npos, "nxcnt per swap: " + r.nxcnt);
    SceneResult empty;
    score(empty, a, a, 1000.0, {}, false);
    require(empty.swaps == 0 && empty.ms_mean < 0 && empty.gate_hold_main_ms_f < 0, "empty window = na");
}

static void chain() {
    Chain c;
    std::string err;
    require(parse_chain("# R C1 C2 R\nR sdmc:/switch/r/r.nro\nC1 /switch/c1/c.nro /switch/c1/e.txt\n\nR sdmc:/switch/r/r.nro\n",
                        c, err), err);
    require(c.arms.size() == 3 && c.arms[0].label == "R" && c.arms[0].env == "/switch/r/env.txt" &&
                c.arms[1].env == "/switch/c1/e.txt" && c.arms[1].nro == "/switch/c1/c.nro", "arms");
    require(!parse_chain("a /a/a.nro\nb /a/a.nro\nc /a/a.nro\nd /a/a.nro\ne /a/a.nro\n", c, err), "fifth arm refused");
    require(!parse_chain("", c, err) && !parse_chain("onlylabel\n", c, err) && !parse_chain("R relative.nro\n", c, err) &&
                !parse_chain("R /a/a.nro /e.txt extra\n", c, err), "bad lines");
    char a0[] = "sdmc:/switch/r/r.nro";
    char* plain[] = {a0};
    require(!parse_args(1, plain).present, "no chain args");
    const std::string next = next_argv("/switch/c1/c.nro", "/nxport/chain.txt", 1, "20261224-1");
    require(next == "\"sdmc:/switch/c1/c.nro\" nxbench-chain=/nxport/chain.txt nxbench-arm=1 nxbench-id=20261224-1", next);
    char b1[] = "nxbench-chain=/nxport/chain.txt", b2[] = "nxbench-arm=1", b3[] = "nxbench-id=20261224-1";
    char* full[] = {a0, b1, b2, b3};
    const ArmArg arg = parse_args(4, full);
    require(arg.present && arg.arm == 1 && arg.chain == "/nxport/chain.txt" && arg.id == "20261224-1", "args");
}

static void report() {
    Bench b;
    b.cfg.on = true;
    for (auto& s : b.scene) s.status = "ok";
    Report r;
    r.build = "bench abc1234";
    r.head = {{"nro_sha256", "ab"}, {"cpu_mhz", "1020,1020"}};
    r.env = {"NWIIU_B=2", "NWIIU_A=1"};
    SceneResult& lv = r.scene[3];
    lv.stats = frame_stats({33, 33, 40});
    lv.ms_mean = 35;
    lv.input_active_pct = 90;
    r.scene[0].ms_mean = 112.5;
    r.scene[0].nxcnt = "memcpy_n=9.0";
    lv.nxcnt = "memcpy_n=1.5";
    const std::string text = format(b, r);
    for (const char* want : {"nxbench=2\n", "status=ok\n", "build=bench abc1234\n", "nro_sha256=ab\n", "cpu_mhz=1020,1020\n",
                             "scenes=title,select,hub,level\n", "scene.title.status=ok\n", "scene.title.ms_mean=112.50\n",
                             "scene.select.ms_mean=na\n", "scene.level.draws_f=na\n", "scene.hub.cpu_c0_ms_f=na\n",
                             // v1 keys = the level scene, so old tools still read the file
                             "scene.title.nxcnt=memcpy_n=9.0\n", "\nnxcnt=memcpy_n=1.5\n", "frames=3\n", "fps_p50=30.30\n", "ft_max_ms=40.00\n", "input_active_pct=90.0\n",
                             "hist_le_ms=", "env.NWIIU_A=1\nenv.NWIIU_B=2\n"})
        require(text.find(want) != std::string::npos, std::string("report has ") + want + "\n" + text);
}

static void save_copy() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / ("nxbench_test_" + std::to_string(std::rand()));
    fs::remove_all(root);
    fs::create_directories(root / "save/slot-255");
    std::ofstream(root / "save/slot-255/savedata.dat") << "progress";
    std::string h1, h2, err;
    require(copy_save(root / "save", root / "bench-run-save", h1, err), err);
    std::ofstream(root / "bench-run-save/slot-255/savedata.dat") << "game wrote";
    std::ofstream(root / "bench-run-save/stale") << "x";
    require(copy_save(root / "save", root / "bench-run-save", h2, err), err);
    std::string back;
    std::ifstream(root / "bench-run-save/slot-255/savedata.dat") >> back;
    require(h1 == h2 && back == "progress" && !fs::exists(root / "bench-run-save/stale"), "fresh copy each run");
    std::string orig;
    std::ifstream(root / "save/slot-255/savedata.dat") >> orig;
    require(orig == "progress", "source untouched");
    require(!copy_save(root / "save", root / "save", h2, err) && fs::exists(root / "save/slot-255/savedata.dat"),
            "never wipes a folder not named bench-run-save");
    require(!copy_save(root / "none", root / "bench-run-save", h2, err), "missing source fails");
    fs::remove_all(root);
}

int main() {
    config_words();
    // 100 frames: 50 x 33 ms, 40 x 40 ms, 9 x 50 ms, 1 x 250 ms
    std::vector<float> ms;
    for (int i = 0; i < 40; ++i) ms.push_back(40);
    ms.push_back(250);
    for (int i = 0; i < 50; ++i) ms.push_back(33);
    for (int i = 0; i < 9; ++i) ms.push_back(50);
    const FrameStats s = frame_stats(ms);
    require(s.frames == 100 && near(s.fps_p50, 1000.0 / 33) && near(s.fps_p10, 25) && near(s.fps_p1, 20), "percentiles");
    require(near(s.fps_mean, 100000.0 / (50 * 33 + 40 * 40 + 9 * 50 + 250)) && near(s.ft_max_ms, 250), "mean/max");
    require(s.hist[4] == 50 && s.hist[6] == 40 && s.hist[7] == 9 && s.hist[kBuckets - 1] == 1, "histogram");
    require(frame_stats({}).frames == 0, "empty");
    route_shape();
    scenes_ok();
    scenes_fail();
    accounting();
    chain();
    report();
    save_copy();
    std::puts("nx_selfbench_test OK");
    return 0;
}
