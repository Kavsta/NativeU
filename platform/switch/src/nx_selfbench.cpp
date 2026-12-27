// nxbench (2026-12-24): NWIIU_NX_BENCH=1, see nx/selfbench.h.
#include "nx/selfbench_nx.h"

#include "nx/env_overlay.h"
#include "nx/nx_platform.h"
#include "nx/sdl_nx.h"
#include "runtime/bench_counters.h"
#include "runtime/exec_counters.h"
#include "runtime/gate_cost.h"
#include "runtime/pad_read_stats.h"
#include "runtime/nx_count.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <stdexcept>
#include <sys/stat.h>

extern char** environ;

#ifndef NWIIU_NX_BUILD_TAG
#define NWIIU_NX_BUILD_TAG ""
#endif
#ifndef NWIIU_NX_CODEGEN_TAG
#define NWIIU_NX_CODEGEN_TAG ""
#endif

namespace nwii::nx::selfbench {
namespace {

constexpr uint32_t kMainGuestThread = 0x01000000u;  // the title's main guest thread (bench.csv thr= column)
constexpr const char* kChainLog = "/nxport/bench-chain.txt";

Bench g_bench;
Report g_report;
std::string g_entry_dir, g_title_dir;
ArmArg g_arm;
Chain g_chain;
Counters g_start;
bool g_samplers_on = false, g_sensors = false;

// svcGetInfo answers the idle tick count only for the calling core: one sleeping thread per core.
struct CoreSampler {
    Thread thread{};
    Semaphore go{}, done{};
    uint64_t idle{0};
    bool ok{false}, running{false};
} g_cores[kCores];

void sampler_main(void* arg) {
    auto& c = *static_cast<CoreSampler*>(arg);
    for (;;) {
        semaphoreWait(&c.go);
        u64 v = 0;
        c.ok = R_SUCCEEDED(svcGetInfo(&v, InfoType_IdleTickCount, INVALID_HANDLE, ~0ull));
        c.idle = v;
        semaphoreSignal(&c.done);
    }
}

// The samplers sleep on their semaphores until process exit (they own no memory the exit path frees: static storage).
void start_samplers() {
    if (g_samplers_on) return;
    g_samplers_on = true;
    for (int i = 0; i < kCores; ++i) {
        auto& c = g_cores[i];
        semaphoreInit(&c.go, 0);
        semaphoreInit(&c.done, 0);
        c.running = R_SUCCEEDED(threadCreate(&c.thread, sampler_main, &c, nullptr, 0x4000, 0x2B, i)) &&
                    R_SUCCEEDED(threadStart(&c.thread));
    }
}

Counters take(uint64_t swaps) {
    Counters s;
    for (auto& c : g_cores)
        if (c.running) semaphoreSignal(&c.go);
    for (int i = 0; i < kCores; ++i) {
        auto& c = g_cores[i];
        if (!c.running) continue;
        semaphoreWait(&c.done);
        s.idle[i] = c.idle;
        s.idle_ok[i] = c.ok;
    }
    s.tick = armGetSystemTick();
    s.swaps = swaps;
    const Handle handles[kThreads] = {guest_thread_handle(), render_thread_handle(), c0_thread_handle(),
                                      audio_thread_handle()};
    for (size_t i = 0; i < kThreads; ++i) {
        u64 v = 0;
        s.thread_ok[i] = handles[i] != INVALID_HANDLE &&
                         R_SUCCEEDED(svcGetInfo(&v, InfoType_ThreadTickCount, handles[i], ~0ull));
        s.thread_ticks[i] = v;
    }
    const auto gpu = nx_sdl_gpu_stats();
    s.draws = gpu.draws;
    s.uniform_bytes = gpu.uniform_bytes;
    s.dl_calls = runtime::benchcnt::dl_calls.load(std::memory_order_relaxed);
    s.ax_frames = runtime::benchcnt::ax_frames.load(std::memory_order_relaxed);
    s.main_instr = runtime::execcount::global().threads.total(kMainGuestThread);
    s.gpu_wait_ticks = g_probe.gpu_wait_ticks.load();
    auto& t = runtime::gatecost::totals();
    s.hold_main_ns = t.hold_cum[1].load(std::memory_order_relaxed);
    for (const auto& h : t.hold_cum) s.hold_all_ns += h.load(std::memory_order_relaxed);
    s.wait_main_ns = t.main_wait_cum.load(std::memory_order_relaxed);
    const NxPadActivity pad = nx_sdl_pad_activity();
    s.samples = pad.samples;
    s.input_samples = pad.fake_samples;
    s.counts = runtime::cnt::snapshot();
    return s;
}

// ---- confounders ----
struct Sensors {
    std::string cpu, gpu, mem, temp, charger, battery, mode;
} g_first, g_last;

std::string mhz(PcvModuleId id) {
    ClkrstSession s{};
    u32 hz = 0;
    if (!hosversionAtLeast(8, 0, 0) || R_FAILED(clkrstOpenSession(&s, id, 3))) return "na";
    const bool ok = R_SUCCEEDED(clkrstGetClockRate(&s, &hz));
    clkrstCloseSession(&s);
    return ok ? std::to_string(hz / 1000000u) : "na";
}

// Only where the services are real (hbmenu), or NWIIU_NX_BENCH_SENSORS=1: an emulator may abort on them.
Sensors read_sensors() {
    Sensors r;
    r.mode = appletGetOperationMode() == AppletOperationMode_Console ? "docked" : "handheld";
    r.cpu = r.gpu = r.mem = r.temp = r.charger = r.battery = "na";
    if (!g_sensors) return r;
    if (R_SUCCEEDED(clkrstInitialize())) {
        r.cpu = mhz(PcvModuleId_CpuBus);
        r.gpu = mhz(PcvModuleId_GPU);
        r.mem = mhz(PcvModuleId_EMC);
        clkrstExit();
    }
    if (R_SUCCEEDED(psmInitialize())) {
        PsmChargerType type{};
        u32 charge = 0;
        if (R_SUCCEEDED(psmGetChargerType(&type))) r.charger = std::to_string(static_cast<int>(type));
        if (R_SUCCEEDED(psmGetBatteryChargePercentage(&charge))) r.battery = std::to_string(charge);
        psmExit();
    }
    if (hosversionAtLeast(10, 0, 0) && R_SUCCEEDED(tsInitialize())) {
        TsSession s{};
        float c = 0;
        if (R_SUCCEEDED(tsOpenSession(&s, TsDeviceCode_LocationExternal))) {  // SoC
            if (R_SUCCEEDED(tsSessionGetTemperature(&s, &c))) r.temp = std::to_string(static_cast<int>(c + 0.5f));
            tsSessionClose(&s);
        }
        tsExit();
    }
    return r;
}

std::string file_sha256(const char* path) {
    std::FILE* f = path != nullptr ? std::fopen(path, "rb") : nullptr;
    if (f == nullptr) return "na";
    Sha256Context ctx;
    sha256ContextCreate(&ctx);
    std::vector<char> buf(256 * 1024);
    for (size_t n; (n = std::fread(buf.data(), 1, buf.size(), f)) != 0;) sha256ContextUpdate(&ctx, buf.data(), n);
    std::fclose(f);
    unsigned char hash[32];
    sha256ContextGetHash(&ctx, hash);
    std::string out;
    char b[3];
    for (const unsigned char c : hash) {
        std::snprintf(b, sizeof b, "%02x", c);
        out += b;
    }
    return out;
}

std::string g_nro_sha;

// ---- chain ----
void chain_log(const std::string& line) {
    std::FILE* f = std::fopen(kChainLog, "a");
    if (f == nullptr) return;
    std::fprintf(f, "%s\n", line.c_str());
    std::fclose(f);
    fsdevCommitDevice("sdmc");
}

bool load_chain(const std::string& path, std::string& error) {
    std::string text;
    if (!read_text(path, text)) return error = "cannot read " + path, false;
    return parse_chain(text, g_chain, error);
}

// Loads arm `arm` of the chain when this process ends.
bool next_load(size_t arm, const std::string& chain_path, const std::string& id, std::string& error) {
    const std::string& nro = g_chain.arms[arm].nro;
    struct stat st {};
    if (stat(nro.c_str(), &st) != 0) return error = "no NRO " + nro, false;
    const std::string argv = next_argv(nro, chain_path, arm, id);
    if (R_FAILED(envSetNextLoad(("sdmc:" + nro).c_str(), argv.c_str()))) return error = "envSetNextLoad failed", false;
    return true;
}

void finish_scene(size_t i, uint64_t swaps, bool was_scoring) {
    g_probe.recording.store(false);
    std::vector<uint64_t> ticks;
    {
        std::lock_guard<std::mutex> lock(g_probe.mu);
        ticks.swap(g_probe.present_ticks);
    }
    if (!was_scoring) return;
    std::vector<float> ms;
    const double per_ms = static_cast<double>(armGetSystemTickFreq()) / 1000.0;
    for (size_t k = 1; k < ticks.size(); ++k)
        ms.push_back(static_cast<float>(static_cast<double>(ticks[k] - ticks[k - 1]) / per_ms));
    score(g_report.scene[i], g_start, take(swaps), per_ms, std::move(ms), runtime::gatecost::on());
    g_last = read_sensors();
    const SceneResult& r = g_report.scene[i];
    log("nxbench: scene %s %s swaps=%llu ms/swap=%.2f draws/f=%.0f", kScenes[i].name, g_bench.scene[i].status,
        static_cast<unsigned long long>(r.swaps), r.ms_mean, r.draws_f);
    boot_markf("nxbench: scene %s %s ms/swap=%.2f", kScenes[i].name, g_bench.scene[i].status, r.ms_mean);
}

void finish() {
    for (char** e = environ; e != nullptr && *e != nullptr; ++e)
        if (std::strncmp(*e, "NWIIU_", 6) == 0) g_report.env.emplace_back(*e);
    const auto pair = [&](const char* k, const std::string& a, const std::string& b) { g_report.head.emplace_back(k, a + "," + b); };
    g_report.head.emplace_back("nro_sha256", g_nro_sha);
    g_report.head.emplace_back("applet_type", std::to_string(static_cast<int>(appletGetAppletType())));
    pair("mode_start_end", g_first.mode, g_last.mode);
    pair("cpu_mhz", g_first.cpu, g_last.cpu);
    pair("gpu_mhz", g_first.gpu, g_last.gpu);
    pair("mem_mhz", g_first.mem, g_last.mem);
    pair("temp_c", g_first.temp, g_last.temp);
    pair("charger_type", g_first.charger, g_last.charger);
    pair("battery_pct", g_first.battery, g_last.battery);
    if (g_arm.present) {
        g_report.head.emplace_back("chain_id", g_arm.id);
        g_report.head.emplace_back("chain_arm", std::to_string(g_arm.arm + 1) + "/" + std::to_string(g_chain.arms.size()));
        g_report.head.emplace_back("chain_label", g_arm.arm < g_chain.arms.size() ? g_chain.arms[g_arm.arm].label : "?");
    } else {
        g_report.head.emplace_back("chain_id", "none");
    }
    const std::string text = format(g_bench, g_report);
    char name[64] = "bench.txt";
    const std::time_t now = std::time(nullptr);
    if (const std::tm* tm = std::localtime(&now)) std::strftime(name, sizeof name, "bench-%Y%m%d-%H%M%S.txt", tm);
    const auto write = [&](const std::string& path) {
        std::FILE* f = std::fopen(path.c_str(), "w");
        if (f == nullptr) return false;
        bool good = std::fwrite(text.data(), 1, text.size(), f) == text.size();
        good = std::fclose(f) == 0 && good;
        return good;
    };
    std::string path = g_entry_dir + "/" + name;
    bool written = write(path);
    if (!written) written = write(path = g_title_dir + "/" + name);
    write("/nxport/bench-last.txt");  // the laptop rig collects sdmc:/nxport/*.txt
    const std::string status = g_bench.status();
    if (g_arm.present) {
        const std::string tag = "id=" + g_arm.id + " arm=" + std::to_string(g_arm.arm + 1) + "/" +
                                std::to_string(g_chain.arms.size());
        chain_log(tag + " done status=" + status + " report=" + (written ? path : std::string("WRITE FAILED")));
        std::string error;
        if (status != "ok") chain_log(tag + " CHAIN ENDED: " + status);
        else if (g_arm.arm + 1 < g_chain.arms.size() && !next_load(g_arm.arm + 1, g_arm.chain, g_arm.id, error))
            chain_log(tag + " CHAIN ENDED: " + error);
    }
    fsdevCommitDevice("sdmc");
    log("nxbench: %s report=%s%s", status.c_str(), path.c_str(), written ? "" : " (WRITE FAILED)");
    boot_markf("nxbench: %s report %s", status.c_str(), written ? path.c_str() : "WRITE FAILED");
}

}  // namespace

bool arm(int argc, char** argv, const char* title_dir) {
    const auto get = [](const char* k) { return static_cast<const char*>(std::getenv(k)); };
    g_bench.cfg = config(get);
    if (!g_bench.cfg.on) return true;
    const char* argv0 = argc > 0 && argv != nullptr ? argv[0] : nullptr;
    g_title_dir = title_dir;
    g_entry_dir = argv0 != nullptr ? envov::folder_of(argv0) : std::string();
    if (g_entry_dir.empty() || g_entry_dir == "/") g_entry_dir = g_title_dir;
    g_arm = parse_args(argc, argv);
    std::string error;
    if (g_arm.present) {
        if (!load_chain(g_arm.chain, error) || g_arm.arm >= g_chain.arms.size()) {
            chain_log("id=" + g_arm.id + " CHAIN ENDED: " + (error.empty() ? "bad arm number" : error));
            return false;
        }
        chain_log("id=" + g_arm.id + " arm=" + std::to_string(g_arm.arm + 1) + "/" + std::to_string(g_chain.arms.size()) +
                  " label=" + g_chain.arms[g_arm.arm].label + " start nro=" + g_chain.arms[g_arm.arm].nro);
    } else if (const char* path = std::getenv("NWIIU_NX_BENCH_CHAIN"); path != nullptr && path[0] != '\0') {
        // the launched entry only starts arm 1; without envSetNextLoad (emulator) it is one ordinary bench run
        if (!envHasNextLoad()) {
            log("nxbench: chain unsupported by this loader: one run of this entry");
        } else {
            char id[32] = "chain";
            const std::time_t now = std::time(nullptr);
            if (const std::tm* tm = std::localtime(&now)) std::strftime(id, sizeof id, "%Y%m%d-%H%M%S", tm);
            const std::string chain = sd_path(path);
            if (load_chain(chain, error) && next_load(0, chain, id, error))
                chain_log(std::string("id=") + id + " chain " + chain + " arms=" + std::to_string(g_chain.arms.size()));
            else
                chain_log(std::string("id=") + id + " CHAIN ENDED: " + error);
            log("nxbench: chain %s %s", chain.c_str(), error.empty() ? "starting" : error.c_str());
            return false;
        }
    }
    // the scenes are defined by the built-in route's segments: a route from env.txt is replaced
    setenv("NWIIU_NX_FAKE_HID", kRoute, 1);
    setenv("NWIIU_GATE_COST", "1", 0);
    for (const char* k : {"NWIIU_EXIT_SWAP", "NWIIU_PAD_SCRIPT", "NWIIU_SAVE_ROOT"}) unsetenv(k);
    if (const char* v = std::getenv("NWIIU_NX_BENCH_CAPTURE"); v == nullptr || std::strcmp(v, "1") != 0)
        unsetenv("NWIIU_NX_CAPTURE");  // =1: rig proof frames
    const char* entry = std::getenv("NWIIU_NX_ENTRY");
    g_report.entry = entry != nullptr ? entry : g_entry_dir;
    g_report.build = std::string(NWIIU_NX_BUILD_TAG) + " codegen=" + NWIIU_NX_CODEGEN_TAG + " built=" __DATE__ " " __TIME__;
    const char* sensors = std::getenv("NWIIU_NX_BENCH_SENSORS");
    g_sensors = sensors != nullptr ? std::strcmp(sensors, "1") == 0 : envHasNextLoad();
    g_nro_sha = file_sha256(argv0);
    g_probe.present_ticks.reserve(2048);
    log("nxbench: on, scenes title/select/hub/level by swap windows; do not touch the pad");
    return true;
}

bool enabled() { return g_bench.cfg.on; }

std::string prepare_save(const std::string& title_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path src = title_dir + "/bench-save";  // the fixed test save (benchmark save 11), if staged
    if (const char* v = std::getenv("NWIIU_NX_BENCH_SAVE")) src = v;
    else if (!fs::is_directory(src, ec)) src = title_dir + "/save";  // else a copy of the player's save (read only)
    const std::string dst = title_dir + "/bench-run-save";
    std::string error;
    if (!copy_save(src, dst, g_report.save_hash, error)) throw std::runtime_error("nxbench: " + error);
    g_report.save_source = src.string();
    log("nxbench: save copy %s -> %s hash=%s", src.string().c_str(), dst.c_str(), g_report.save_hash.c_str());
    return dst;
}

bool tick() {
    if (!g_bench.cfg.on || g_bench.done) return false;
    int segment = 0, segments = 0;
    uint64_t t0[nwii::nx::FakeHidRoute::kMaxSeg]{};
    nx_sdl_fake_route(&segment, &segments, t0);
    // the route's swap clock (runtime/pad_read_stats.h), not the present count
    const uint64_t swaps = runtime::pad_stats::counters().swap.load(std::memory_order_relaxed);
    const bool was_scoring = g_bench.scoring;
    const Step step = g_bench.step(swaps, armTicksToNs(armGetSystemTick()) / 1000000ull, segment, t0);
    if (step.start) {
        start_samplers();
        {
            std::lock_guard<std::mutex> lock(g_probe.mu);
            g_probe.present_ticks.clear();
        }
        if (step.scene == 0 || g_first.mode.empty()) g_first = g_last = read_sensors();
        g_start = take(swaps);
        g_probe.recording.store(true);
        log("nxbench: scene %s from swap %llu", kScenes[step.scene].name, static_cast<unsigned long long>(swaps));
    }
    if (step.end) finish_scene(static_cast<size_t>(step.scene), swaps, was_scoring);
    if (!step.done) return false;
    finish();
    return true;
}

}  // namespace nwii::nx::selfbench
