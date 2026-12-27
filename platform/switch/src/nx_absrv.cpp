// nxabwifi (2026-12-26): NWIIU_NX_ABSRV=1 in-boot A/B debug server (protocol + live words: nx/ab_proto.h).
// Default off: absrv_start() returns at once and absrv_note_present() is one relaxed load.
// Safety: before listening it resolves the Nintendo probe hosts (must all be blocked by Atmosphere dns_mitm), reads
// the Exosphere emuMMC / blank_prodinfo config items through spl (no raw PRODINFO, no keys) and refuses to start on a
// real DNS answer or a sysNAND boot; only private-LAN peers are accepted, one client at a time.
#include <switch.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <mutex>
#include <vector>


#include "nx/ab_proto.h"
#include "nx/netdbg.h"
#include "nx/live_cmd.h"
#include "nx/shader_ovr.h"
#include "nx/shot.h"
#include "runtime/live_words.h"
#include "runtime/memory.h"
#include "nx/nx_platform.h"
#include "nx/sdl_nx.h"
#include "runtime/thr_census.h"

extern char** environ;

// nxlive49: SDL_GPU shim side (sdl_nx/nx_sdl_gpu.cpp)
void nx_gpu_dump_arm(uint64_t present);
std::vector<nwii::nx::shovr::DrawRec> nx_gpu_dump_take();
std::string nx_gpu_ovr_stats();

namespace nwii::nx {
namespace {
namespace ab = nwii::nx::ab;
namespace tc = nwii::runtime::thrcensus;
namespace nd = nwii::nx::netdbg;

std::atomic<bool> g_on{false};
std::atomic<bool> g_stop{false};
ab::TickRing<1024> g_presents;
Thread g_thread;
bool g_thread_made = false;
int g_port = ab::kDefaultPort;
int g_win_ms = ab::kDefaultWinMs;
ab::Preflight g_pre;
std::string g_arm = "-";
bool g_settle = true;
// nxnetdbg NWIIU_NX_NETDBG=1: log mirror ring (producers = any nx::log caller), guest memory for PEEK / WATCH
std::atomic<bool> g_netdbg{false};
nd::LogRing<nd::kRingBytes> g_ring;
std::atomic<const runtime::GuestMemory*> g_mem{nullptr};
int g_stats_ms_default = nd::kDefaultStatsMs;
// nxlive49 SHOT: server asks (1), the present loop reads back and hands the RGBA over (2)
std::atomic<int> g_shot_state{0};
std::mutex g_shot_mu;
std::vector<uint8_t> g_shot_px;
uint32_t g_shot_w = 0, g_shot_h = 0;
uint64_t g_shot_last_ms = 0;

double ticks_ms(uint64_t t) { return static_cast<double>(t) * 1000.0 / static_cast<double>(armGetSystemTickFreq()); }

void run_preflight() {
    std::string hosts[sizeof ab::kProbeHosts / sizeof *ab::kProbeHosts + sizeof ab::kConnTestHosts / sizeof *ab::kConnTestHosts];
    size_t nh = 0;
    for (const char* h : ab::kProbeHosts) hosts[nh++] = h;
    for (const char* h : ab::kConnTestHosts) hosts[nh++] = h;
    for (size_t hi = 0; hi < nh; ++hi) {
        const char* host = hosts[hi].c_str();
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        const int rc = getaddrinfo(host, nullptr, &hints, &res);
        uint32_t addrs[8];
        size_t n = 0;
        for (addrinfo* p = res; p != nullptr && n < 8; p = p->ai_next)
            if (p->ai_family == AF_INET)
                addrs[n++] = ntohl(reinterpret_cast<sockaddr_in*>(p->ai_addr)->sin_addr.s_addr);
        if (res) freeaddrinfo(res);
        const ab::Dns d = ab::classify_dns(rc == 0, addrs, n);
        ab::record_probe(g_pre, host, d);
        log("nxabwifi: dns %s rc=%d n=%zu first=%u.%u.%u.%u -> %s", host, rc, n, n ? addrs[0] >> 24 : 0,
            n ? (addrs[0] >> 16) & 255 : 0, n ? (addrs[0] >> 8) & 255 : 0, n ? addrs[0] & 255 : 0,
            d == ab::Dns::real ? (ab::is_conntest_host(host) ? "open (conntest, informational)" : "REAL") : "blocked");
    }
    if (R_SUCCEEDED(splInitialize())) {  // Exosphere config items (Atmosphere extension, read only)
        u64 v = 0;
        if (R_SUCCEEDED(splGetConfig(static_cast<SplConfigItem>(65007), &v))) g_pre.emummc_type = static_cast<int>(v);
        if (R_SUCCEEDED(splGetConfig(static_cast<SplConfigItem>(65005), &v))) g_pre.blank_prodinfo = v ? 1 : 0;
        splExit();
    }
}

bool send_line(int fd, const std::string& s) {
    std::string l = s + "\n";
    const char* p = l.data();
    size_t left = l.size();
    while (left) {
        const ssize_t w = send(fd, p, left, 0);
        if (w <= 0) return false;
        p += w;
        left -= static_cast<size_t>(w);
    }
    return true;
}

std::string words_line() {
    std::string s = "WORDS";
    for (const char* k : ab::kLiveWords) {
        const char* v = std::getenv(k);
        s += std::string(" ") + k + "=" + (v && v[0] ? v : "-");
    }
    return s;
}

std::string handle(const ab::Cmd& c, bool& quit) {
    switch (c.op) {
    case ab::Op::hello: {
        char b[ab::kMaxLine];
        std::snprintf(b, sizeof b, "HELLO nxab 1 port=%d win_ms=%d core3=%d live=NWIIU_NX_CORE3,NWIIU_NX_GUEST_PRIO pre=",
                      g_port, g_win_ms, core3_usable() ? 1 : 0);
        return b + ab::format_preflight(g_pre);
    }
    case ab::Op::words: return words_line();
    case ab::Op::set: {
        if (!ab::is_live_word(c.a.c_str())) return "ERR SET " + c.a + " not a live word (boot only)";
        char why[96];
        const bool ok = live_set_word(c.a.c_str(), c.b.c_str(), why, sizeof why);
        g_settle = true;
        log("nxabwifi: SET %s %s -> %s (%s)", c.a.c_str(), c.b.c_str(), ok ? "ok" : "ERR", why);
        return std::string(ok ? "OK SET " : "ERR SET ") + c.a + " " + (ok ? c.b + " " : "") + why;
    }
    case ab::Op::arm:
        g_arm = c.a;
        g_settle = true;
        log("nxabwifi: ARM %s", c.a.c_str());
        return "OK ARM " + c.a;
    case ab::Op::quit: quit = true; return "BYE";
    case ab::Op::bad: break;
    }
    return "ERR bad command";
}

// nxnetdbg: copy guest bytes for PEEK / WATCH. Read only; the runtime's fast-read page bits (mapped, readable, not a
// traced page) and the host window's committed granules must both say yes, so nothing faults in and no host address
// outside the guest arena is ever read.
bool read_guest(uint32_t addr, uint32_t len, uint8_t* out, const char** why) {
    const runtime::GuestMemory* gm = g_mem.load(std::memory_order_acquire);
    if (gm == nullptr) { *why = "guest memory not ready"; return false; }
    const uint8_t* p = gm->fast_read_span(addr, len);
    if (p == nullptr) { *why = "page not mapped or not fast-readable"; return false; }
    if (!window_resident(p, len)) { *why = "page not resident (no fault-in)"; return false; }
    std::memcpy(out, p, len);
    return true;
}

struct DbgState {
    bool log_on{false};
    int stats_ms{0};
    uint64_t stats_due{}, stats_tick{}, stats_presents{}, stats_draws{};
    uint64_t sent_dropped{};
    nd::Watches watches;
    tc::Snapshot cpu{};
};

uint64_t now_us() { return armTicksToNs(armGetSystemTick()) / 1000; }

std::string handle_dbg(const nd::Cmd& c, DbgState& st) {
    char b[ab::kMaxLine];
    switch (c.op) {
    case nd::Op::bad: return "ERR " + c.why;
    case nd::Op::log:
        st.log_on = c.on;
        if (c.on && st.stats_ms == 0) st.stats_ms = g_stats_ms_default;
        st.stats_due = armGetSystemTick();
        std::snprintf(b, sizeof b, "OK LOG %s ring_used=%llu dropped=%llu stats_ms=%d", c.on ? "on" : "off",
                      static_cast<unsigned long long>(g_ring.used()), static_cast<unsigned long long>(g_ring.dropped()),
                      st.stats_ms);
        return b;
    case nd::Op::stats:
        st.stats_ms = c.ms;
        st.stats_due = armGetSystemTick();
        std::snprintf(b, sizeof b, "OK STATS %d", c.ms);
        return b;
    case nd::Op::peek: {
        uint8_t buf[nd::kMaxPeek];
        const char* why = "";
        if (!read_guest(c.addr, c.len, buf, &why)) return std::string("ERR PEEK ") + why;
        std::snprintf(b, sizeof b, "P %08x ", c.addr);
        return b + nd::hex_bytes(buf, c.len);
    }
    case nd::Op::watch: {
        const char* why = "";
        const int id = st.watches.add(c.addr, c.type, c.hz, now_us(), &why);
        if (id < 0) return std::string("ERR WATCH ") + why;
        std::snprintf(b, sizeof b, "OK WATCH %d %08x %s %d", id, c.addr, nd::type_name(c.type), c.hz);
        return b;
    }
    case nd::Op::unwatch:
        std::snprintf(b, sizeof b, "OK UNWATCH %zu", st.watches.remove(c.id));
        return b;
    case nd::Op::sym: return "ERR SYM no guest symbol table in this build";
    case nd::Op::none: break;
    }
    return "ERR bad command";
}

// ---- nxlive49 live words / SHOT / SHADER / DRAWS
namespace lw = nwii::runtime::livew;
namespace lc = nwii::nx::livecmd;
namespace so = nwii::nx::shovr;
namespace sh = nwii::nx::shot;

uint64_t now_ms() { return armTicksToNs(armGetSystemTick()) / 1000000; }
void sleep_ms(int ms) { svcSleepThread(static_cast<int64_t>(ms) * 1000000); }

bool send_bytes(int fd, const uint8_t* p, size_t left) {
    while (left) {
        const ssize_t w = send(fd, p, left, 0);
        if (w <= 0) return false;
        p += w;
        left -= static_cast<size_t>(w);
    }
    return true;
}

std::string live_set(const std::string& word, const std::string& value) {
    const int i = lw::find(word.c_str());
    if (i < 0) return "ERR SET " + word + " not a live word (boot only; LIST live)";
    const lw::Spec& sp = lw::kSpecs[i];
    std::string why;
    if (sp.dom == lw::Dom::audio && (!std::getenv("NWIIU_NX_AUDIO_TRIAL") ||
        std::getenv("NWIIU_AUDIO_DIRECT") || !std::getenv("NWIIU_AUDIO_DEVICE_ADAPT") ||
        std::strcmp(std::getenv("NWIIU_AUDIO_DEVICE_ADAPT"), "1") != 0 ||
        !std::getenv("NWIIU_AUDIO_DEVICE_CLOCK") || std::strcmp(std::getenv("NWIIU_AUDIO_DEVICE_CLOCK"), "1") != 0))
        return "ERR SET " + word + " requires an enabled AX experiment at boot";
    if (sp.dom == lw::Dom::platform) {  // nxabwifi live words: applied now by the server thread
        char w2[96];
        if (!live_set_word(word.c_str(), value.c_str(), w2, sizeof w2)) return "ERR SET " + word + " " + w2;
        const uint32_t g = lw::registry().set(i, value.c_str(), &why);
        if (g) lw::registry().ack(lw::Dom::platform, g);
        log("nxlive: SET %s=%s applied (platform) %s", word.c_str(), value.c_str(), w2);
        return "OK SET " + word + " " + value + " applied=platform";
    }
    const uint32_t g = lw::registry().set(i, value.c_str(), &why);
    if (!g) return "ERR SET " + word + " " + why;
    g_settle = true;
    const uint64_t t0 = now_ms();
    while (lw::registry().applied(sp.dom) < g && now_ms() - t0 < 1500) sleep_ms(5);
    const bool ok = lw::registry().applied(sp.dom) >= g;
    log("nxlive: SET %s=%s gen=%u %s %s after %llu ms", word.c_str(), value.c_str(), g, ok ? "applied" : "pending",
        lw::dom_name(sp.dom), static_cast<unsigned long long>(now_ms() - t0));
    char b[200];
    std::snprintf(b, sizeof b, "OK SET %s %s %s=%s gen=%u", word.c_str(), value.c_str(), ok ? "applied" : "pending",
                  lw::dom_name(sp.dom), g);
    return b;
}

bool send_list(int fd, int what) {
    if (what != 1) {
        for (int i = 0; i < lw::kCount; ++i) {
            const lw::Spec& sp = lw::kSpecs[i];
            const std::string v = lw::registry().value(i);
            char b[400];
            std::snprintf(b, sizeof b, "LW %s=%s dom=%s src=%s values=%s  # %s", sp.name, v.empty() ? "-" : v.c_str(),
                          lw::dom_name(sp.dom), lw::registry().overridden(i) ? "live" : "boot", sp.values, sp.what);
            if (!send_line(fd, b)) return false;
        }
    }
    if (what != 0) {
        for (char** e = environ; e && *e; ++e) {
            if (std::strncmp(*e, "NWIIU_", 6) != 0) continue;
            const char* eq = std::strchr(*e, '=');
            if (!eq) continue;
            const std::string name(*e, static_cast<size_t>(eq - *e));
            if (lw::find(name.c_str()) >= 0) continue;
            if (!send_line(fd, "LB " + name + "=" + std::string(eq + 1).substr(0, 160) + " boot-only")) return false;
        }
    }
    return send_line(fd, "OK LIST");
}

bool do_shot(int fd, const lc::Cmd& c) {
    const uint64_t t = now_ms();
    if (!sh::shot_allowed(g_shot_last_ms, t)) return send_line(fd, "ERR SHOT at most one per second");
    g_shot_last_ms = t;
    g_shot_state.store(1, std::memory_order_relaxed);
    while (g_shot_state.load(std::memory_order_acquire) != 2 && now_ms() - t < 3000) sleep_ms(5);
    std::vector<uint8_t> px;
    uint32_t w = 0, h = 0;
    {
        std::lock_guard<std::mutex> l(g_shot_mu);
        px.swap(g_shot_px);
        w = g_shot_w;
        h = g_shot_h;
    }
    g_shot_state.store(0, std::memory_order_relaxed);
    if (px.empty() || px.size() < size_t{w} * h * 4) return send_line(fd, "ERR SHOT no picture (read-back failed, splash, or no present in 3 s)");
    uint32_t ow = 0, oh = 0;
    const std::vector<uint8_t> rgb = sh::downscale_rgb(px.data(), w, h, c.factor, ow, oh);
    const std::vector<uint8_t> out = c.ppm ? sh::ppm(rgb, ow, oh) : sh::png(rgb, ow, oh);
    char b[128];
    std::snprintf(b, sizeof b, "B shot %zu %s %u %u present=%llu ms=%llu", out.size(), c.ppm ? "ppm" : "png", ow, oh,
                  static_cast<unsigned long long>(nx_sdl_presents()), static_cast<unsigned long long>(now_ms() - t));
    return send_line(fd, b) && send_bytes(fd, out.data(), out.size());
}

bool do_draws(int fd) {
    const uint64_t p = nx_sdl_presents();
    const uint64_t target = p + 2;  // the next whole frame
    nx_gpu_dump_arm(target);
    const uint64_t t = now_ms();
    while (nx_sdl_presents() < target + 1 && now_ms() - t < 3000) sleep_ms(5);
    const auto recs = nx_gpu_dump_take();
    for (size_t i = 0; i < recs.size(); ++i)
        if (!send_line(fd, so::format_draw(i, recs[i]))) return false;
    char b[320];
    std::snprintf(b, sizeof b, "OK DRAWS n=%zu present=%llu %s", recs.size(), static_cast<unsigned long long>(target),
                  nx_gpu_ovr_stats().c_str());
    return send_line(fd, b);
}

// Reads exactly n payload bytes: first from buf (bytes already received after the command line), then the socket.
bool read_payload(int fd, std::string& buf, size_t n, std::vector<uint8_t>& out) {
    const uint64_t t = now_ms();
    while (buf.size() < n) {
        if (now_ms() - t > 10000) return false;
        pollfd pf{fd, POLLIN, 0};
        if (poll(&pf, 1, 200) <= 0) continue;
        char rb[16384];
        const ssize_t r = recv(fd, rb, sizeof rb, 0);
        if (r <= 0) return false;
        buf.append(rb, static_cast<size_t>(r));
    }
    out.assign(buf.begin(), buf.begin() + static_cast<long>(n));
    buf.erase(0, n);
    return true;
}

// false = the connection is gone
bool handle_live(int fd, const lc::Cmd& c, std::string& buf) {
    switch (c.op) {
    case lc::Op::bad: return send_line(fd, "ERR " + c.why);
    case lc::Op::set: return send_line(fd, live_set(c.word, c.value));
    case lc::Op::get: {
        const int i = lw::find(c.word.c_str());
        if (i >= 0) {
            const std::string v = lw::registry().value(i);
            return send_line(fd, "G " + c.word + "=" + (v.empty() ? "-" : v) + " live src=" +
                                     (lw::registry().overridden(i) ? "live" : "boot") + " dom=" + lw::dom_name(lw::kSpecs[i].dom));
        }
        const char* v = std::getenv(c.word.c_str());
        return send_line(fd, "G " + c.word + "=" + (v && v[0] ? v : "-") + " boot-only");
    }
    case lc::Op::list: return send_list(fd, c.list_what);
    case lc::Op::shot: return do_shot(fd, c);
    case lc::Op::draws: return do_draws(fd);
    case lc::Op::sh_clear:
        so::store().clear();
        log("nxlive: SHADER clear");
        return send_line(fd, "OK SHADER clear");
    case lc::Op::sh_list: {
        bool ok = true;
        so::store().copy().each([&](const so::Key& k, so::Mode m) {
            char b[96];
            std::snprintf(b, sizeof b, "SO %s/%d %s", so::format_key(k.hash, k.stage).c_str(), k.bits, so::mode_name(m));
            ok = ok && send_line(fd, b);
        });
        return ok && send_line(fd, "OK SHADER list " + nx_gpu_ovr_stats());
    }
    case lc::Op::sh_override:
    case lc::Op::sh_revert: {
        const so::Mode m = c.op == lc::Op::sh_revert ? so::Mode::none : c.mode;
        if (!so::store().set(c.key, m)) return send_line(fd, "ERR SHADER table full");
        log("nxlive: SHADER %s %s", c.key_text.c_str(), so::mode_name(m));
        return send_line(fd, "OK SHADER " + c.key_text + " " + so::mode_name(m));
    }
    case lc::Op::sh_inject: {
        std::vector<uint8_t> pay;
        if (!read_payload(fd, buf, c.bytes, pay)) return false;  // short payload = protocol out of step: drop client
        std::string why;
        if (!so::dksh_ok(pay.data(), pay.size(), c.key.stage, &why)) return send_line(fd, "ERR SHADER inject " + why);
        const uint32_t crc = sh::crc32(pay.data(), pay.size());
        if (!so::store().set(c.key, so::Mode::inject, std::make_shared<const std::vector<uint8_t>>(std::move(pay))))
            return send_line(fd, "ERR SHADER table full");
        log("nxlive: SHADER inject %s %u B crc=%08x", c.key_text.c_str(), c.bytes, crc);
        char b[160];
        std::snprintf(b, sizeof b, "OK SHADER %s inject %u B crc=%08x", c.key_text.c_str(), c.bytes, crc);
        return send_line(fd, b);
    }
    case lc::Op::none: break;
    }
    return send_line(fd, "ERR bad command");
}

// Log lines, drop notice, watch samples and the stats line that are due; false = send failed.
bool pump_dbg(int fd, DbgState& st);

struct Last {
    uint64_t tick{}, presents{}, draws{}, pcursor{}, prev_present{};
    tc::Snapshot cpu{};
};

std::string window_line(Last& l, uint64_t seq) {
    const uint64_t now = armGetSystemTick();
    const uint64_t pr = nx_sdl_presents();
    const uint64_t dr = nx_sdl_gpu_stats().draws;
    ab::WinIn in;
    in.ms = ticks_ms(now - l.tick);
    in.frames = pr - l.presents;
    in.draws = dr - l.draws;
    g_presents.drain(&l.pcursor, [&](uint64_t t) {
        if (l.prev_present && t > l.prev_present) in.intervals_ms.push_back(ticks_ms(t - l.prev_present));
        l.prev_present = t;
    });
    if (tc::cpu_on()) {
        const tc::Snapshot s = tc::snapshot();
        auto ms = [&](tc::Role r) { return static_cast<double>(s.cpu_ns[r] - l.cpu.cpu_ns[r]) / 1e6; };
        in.main_cpu_ms = ms(tc::kMain);
        in.render_cpu_ms = ms(tc::kRender);
        in.cafe0_cpu_ms = ms(tc::kCafe0);
        l.cpu = s;
    }
    l.tick = now;
    l.presents = pr;
    l.draws = dr;
    const std::string line = ab::format_w(seq, g_arm, g_settle, ab::compute(in));
    if (std::getenv("NWIIU_NX_AUDIO_TRIAL")) {
        std::string times;
        for (const auto dt : in.intervals_ms) times += " " + std::to_string((unsigned long long)(dt*1000+0.5));
        log("nxpresent: seq=%llu frames=%llu us%s",(unsigned long long)seq,(unsigned long long)in.frames,times.c_str());
    }
    g_settle = false;
    return line;
}

bool pump_dbg(int fd, DbgState& st) {
    if (st.log_on) {
        bool ok = true;
        std::string out;
        g_ring.drain([&](const char* p, size_t n) {
            out.append("L ", 2);
            out.append(p, n);
            out.push_back('\n');
            if (out.size() > 16384) { ok = ok && send_line(fd, out.substr(0, out.size() - 1)); out.clear(); }
        }, 512);
        if (!out.empty()) { out.pop_back(); ok = ok && send_line(fd, out); }
        if (!ok) return false;
        const uint64_t d = g_ring.dropped();
        if (d != st.sent_dropped) {
            char b[64];
            std::snprintf(b, sizeof b, "D dropped=%llu", static_cast<unsigned long long>(d));
            st.sent_dropped = d;
            if (!send_line(fd, b)) return false;
        }
    }
    bool ok = true;
    st.watches.due(now_us(), [&](const nd::Watch& w) {
        uint8_t v[8];
        const char* why = "";
        char b[160];
        if (read_guest(w.addr, nd::type_size(w.type), v, &why))
            std::snprintf(b, sizeof b, "V %d %08x %s %s", w.id, w.addr, nd::type_name(w.type), nd::format_value(w.type, v).c_str());
        else
            std::snprintf(b, sizeof b, "V %d %08x %s ERR %s", w.id, w.addr, nd::type_name(w.type), why);
        ok = ok && send_line(fd, b);
    });
    if (!ok) return false;
    if (st.stats_ms > 0) {
        const uint64_t now = armGetSystemTick();
        if (now >= st.stats_due) {
            const uint64_t pr = nx_sdl_presents();
            const uint64_t dr = nx_sdl_gpu_stats().draws;
            if (st.stats_tick != 0) {
                const double f = static_cast<double>(pr - st.stats_presents);
                const double ms = ticks_ms(now - st.stats_tick);
                double main_ms = -1;
                if (tc::cpu_on()) {
                    const tc::Snapshot s = tc::snapshot();
                    main_ms = static_cast<double>(s.cpu_ns[tc::kMain] - st.cpu.cpu_ns[tc::kMain]) / 1e6;
                    st.cpu = s;
                }
                if (!send_line(fd, nd::format_stats(pr, pr - st.stats_presents, f > 0 ? ms / f : 0,
                                                    main_ms < 0 || f == 0 ? -1 : main_ms / f,
                                                    f > 0 ? static_cast<double>(dr - st.stats_draws) / f : 0,
                                                    g_ring.used(), g_ring.dropped())))
                    return false;
            } else if (tc::cpu_on()) {
                st.cpu = tc::snapshot();
            }
            st.stats_tick = now;
            st.stats_presents = pr;
            st.stats_draws = dr;
            st.stats_due = now + armNsToTicks(static_cast<uint64_t>(st.stats_ms) * 1'000'000ull);
        }
    }
    return true;
}

void serve(int lfd) {
    uint64_t seq = 0;
    while (!g_stop.load()) {
        pollfd pl{lfd, POLLIN, 0};
        if (poll(&pl, 1, 500) <= 0) continue;
        sockaddr_in peer{};
        socklen_t pn = sizeof peer;
        const int fd = accept(lfd, reinterpret_cast<sockaddr*>(&peer), &pn);
        if (fd < 0) continue;
        const uint32_t pa = ntohl(peer.sin_addr.s_addr);
        // Restrict debug sessions to the configured host. Missing or invalid addresses deny all peers.
        in_addr allowed{};
        const char* expected = std::getenv("NWIIU_NX_DEBUG_PEER");
        if (!expected || inet_pton(AF_INET, expected, &allowed) != 1 ||
            allowed.s_addr != peer.sin_addr.s_addr || !nd::peer_ok(pa, ab::peer_is_lan(pa))) {
            log("nxabwifi: refused peer %u.%u.%u.%u (outside configured debug peer)", pa >> 24, (pa >> 16) & 255, (pa >> 8) & 255, pa & 255);
            close(fd);
            continue;
        }
        log("nxabwifi: client %u.%u.%u.%u", pa >> 24, (pa >> 16) & 255, (pa >> 8) & 255, pa & 255);
        Last l;
        l.tick = armGetSystemTick();
        l.presents = nx_sdl_presents();
        l.draws = nx_sdl_gpu_stats().draws;
        g_presents.drain(&l.pcursor, [&](uint64_t t) { l.prev_present = t; });
        if (tc::cpu_on()) l.cpu = tc::snapshot();
        std::string buf;
        bool quit = false;
        DbgState st;
        const bool dbg = g_netdbg.load(std::memory_order_relaxed);
        while (!g_stop.load() && !quit) {
            const uint64_t due = l.tick + armNsToTicks(static_cast<uint64_t>(g_win_ms) * 1'000'000ull);
            const uint64_t now = armGetSystemTick();
            int wait_ms = now >= due ? 0 : static_cast<int>(ticks_ms(due - now)) + 1;
            if (dbg) {  // nxnetdbg: log pump every 20 ms while LOG is on; watches / stats on their own schedule
                if (st.log_on) wait_ms = std::min(wait_ms, 20);
                const uint64_t wu = st.watches.wait_us(now_us());
                if (wu != UINT64_MAX) wait_ms = std::min(wait_ms, static_cast<int>(wu / 1000));
                if (st.stats_ms > 0) {
                    const uint64_t t = armGetSystemTick();
                    wait_ms = std::min(wait_ms, t >= st.stats_due ? 0 : static_cast<int>(ticks_ms(st.stats_due - t)) + 1);
                }
            }
            pollfd pf{fd, POLLIN, 0};
            const int pr = poll(&pf, 1, wait_ms);
            if (pr > 0) {
                char rb[256];
                const ssize_t r = recv(fd, rb, sizeof rb, 0);
                if (r <= 0) break;
                buf.append(rb, static_cast<size_t>(r));
                if (buf.size() > 4 * ab::kMaxLine && buf.find('\n') == std::string::npos) break;  // no newline in sight: drop the client (nxlive49: an inject payload may follow a line)
                size_t nl;
                while ((nl = buf.find('\n')) != std::string::npos) {
                    const std::string line = buf.substr(0, nl);
                    buf.erase(0, nl + 1);
                    if (dbg) {
                        const lc::Cmd lcmd = lc::parse(line.c_str());  // nxlive49 first
                        if (lcmd.op != lc::Op::none) {
                            if (!handle_live(fd, lcmd, buf)) { quit = true; break; }
                            continue;
                        }
                        const nd::Cmd dc = nd::parse(line.c_str());
                        if (dc.op != nd::Op::none) {
                            if (!send_line(fd, handle_dbg(dc, st))) { quit = true; break; }
                            continue;
                        }
                    }
                    if (!send_line(fd, handle(ab::parse_cmd(line.c_str()), quit))) { quit = true; break; }
                }
            }
            if (dbg && !pump_dbg(fd, st)) break;
            if (armGetSystemTick() >= due && !send_line(fd, window_line(l, ++seq))) break;
        }
        close(fd);
        log("nxabwifi: client gone");
    }
}

void thread_main(void*) {
    run_preflight();
    const char* why = "";
    if (!ab::preflight_ok(g_pre, &why)) {
        log("nxabwifi: REFUSED to start the server: %s (%s)", why, ab::format_preflight(g_pre).c_str());
        boot_markf("nxabwifi: REFUSED to start the server: %s (%s)", why, ab::format_preflight(g_pre).c_str());
        g_netdbg.store(false, std::memory_order_relaxed);  // nxnetdbg: no server, no ring
        return;
    }
    const int lfd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(g_port));
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    const int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (lfd < 0 || bind(lfd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || listen(lfd, 1) != 0) {
        log("nxabwifi: listen on port %d failed (errno %d)", g_port, errno);
        if (lfd >= 0) close(lfd);
        g_netdbg.store(false, std::memory_order_relaxed);
        return;
    }
    u32 ip = gethostid();
    log("nxabwifi: server on %u.%u.%u.%u:%d win_ms=%d (%s)", ip & 255, (ip >> 8) & 255, (ip >> 16) & 255, ip >> 24,
        g_port, g_win_ms, ab::format_preflight(g_pre).c_str());
    boot_markf("nxabwifi: server on %u.%u.%u.%u:%d (%s)", ip & 255, (ip >> 8) & 255, (ip >> 16) & 255, ip >> 24, g_port,
               ab::format_preflight(g_pre).c_str());
    serve(lfd);
    close(lfd);
}

}  // namespace

void absrv_note_present(uint64_t tick) {
    if (g_on.load(std::memory_order_relaxed)) g_presents.push(tick);
}

void netdbg_push(const char* line) {
    if (g_netdbg.load(std::memory_order_relaxed)) g_ring.push(line);
}

bool netdbg_shot_wanted() { return g_shot_state.load(std::memory_order_relaxed) == 1; }

void netdbg_shot_put(std::vector<uint8_t>&& rgba, uint32_t w, uint32_t h) {
    {
        std::lock_guard<std::mutex> l(g_shot_mu);
        g_shot_px = std::move(rgba);
        g_shot_w = w;
        g_shot_h = h;
    }
    g_shot_state.store(2, std::memory_order_release);
}

void netdbg_set_memory(const void* guest_memory) {
    g_mem.store(static_cast<const runtime::GuestMemory*>(guest_memory), std::memory_order_release);
}

bool netdbg_word() {
    const char* d = std::getenv("NWIIU_NX_NETDBG");
    return d != nullptr && d[0] == '1';
}

void absrv_start() {
    const char* v = std::getenv("NWIIU_NX_ABSRV");
    const bool dbg = netdbg_word();
    if (!dbg && (v == nullptr || v[0] != '1')) return;
    if (dbg) {
        if (const char* m = std::getenv("NWIIU_NX_NETDBG_STATS_MS")) {
            const int n = std::atoi(m);
            if (n == 0 || (n >= 100 && n <= 10000)) g_stats_ms_default = n;
        }
        g_netdbg.store(true, std::memory_order_relaxed);  // from here every nx::log line also goes to the ring
        log("nxnetdbg: NWIIU_NX_NETDBG=1 log ring %zu KiB, stats_ms=%d, peek/watch read only (implies NWIIU_NX_ABSRV=1)",
            nd::kRingBytes >> 10, g_stats_ms_default);
    }
    if (const char* p = std::getenv("NWIIU_NX_ABSRV_PORT")) {
        const int n = std::atoi(p);
        if (n > 1024 && n < 65536) g_port = n;
    }
    if (const char* w = std::getenv("NWIIU_NX_ABSRV_MS")) {
        const int n = std::atoi(w);
        if (n >= 100 && n <= 10000) g_win_ms = n;
    }
    if (R_FAILED(socketInitializeDefault())) log("nxabwifi: socketInitializeDefault failed (already up via nxlink?)");
    g_on.store(true);
    // low priority, core 3 when the probe allowed it, else the worker core (2); never the guest core
    const int core = core3_usable() ? 3 : 2;
    // 0x3C needs an NPDM that allows priority 60 (the forwarder's does); 0x3B (time-sliced) otherwise
    bool made = R_SUCCEEDED(threadCreate(&g_thread, thread_main, nullptr, nullptr, 0x10000, 0x3C, core));
    if (!made) made = R_SUCCEEDED(threadCreate(&g_thread, thread_main, nullptr, nullptr, 0x10000, 0x3B, core));
    if (made && R_SUCCEEDED(threadStart(&g_thread))) {
        g_thread_made = true;
        log("nxabwifi: NWIIU_NX_ABSRV=1 server thread on core %d (preflight first)", core);
    } else {
        log("nxabwifi: server thread not started");
    }
}

void absrv_stop() {
    if (!g_thread_made) return;
    g_stop.store(true);
    threadWaitForExit(&g_thread);
    threadClose(&g_thread);
    g_thread_made = false;
}

}  // namespace nwii::nx
