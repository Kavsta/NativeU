#pragma once
// nxbench (2026-12-24): NWIIU_NX_BENCH=1 = self-running benchmark on the console (default off). Pure logic here (host
// tested, tests/nx_selfbench_test.cpp); the Switch side (cores, threads, files) is src/nx_selfbench.cpp.
// v2: a built-in route plays title -> file select -> world map (hub) -> level on a COPY of the save; four scenes are
// scored in SWAP windows (kScenes: same swaps = same content at any speed), the report goes to
// <entry folder>/bench-<time>.txt (key=value) and the NRO exits. NWIIU_NX_BENCH_CHAIN=<file> runs up to 4 entries in one
// launch (parse_chain). No PROF / SCHED_PHASE timers are turned on.
#include "runtime/nx_count.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace nwii::nx::selfbench {

// Route (nx/fake_hid.h; times are game swaps since the segment's file opened). Segments: 0 boot, 1 title, 2 file select,
// 3 play style, 4 world map (hub), 5 level. Title and file select press nothing until their windows are over. Hub: walk
// right/left pairs (net zero) for the window only, then the map navigation of the old rig route, 300 swaps later.
// Level: right 90 / left 90 for the whole window, plus jumps.
inline constexpr const char* kRoute =
    "swap:A:200:60:4;@env/title.gfa|A:510:60:4;@env/file_select.gfa|A:260:60:4;@play_style_window|A:40:60:4;"
    "@WORLDMAP_000|A:128:0:4,A:368:0:4,A:608:0:4,RIGHT:800:150:60:1400,LEFT:875:150:60:1400,UP:1500:0:40,"
    "RIGHT:1900:0:15,DOWN:2100:0:10,A:2500:100:4;@drawenv/map0|RIGHT:300:180:90,LEFT:390:180:90,B:330:90:24";

// A scene is scored over swaps [anchor + settle, anchor + settle + window), anchor = the swap its route segment opened.
struct SceneDef {
    const char* name;
    int segment;
    uint64_t settle, window;
};
inline constexpr size_t kSceneCount = 4;
inline constexpr SceneDef kScenes[kSceneCount] = {
    {"title", 1, 150, 300}, {"select", 2, 100, 120}, {"hub", 4, 800, 600}, {"level", 5, 300, 900}};

struct Config {
    bool on{false};
    uint64_t timeout_s{600};  // without progress (a scene start/end or a new route segment)
};

inline uint64_t word_u64(const char* v, uint64_t def, uint64_t lo, uint64_t hi) {
    if (v == nullptr || *v == '\0') return def;
    char* end = nullptr;
    const unsigned long long n = std::strtoull(v, &end, 10);
    if (end == v || *end != '\0') return def;
    return std::clamp<uint64_t>(n, lo, hi);
}

template <class Get>
Config config(Get get) {
    Config c;
    const char* on = get("NWIIU_NX_BENCH");
    c.on = on != nullptr && on[0] == '1' && on[1] == '\0';
    c.timeout_s = word_u64(get("NWIIU_NX_BENCH_TIMEOUT_S"), 600, 10, 7200);
    return c;
}

struct SceneState {
    const char* status{"missing"};
    uint64_t anchor{0}, start{0}, end{0};
};

struct Step {
    int scene{-1};
    bool start{false}, end{false}, done{false};
};

struct Bench {
    Config cfg;
    SceneState scene[kSceneCount];
    size_t cur{0};
    bool scoring{false}, done{false}, started{false};
    uint64_t progress_ms{0};
    int last_segment{0};

    // Once per main-loop turn. segment = the route's active segment, seg_t0[k] = swap at which segment k started.
    // At most one scene start or end per call; a scene's end is where the call saw it (>= anchor + settle + window).
    Step step(uint64_t swaps, uint64_t now_ms, int segment, const uint64_t* seg_t0) {
        Step r;
        if (done) return r;
        if (!started || segment != last_segment) {
            started = true;
            last_segment = segment;
            progress_ms = now_ms;
        }
        const SceneDef& d = kScenes[cur];
        SceneState& s = scene[cur];
        if (segment >= d.segment) {
            s.anchor = seg_t0[d.segment];
            const uint64_t from = s.anchor + d.settle, to = from + d.window;
            // the next anchor came inside the window: its input and content replaced this scene's
            if (segment > d.segment && seg_t0[d.segment + 1] < to && !(scoring && swaps >= to)) {
                s.status = "cut-short";
                s.end = swaps;
                r.scene = static_cast<int>(cur);
                r.end = scoring;
                next(now_ms, r);
                return r;
            }
            if (!scoring && swaps >= from) {
                scoring = true;
                s.start = swaps;
                s.status = "running";
                progress_ms = now_ms;
                r.scene = static_cast<int>(cur);
                r.start = true;
                return r;
            }
            if (scoring && swaps >= to) {  // planned end: the same content even when a turn starts it late
                s.status = "ok";
                s.end = swaps;
                r.scene = static_cast<int>(cur);
                r.end = true;
                next(now_ms, r);
                return r;
            }
        }
        if (now_ms - progress_ms >= cfg.timeout_s * 1000) {
            s.status = "route-timeout";
            s.end = swaps;
            r.scene = static_cast<int>(cur);
            r.end = scoring;
            scoring = false;
            done = r.done = true;
        }
        return r;
    }

    // "ok", or "<scene>:<status>" of the first scene that is not ok.
    std::string status() const {
        for (size_t i = 0; i < kSceneCount; ++i)
            if (std::strcmp(scene[i].status, "ok") != 0) return std::string(kScenes[i].name) + ":" + scene[i].status;
        return "ok";
    }

private:
    void next(uint64_t now_ms, Step& r) {
        scoring = false;
        progress_ms = now_ms;
        if (++cur == kSceneCount) {
            cur = kSceneCount - 1;
            done = r.done = true;
        }
    }
};

// Histogram bucket upper edges in ms (frame time <= edge); one more bucket holds the rest. 34.5 = a 30 fps vsync frame.
inline constexpr double kEdges[] = {17.5, 20, 25, 30, 34.5, 37, 42, 51, 68, 100, 200};
inline constexpr size_t kBuckets = sizeof(kEdges) / sizeof(kEdges[0]) + 1;

struct FrameStats {
    uint64_t frames{0};
    double fps_mean{0}, fps_p50{0}, fps_p10{0}, fps_p1{0}, ft_p50_ms{0}, ft_p90_ms{0}, ft_p99_ms{0}, ft_max_ms{0};
    uint64_t hist[kBuckets]{};
};

// fps_pN = 1000 / the frame time that only N % of frames exceed (nearest rank): p1 is the slow tail.
inline FrameStats frame_stats(std::vector<float> ms) {
    FrameStats s;
    s.frames = ms.size();
    if (ms.empty()) return s;
    double sum = 0;
    for (const float v : ms) {
        sum += v;
        size_t b = 0;
        while (b + 1 < kBuckets && double(v) > kEdges[b]) ++b;
        ++s.hist[b];
    }
    std::sort(ms.begin(), ms.end());
    const auto at = [&](unsigned pct) {  // smallest value with at least pct % of the frames at or below it
        const size_t rank = (ms.size() * pct + 99) / 100;
        return double(ms[std::max<size_t>(rank, 1) - 1]);
    };
    const auto fps = [](double t) { return t > 0 ? 1000.0 / t : 0.0; };
    s.fps_mean = sum > 0 ? 1000.0 * double(ms.size()) / sum : 0.0;
    s.ft_p50_ms = at(50);
    s.ft_p90_ms = at(90);
    s.ft_p99_ms = at(99);
    s.ft_max_ms = ms.back();
    s.fps_p50 = fps(at(50));
    s.fps_p10 = fps(at(90));
    s.fps_p1 = fps(at(99));
    return s;
}

// Counter snapshot, taken at a scene's start and end. Unavailable values keep their ok flag false.
inline constexpr size_t kThreads = 4;  // main guest thread, render, Cafe core 0 worker, audio
inline constexpr const char* kThreadNames[kThreads] = {"main", "render", "c0", "audio"};
inline constexpr int kCores = 3;       // the application cores
struct Counters {
    uint64_t tick{0}, swaps{0}, draws{0}, dl_calls{0}, main_instr{0}, uniform_bytes{0}, ax_frames{0};
    uint64_t gpu_wait_ticks{0}, hold_main_ns{0}, hold_all_ns{0}, wait_main_ns{0}, samples{0}, input_samples{0};
    uint64_t thread_ticks[kThreads]{}, idle[kCores]{};
    bool thread_ok[kThreads]{}, idle_ok[kCores]{};
    runtime::cnt::Snapshot counts;  // nxcnt
};

// -1 = not measured (printed "na"). *_f = per swap.
struct SceneResult {
    uint64_t swaps{0};
    double ms_mean{-1}, ms_p50{-1}, ms_p90{-1}, ms_p99{-1}, fps{-1};
    double draws_f{-1}, dl_f{-1}, main_instr_m_f{-1}, uniform_kb_f{-1};  // fingerprint
    double cpu_ms_f[kThreads]{-1, -1, -1, -1}, core_busy_pct[kCores]{-1, -1, -1}, main_busy_pct{-1};
    double gpu_wait_ms_f{-1}, gate_hold_main_ms_f{-1}, gate_hold_all_ms_f{-1}, gate_wait_main_ms_f{-1};
    double ax_frames_f{-1}, input_active_pct{-1};
    FrameStats stats;  // present-to-present frame times
    std::string nxcnt;  // "name=value ..." per swap over the window
};

inline void score(SceneResult& r, const Counters& a, const Counters& z, double ticks_per_ms, std::vector<float> frame_ms,
                  bool gate_on) {
    r = SceneResult{};
    r.stats = frame_stats(std::move(frame_ms));
    r.swaps = z.swaps - a.swaps;
    const double wall = static_cast<double>(z.tick - a.tick);
    if (r.swaps == 0 || wall <= 0 || ticks_per_ms <= 0) return;
    runtime::cnt::Snapshot from = a.counts;
    r.nxcnt = runtime::cnt::take_line(from, z.counts, r.swaps);
    const double n = static_cast<double>(r.swaps);
    const auto per = [&](uint64_t from, uint64_t to) { return static_cast<double>(to - from) / n; };
    r.ms_mean = wall / ticks_per_ms / n;
    r.fps = 1000.0 / r.ms_mean;
    if (r.stats.frames != 0) {
        r.ms_p50 = r.stats.ft_p50_ms;
        r.ms_p90 = r.stats.ft_p90_ms;
        r.ms_p99 = r.stats.ft_p99_ms;
    }
    r.draws_f = per(a.draws, z.draws);
    r.dl_f = per(a.dl_calls, z.dl_calls);
    r.main_instr_m_f = per(a.main_instr, z.main_instr) / 1e6;
    r.uniform_kb_f = per(a.uniform_bytes, z.uniform_bytes) / 1024.0;
    for (size_t i = 0; i < kThreads; ++i)
        if (a.thread_ok[i] && z.thread_ok[i]) r.cpu_ms_f[i] = per(a.thread_ticks[i], z.thread_ticks[i]) / ticks_per_ms;
    if (r.cpu_ms_f[0] >= 0) r.main_busy_pct = 100.0 * r.cpu_ms_f[0] / r.ms_mean;
    for (int i = 0; i < kCores; ++i)
        if (a.idle_ok[i] && z.idle_ok[i])
            r.core_busy_pct[i] = std::max(0.0, 100.0 - 100.0 * static_cast<double>(z.idle[i] - a.idle[i]) / wall);
    r.gpu_wait_ms_f = per(a.gpu_wait_ticks, z.gpu_wait_ticks) / ticks_per_ms;
    if (gate_on) {
        r.gate_hold_main_ms_f = per(a.hold_main_ns, z.hold_main_ns) / 1e6;
        r.gate_hold_all_ms_f = per(a.hold_all_ns, z.hold_all_ns) / 1e6;
        r.gate_wait_main_ms_f = per(a.wait_main_ns, z.wait_main_ns) / 1e6;
    }
    r.ax_frames_f = per(a.ax_frames, z.ax_frames);
    if (z.samples > a.samples)
        r.input_active_pct = 100.0 * static_cast<double>(z.input_samples - a.input_samples) /
                             static_cast<double>(z.samples - a.samples);
}

struct Report {
    std::string build, entry, save_source, save_hash;
    std::vector<std::pair<std::string, std::string>> head;  // confounders: clocks, dock, temperature, NRO hash, chain
    SceneResult scene[kSceneCount];
    std::vector<std::string> env;  // "NAME=value"
};

inline std::string format(const Bench& b, Report r) {
    std::string out = "nxbench=2\n";
    const auto line = [&](const std::string& k, const std::string& v) { out += k + "=" + v + "\n"; };
    const auto num = [](double v, int digits = 2) {
        if (v < 0) return std::string("na");
        char t[40];
        std::snprintf(t, sizeof t, "%.*f", digits, v);
        return std::string(t);
    };
    const auto u = [](uint64_t v) { return std::to_string(v); };
    line("status", b.status());
    line("build", r.build);
    line("entry", r.entry);
    line("save_source", r.save_source);
    line("save_hash", r.save_hash);
    for (const auto& [k, v] : r.head) line(k, v);
    std::string names;
    for (size_t i = 0; i < kSceneCount; ++i) names += (i ? "," : "") + std::string(kScenes[i].name);
    line("scenes", names);
    for (size_t i = 0; i < kSceneCount; ++i) {
        const SceneResult& s = r.scene[i];
        const SceneState& st = b.scene[i];
        const std::string p = "scene." + std::string(kScenes[i].name) + ".";
        line(p + "status", st.status);
        line(p + "anchor_swap", u(st.anchor));
        line(p + "start_swap", u(st.start));
        line(p + "end_swap", u(st.end));
        line(p + "swaps", u(s.swaps));
        line(p + "frames", u(s.stats.frames));
        const std::pair<const char*, double> values[] = {
            {"ms_mean", s.ms_mean}, {"ms_p50", s.ms_p50}, {"ms_p90", s.ms_p90}, {"ms_p99", s.ms_p99}, {"fps", s.fps},
            {"draws_f", s.draws_f}, {"dl_f", s.dl_f}, {"main_instr_m_f", s.main_instr_m_f},
            {"uniform_kb_f", s.uniform_kb_f}};
        for (const auto& [k, v] : values) line(p + k, num(v, std::strcmp(k, "main_instr_m_f") == 0 ? 3 : 2));
        for (size_t t = 0; t < kThreads; ++t) line(p + "cpu_" + kThreadNames[t] + "_ms_f", num(s.cpu_ms_f[t]));
        for (int c = 0; c < kCores; ++c) line(p + "core" + std::to_string(c) + "_busy_pct", num(s.core_busy_pct[c], 1));
        line(p + "gpu_wait_ms_f", num(s.gpu_wait_ms_f, 3));
        line(p + "gate_hold_main_ms_f", num(s.gate_hold_main_ms_f, 3));
        line(p + "gate_hold_all_ms_f", num(s.gate_hold_all_ms_f, 3));
        line(p + "gate_wait_main_ms_f", num(s.gate_wait_main_ms_f, 3));
        line(p + "ax_frames_f", num(s.ax_frames_f, 1));
        line(p + "input_active_pct", num(s.input_active_pct, 1));
        if (!s.nxcnt.empty()) line(p + "nxcnt", s.nxcnt);
    }
    // v1 keys (pull_bench.py, old reports): the level scene, which is what v1 scored
    const SceneResult& lv = r.scene[kSceneCount - 1];
    const FrameStats& f = lv.stats;
    line("level_swap", u(b.scene[kSceneCount - 1].anchor));
    line("start_swap", u(b.scene[kSceneCount - 1].start));
    line("end_swap", u(b.scene[kSceneCount - 1].end));
    line("window_s", num(lv.ms_mean < 0 ? -1 : lv.ms_mean * static_cast<double>(lv.swaps) / 1000.0));
    line("input_active_pct", num(lv.input_active_pct, 1));
    line("frames", u(f.frames));
    line("fps_mean", num(f.fps_mean));
    line("fps_p50", num(f.fps_p50));
    line("fps_p10", num(f.fps_p10));
    line("fps_p1", num(f.fps_p1));
    line("ft_p50_ms", num(f.ft_p50_ms));
    line("ft_max_ms", num(f.ft_max_ms));
    std::string edges, counts;
    for (size_t i = 0; i < kBuckets; ++i) {
        edges += (i ? "," : "") + (i + 1 < kBuckets ? num(kEdges[i], 1) : std::string("inf"));
        counts += (i ? "," : "") + u(f.hist[i]);
    }
    line("hist_le_ms", edges);
    line("hist_frames", counts);
    line("main_busy_pct", num(lv.main_busy_pct, 1));
    for (int i = 0; i < 4; ++i)
        line("core" + std::to_string(i) + "_busy_pct", num(i < kCores ? lv.core_busy_pct[i] : -1, 1));
    line("gpu_wait_ms_f", num(lv.gpu_wait_ms_f, 3));
    line("gate_hold_main_ms_f", num(lv.gate_hold_main_ms_f, 3));
    line("gate_hold_all_ms_f", num(lv.gate_hold_all_ms_f, 3));
    line("gate_wait_main_ms_f", num(lv.gate_wait_main_ms_f, 3));
    if (!lv.nxcnt.empty()) line("nxcnt", lv.nxcnt);  // nxcnt: level scene, like the other v1 keys
    std::sort(r.env.begin(), r.env.end());
    for (const auto& e : r.env) out += "env." + e + "\n";
    return out;
}

inline bool read_text(const std::string& path, std::string& out) {
    std::FILE* f = std::fopen(path.c_str(), "r");
    if (f == nullptr) return false;
    out.clear();
    char buf[1024];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) != 0 && out.size() < 16384;) out.append(buf, n);
    std::fclose(f);
    return true;
}

// NWIIU_NX_BENCH_CHAIN: one line per entry, "<label> <nro path> [env file]" ('#' comments, no spaces in paths, env
// default <nro folder>/env.txt), at most kMaxArms, run in file order (session protocol: R C1 C2 R). The launched entry
// only starts arm 0; every arm gets its number and the chain file as arguments and loads the next one when it is done.
inline constexpr size_t kMaxArms = 4;
struct Arm {
    std::string label, nro, env;
};
struct Chain {
    std::vector<Arm> arms;
};

inline std::string sd_path(std::string p) {  // "sdmc:/a" -> "/a"
    if (p.rfind("sdmc:", 0) == 0) p.erase(0, 5);
    return p;
}

inline bool parse_chain(const std::string& text, Chain& c, std::string& error) {
    c.arms.clear();
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::vector<std::string> w;
        for (size_t i = at; i < end;) {
            while (i < end && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r')) ++i;
            if (i >= end || text[i] == '#') break;
            size_t j = i;
            while (j < end && text[j] != ' ' && text[j] != '\t' && text[j] != '\r') ++j;
            w.push_back(text.substr(i, j - i));
            i = j;
        }
        at = end + 1;
        if (w.empty()) continue;
        if (w.size() < 2 || w.size() > 3) return error = "chain line needs: label nro [env]", false;
        Arm a{w[0], sd_path(w[1]), w.size() == 3 ? sd_path(w[2]) : std::string()};
        if (a.nro.empty() || a.nro[0] != '/' || (!a.env.empty() && a.env[0] != '/'))
            return error = "chain paths must be absolute: " + w[1], false;
        if (a.env.empty()) a.env = a.nro.substr(0, a.nro.rfind('/')) + "/env.txt";
        if (c.arms.size() == kMaxArms) return error = "more than 4 arms", false;
        c.arms.push_back(a);
    }
    if (c.arms.empty()) return error = "empty chain", false;
    return true;
}

struct ArmArg {
    bool present{false};
    std::string chain, id;
    size_t arm{0};
};

inline ArmArg parse_args(int argc, char** argv) {
    ArmArg r;
    bool has_arm = false;
    for (int i = 1; argv != nullptr && i < argc; ++i) {
        const std::string a = argv[i] != nullptr ? argv[i] : "";
        if (a.rfind("nxbench-chain=", 0) == 0) r.chain = a.substr(14);
        else if (a.rfind("nxbench-id=", 0) == 0) r.id = a.substr(11);
        else if (a.rfind("nxbench-arm=", 0) == 0) {
            r.arm = static_cast<size_t>(std::strtoull(a.c_str() + 12, nullptr, 10));
            has_arm = true;
        }
    }
    r.present = has_arm && !r.chain.empty();
    return r;
}

// The argument string for envSetNextLoad.
inline std::string next_argv(const std::string& nro, const std::string& chain, size_t arm, const std::string& id) {
    return "\"sdmc:" + nro + "\" nxbench-chain=" + chain + " nxbench-arm=" + std::to_string(arm) + " nxbench-id=" + id;
}

// Fresh copy of the save tree `src` at `dst` (the game then reads and writes only the copy). `dst` must be a folder
// named bench-run-save (it is wiped). hash = FNV-1a over relative paths and contents, in path order.
inline bool copy_save(const std::filesystem::path& src, const std::filesystem::path& dst, std::string& hash,
                      std::string& error) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (dst.filename() != "bench-run-save") return error = "destination is not bench-run-save", false;
    if (!fs::is_directory(src, ec)) return error = "no save folder " + src.string(), false;
    if (src.lexically_normal() == dst.lexically_normal()) return error = "source is the destination", false;
    fs::remove_all(dst, ec);
    fs::create_directories(dst, ec);
    if (ec) return error = "cannot create " + dst.string(), false;
    std::vector<std::string> files;
    for (fs::recursive_directory_iterator it(src, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string rel = it->path().string().substr(src.string().size() + 1);
        if (it->is_directory(ec)) fs::create_directories(dst / rel, ec);
        else files.push_back(rel);
    }
    if (ec) return error = "cannot list " + src.string(), false;
    std::sort(files.begin(), files.end());
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&](const char* p, size_t n) {
        for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<unsigned char>(p[i])) * 1099511628211ull;
    };
    std::vector<char> buf(64 * 1024);
    for (const auto& rel : files) {
        std::FILE* in = std::fopen((src / rel).string().c_str(), "rb");
        std::FILE* out = in ? std::fopen((dst / rel).string().c_str(), "wb") : nullptr;
        bool good = out != nullptr;
        mix(rel.data(), rel.size());
        while (good) {
            const size_t n = std::fread(buf.data(), 1, buf.size(), in);
            if (n == 0) break;
            mix(buf.data(), n);
            good = std::fwrite(buf.data(), 1, n, out) == n;
        }
        if (good) good = !std::ferror(in);
        if (out && std::fclose(out) != 0) good = false;
        if (in) std::fclose(in);
        if (!good) return error = "copy failed: " + rel, false;
    }
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(h));
    hash = b;
    return true;
}

// Hooks in the shim: cost one relaxed load while no benchmark is scoring.
struct Probe {
    std::atomic<bool> recording{false};
    std::atomic<uint64_t> gpu_wait_ticks{0};
    std::mutex mu;
    std::vector<uint64_t> present_ticks;  // under mu
};
inline Probe g_probe;

inline void note_present(uint64_t tick) {
    if (!g_probe.recording.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> lock(g_probe.mu);
    g_probe.present_ticks.push_back(tick);
}

}  // namespace nwii::nx::selfbench
