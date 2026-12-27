#pragma once
// nxabwifi (2026-12-26): in-boot A/B over the LAN. NWIIU_NX_ABSRV=1 (default off) starts a tiny TCP text server
// (port NWIIU_NX_ABSRV_PORT, default 28780) that switches LIVE words, marks arm boundaries and streams one stats line
// per window (NWIIU_NX_ABSRV_MS, default 500 ms). Host side: tools/nxdbg/nxab.py (ABBA, mean +- 95 %).
// Pure parts here (no libnx/sockets), unit tested in tests/nx_ab_proto_test.cpp; server in src/nx_absrv.cpp.
//
// Protocol: one ASCII line per message, '\n' terminated, at most kMaxLine bytes.
//   client -> server                      server -> client
//   HELLO                                 HELLO nxab 1 port=.. win_ms=.. live=<words> pre=<preflight summary>
//   WORDS                                 WORDS <word>=<value> ... (current live values)
//   SET <WORD> <value>                    OK SET <WORD> <value> | ERR SET <WORD> <why>
//   ARM <name>                            OK ARM <name>        (next windows carry arm=<name>, first one settle=1)
//   QUIT                                  BYE
//                                         W seq=.. arm=.. settle=0|1 ms=.. frames=.. wall_ms_f=.. main_ms_f=..
//                                           render_ms_f=.. cafe0_ms_f=.. draws_f=.. pi_mean=.. pi_p95=.. pi_max=.. pi_n=..
// CPU columns need the thread CPU census (the server sets NWIIU_NX_THREAD_CPU=1 unless it is set); -1 = not known.
//
// LIVE words (safe to change mid-run: they only re-mask or re-prioritise existing threads, no state is rebuilt):
//   NWIIU_NX_CORE3  audio|helper|cafe2|off (combinations; "worker" is boot only)
//   NWIIU_NX_GUEST_PRIO  guest main thread priority (0x1C..0x3F, "off" = 0x3B)
// Everything else (codegen, renderer, shader, memory, pacing words) is read once at start: change it with a reboot of
// the title (separate launches, card env), never through SET.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace nwii::nx::ab {

inline constexpr int kDefaultPort = 28780;
inline constexpr int kDefaultWinMs = 500;
inline constexpr size_t kMaxLine = 256;

inline constexpr const char* kLiveWords[] = {"NWIIU_NX_CORE3", "NWIIU_NX_GUEST_PRIO"};
inline bool is_live_word(const char* w) {
    for (const char* k : kLiveWords)
        if (w != nullptr && std::strcmp(w, k) == 0) return true;
    return false;
}

enum class Op : uint8_t { bad, hello, words, set, arm, quit };
struct Cmd {
    Op op{Op::bad};
    std::string a, b;  // SET: word, value; ARM: name
};

// Arm names / values: printable, no spaces, <= 48 chars.
inline bool token_ok(const std::string& s) {
    if (s.empty() || s.size() > 48) return false;
    for (const char c : s)
        if (c <= ' ' || c > '~') return false;
    return true;
}

inline Cmd parse_cmd(const char* line) {
    Cmd c;
    if (line == nullptr) return c;
    std::string s(line);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    if (s.size() > kMaxLine) return c;
    std::vector<std::string> t;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == ' ') ++i;
        size_t j = i;
        while (j < s.size() && s[j] != ' ') ++j;
        if (j > i) t.push_back(s.substr(i, j - i));
        i = j;
    }
    if (t.empty()) return c;
    const std::string& k = t[0];
    if (k == "HELLO" && t.size() == 1) c.op = Op::hello;
    else if (k == "WORDS" && t.size() == 1) c.op = Op::words;
    else if (k == "QUIT" && t.size() == 1) c.op = Op::quit;
    else if (k == "ARM" && t.size() == 2 && token_ok(t[1])) { c.op = Op::arm; c.a = t[1]; }
    else if (k == "SET" && t.size() == 3 && token_ok(t[1]) && token_ok(t[2])) { c.op = Op::set; c.a = t[1]; c.b = t[2]; }
    return c;
}

// ---- per-window stats
struct WinIn {
    double ms{};          // window wall time
    uint64_t frames{};    // presents in the window
    double main_cpu_ms{-1}, render_cpu_ms{-1}, cafe0_cpu_ms{-1};  // CPU ms in the window, -1 = unknown
    uint64_t draws{};
    std::vector<double> intervals_ms;  // present-to-present intervals that ended in this window
};
struct WinOut {
    uint64_t frames{};
    double ms{}, wall_ms_f{}, main_ms_f{-1}, render_ms_f{-1}, cafe0_ms_f{-1}, draws_f{};
    double pi_mean{}, pi_p95{}, pi_max{};
    size_t pi_n{};
};

// p95 by nearest rank on a copy.
inline double pct(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    size_t r = static_cast<size_t>(std::ceil(p * static_cast<double>(v.size())));
    if (r == 0) r = 1;
    return v[std::min(r, v.size()) - 1];
}

inline WinOut compute(const WinIn& in) {
    WinOut o;
    o.frames = in.frames;
    o.ms = in.ms;
    const double f = in.frames ? static_cast<double>(in.frames) : 0.0;
    o.wall_ms_f = f > 0 ? in.ms / f : 0;
    auto per = [&](double v) { return v < 0 || f == 0 ? -1.0 : v / f; };
    o.main_ms_f = per(in.main_cpu_ms);
    o.render_ms_f = per(in.render_cpu_ms);
    o.cafe0_ms_f = per(in.cafe0_cpu_ms);
    o.draws_f = f > 0 ? static_cast<double>(in.draws) / f : 0;
    o.pi_n = in.intervals_ms.size();
    if (o.pi_n) {
        double s = 0, mx = 0;
        for (const double x : in.intervals_ms) { s += x; mx = std::max(mx, x); }
        o.pi_mean = s / static_cast<double>(o.pi_n);
        o.pi_max = mx;
        o.pi_p95 = pct(in.intervals_ms, 0.95);
    }
    return o;
}

inline std::string format_w(uint64_t seq, const std::string& arm, bool settle, const WinOut& o) {
    char b[kMaxLine + 64];
    std::snprintf(b, sizeof b,
                  "W seq=%llu arm=%s settle=%d ms=%.1f frames=%llu wall_ms_f=%.3f main_ms_f=%.3f render_ms_f=%.3f "
                  "cafe0_ms_f=%.3f draws_f=%.1f pi_mean=%.3f pi_p95=%.3f pi_max=%.3f pi_n=%zu",
                  static_cast<unsigned long long>(seq), arm.empty() ? "-" : arm.c_str(), settle ? 1 : 0, o.ms,
                  static_cast<unsigned long long>(o.frames), o.wall_ms_f, o.main_ms_f, o.render_ms_f, o.cafe0_ms_f,
                  o.draws_f, o.pi_mean, o.pi_p95, o.pi_max, o.pi_n);
    return b;
}

// Reads one key=value of a W line (tests + host tools); false when absent.
inline bool w_field(const std::string& line, const char* key, double& out) {
    const std::string k = std::string(" ") + key + "=";
    const size_t p = line.find(k);
    if (p == std::string::npos) return false;
    out = std::strtod(line.c_str() + p + k.size(), nullptr);
    return true;
}

// ---- present tick ring (render thread writes, server thread reads; a slow reader just loses old ticks)
template <size_t N> struct TickRing {
    static_assert((N & (N - 1)) == 0, "power of two");
    uint64_t t[N]{};
    uint64_t head{};  // written with __atomic builtins (header used on host + Switch)
    void push(uint64_t tick) {
        const uint64_t h = __atomic_load_n(&head, __ATOMIC_RELAXED);
        t[h & (N - 1)] = tick;
        __atomic_store_n(&head, h + 1, __ATOMIC_RELEASE);
    }
    // Ticks pushed since *cursor (at most N - 1 newest), oldest first; advances *cursor.
    template <typename Fn> size_t drain(uint64_t* cursor, Fn&& fn) const {
        const uint64_t h = __atomic_load_n(&head, __ATOMIC_ACQUIRE);
        uint64_t c = *cursor;
        if (h - c > N - 1) c = h - (N - 1);
        size_t n = 0;
        for (; c < h; ++c, ++n) fn(t[c & (N - 1)]);
        *cursor = h;
        return n;
    }
};

// ---- network safety preflight
// One DNS answer: lookup_ok = the resolver returned addresses; addrs = IPv4 in host order.
enum class Dns : uint8_t { blocked, real };
inline bool addr_is_block(uint32_t a) { return (a >> 24) == 127 || a == 0; }
inline Dns classify_dns(bool lookup_ok, const uint32_t* addrs, size_t n) {
    if (!lookup_ok || n == 0) return Dns::blocked;  // NXDOMAIN / no answer: nothing reachable
    for (size_t i = 0; i < n; ++i)
        if (!addr_is_block(addrs[i])) return Dns::real;
    return Dns::blocked;
}
// SERVICE hosts the preflight resolves; all must come back blocked (loopback / 0.0.0.0 / unresolvable).
inline constexpr const char* kProbeHosts[] = {
    "sun.hac.lp1.d4c.nintendo.net", "atum.hac.lp1.d4c.nintendo.net", "api.accounts.nintendo.com", "accounts.nintendo.com",
    "dauth-lp1.ndas.srv.nintendo.net", "aauth-lp1.ndas.srv.nintendo.net", "receive-lp1.dg.srv.nintendo.net",
    "bugyo.hac.lp1.eshop.nintendo.net"};
// CONNECTION-TEST hosts: the card's hosts file deliberately points them at a 90DNS-style test server so the Switch's
// internet test passes. Informational only: logged, never counted toward dns_real.
inline constexpr const char* kConnTestHosts[] = {"conntest.nintendowifi.net", "ctest.cdn.nintendo.net"};

// Peers allowed to connect: private LAN ranges only (10/8, 172.16/12, 192.168/16, 169.254/16), host order.
inline bool peer_is_lan(uint32_t a) {
    return (a >> 24) == 10 || (a >> 20) == ((172u << 4) | 1u) || (a >> 16) == ((192u << 8) | 168u) ||
           (a >> 16) == ((169u << 8) | 254u);
}

// emummc_type: Exosphere config item 65007 (0 = sysNAND, 1 = partition, 2 = file), -1 = not readable.
// blank_prodinfo: item 65005 (0/1), -1 = not readable.
struct Preflight {
    int dns_real{};      // SERVICE probe hosts that resolved to a real address
    int dns_blocked{};   // SERVICE probe hosts blocked
    int conntest_open{}; // connection-test hosts that resolve to a real address (informational)
    int emummc_type{-1};
    int blank_prodinfo{-1};
};
// Fold one probe result in; connection-test names never count toward dns_real / dns_blocked.
inline bool is_conntest_host(const char* host) {
    for (const char* h : kConnTestHosts)
        if (std::strcmp(h, host) == 0) return true;
    return false;
}
inline void record_probe(Preflight& p, const char* host, Dns d) {
    if (is_conntest_host(host)) { if (d == Dns::real) ++p.conntest_open; return; }
    (d == Dns::real ? p.dns_real : p.dns_blocked)++;
}
// Server may start only with every probe host blocked and not on a known sysNAND boot.
inline bool preflight_ok(const Preflight& p, const char** why) {
    if (p.dns_real > 0) { *why = "a Nintendo host resolved to a real address (DNS block not active)"; return false; }
    if (p.dns_blocked == 0) { *why = "no DNS probe ran"; return false; }
    if (p.emummc_type == 0) { *why = "sysNAND boot (emuMMC only)"; return false; }
    *why = "ok";
    return true;
}
inline std::string format_preflight(const Preflight& p) {
    char b[160];
    std::snprintf(b, sizeof b, "dns_blocked=%d dns_real=%d emummc=%s blank_prodinfo=%s", p.dns_blocked, p.dns_real,
                  p.emummc_type < 0 ? "unknown" : p.emummc_type == 0 ? "no(sysnand)" : "yes",
                  p.blank_prodinfo < 0 ? "unknown" : p.blank_prodinfo ? "on" : "off");
    return b;
}

}  // namespace nwii::nx::ab
