#pragma once
// nxnetdbg (2026-12-26): Wi-Fi live debug channel on top of the nxabwifi server (nx/ab_proto.h, src/nx_absrv.cpp).
// NWIIU_NX_NETDBG=1 (default off) implies NWIIU_NX_ABSRV=1 and keeps every nxabwifi safety rule (DNS preflight must
// see every Nintendo probe host blocked, emuMMC only, private-LAN / loopback peers only, one client, no outbound).
// Pure parts here (no libnx / sockets), unit tested in tests/nx_netdbg_test.cpp. Laptop: nxhw/tools/nxdbg.py.
//
// Extra protocol (one ASCII line each, '\n' terminated; nxab commands keep working on the same connection):
//   client -> server                       server -> client
//   LOG on|off                             OK LOG on|off       then  L <log line>   (every nx::log line, ring order)
//                                                                     D dropped=<total> (after the ring overflowed)
//   STATS <ms>  (0 = off, 100..10000)      OK STATS <ms>       then  S swaps=.. frames=.. wall_ms_f=.. main_ms_f=..
//                                                                       draws_f=.. ring_used=.. dropped=..
//   PEEK <addr> <len>   (len 1..256)       P <addr> <hex bytes, guest (big-endian) order> | ERR PEEK <why>
//   WATCH <addr> <type> <hz>               OK WATCH <id> ..    then  V <id> <addr> <type> <value> (at <hz>)
//       type u8|u16|u32|f32|f64, hz 1..60, at most kMaxWatches, total samples <= kMaxSamplesPerSec
//   UNWATCH <id>|all                       OK UNWATCH ..
//   SYM <name>                             ERR SYM no guest symbol table in this build
// Addresses: hex (0x prefix optional). Read only: nothing here writes guest or host memory. Every PEEK / WATCH address
// is checked against the Wii U guest map below and then, at read time, against the runtime's page attributes and the
// host window's committed granules (no fault-in, no host addresses).
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace nwii::nx::netdbg {

inline constexpr size_t kRingBytes = 256 * 1024;
inline constexpr size_t kMaxLogLine = 2040;   // longer lines are cut (nx::log's buffer is 2048)
inline constexpr uint32_t kMaxPeek = 256;
inline constexpr size_t kMaxWatches = 8;
inline constexpr int kMaxHz = 60;
inline constexpr int kMaxSamplesPerSec = 240;
inline constexpr int kDefaultStatsMs = 1000;

// ---- lock-free multi-producer / single-consumer byte ring (drop + count on overflow, producers never wait)
// Record = 8-byte header (atomic: bit 63 = committed, low 32 bits = payload length) + payload, padded to 8 bytes.
// Producers reserve space with one CAS on `reserve_`, copy, then publish the header with release. The consumer reads
// headers in order, stops at the first uncommitted one, zeroes each header it consumed and then advances `consumed_`
// (release), so a producer that sees the new `consumed_` (acquire) only ever writes over zeroed headers.
template <size_t N> class LogRing {
    static_assert(N >= 64 && (N % 8) == 0, "ring bytes: multiple of 8");

public:
    static constexpr uint64_t kCommitted = uint64_t{1} << 63;
    static constexpr size_t rec_bytes(size_t len) { return 8 + ((len + 7) & ~size_t{7}); }

    // false = dropped (ring full or line too long for the ring); never blocks.
    bool push(const char* s, size_t len) {
        if (len > kMaxLogLine) len = kMaxLogLine;
        const uint64_t need = rec_bytes(len);
        if (need > N) { dropped_.fetch_add(1, std::memory_order_relaxed); return false; }
        uint64_t r = reserve_.load(std::memory_order_relaxed);
        for (;;) {
            const uint64_t c = consumed_.load(std::memory_order_acquire);
            if (r + need - c > N) { dropped_.fetch_add(1, std::memory_order_relaxed); return false; }
            if (reserve_.compare_exchange_weak(r, r + need, std::memory_order_acq_rel, std::memory_order_relaxed))
                break;
        }
        copy_in((r + 8) % N, s, len);
        hdr(r % N).store(kCommitted | len, std::memory_order_release);
        pushed_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    bool push(const char* s) { return push(s, s ? std::strlen(s) : 0); }

    // Single consumer: calls fn(const char* p, size_t len) per committed record in order (p valid during the call),
    // at most `max` records; returns the number consumed.
    template <typename Fn> size_t drain(Fn&& fn, size_t max = SIZE_MAX) {
        size_t n = 0;
        uint64_t c = consumed_.load(std::memory_order_relaxed);
        while (n < max) {
            if (c == reserve_.load(std::memory_order_acquire)) break;
            const uint64_t h = hdr(c % N).load(std::memory_order_acquire);
            if (!(h & kCommitted)) break;  // a producer is still copying: next time
            const size_t len = static_cast<size_t>(h & 0xFFFFFFFFu);
            copy_out((c + 8) % N, tmp_, len);
            tmp_[len] = 0;
            fn(static_cast<const char*>(tmp_), len);
            hdr(c % N).store(0, std::memory_order_relaxed);
            c += rec_bytes(len);
            consumed_.store(c, std::memory_order_release);
            ++n;
        }
        return n;
    }
    uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }
    uint64_t pushed() const { return pushed_.load(std::memory_order_relaxed); }
    uint64_t used() const {
        return reserve_.load(std::memory_order_relaxed) - consumed_.load(std::memory_order_relaxed);
    }

private:
    std::atomic<uint64_t>& hdr(uint64_t off) { return *reinterpret_cast<std::atomic<uint64_t>*>(buf_ + off); }
    void copy_in(uint64_t off, const char* s, size_t len) {
        const size_t first = static_cast<size_t>(N - off) < len ? static_cast<size_t>(N - off) : len;
        std::memcpy(buf_ + off, s, first);
        if (len > first) std::memcpy(buf_, s + first, len - first);
    }
    void copy_out(uint64_t off, char* d, size_t len) const {
        const size_t first = static_cast<size_t>(N - off) < len ? static_cast<size_t>(N - off) : len;
        std::memcpy(d, buf_ + off, first);
        if (len > first) std::memcpy(d + first, buf_, len - first);
    }
    alignas(64) std::atomic<uint64_t> reserve_{0};
    alignas(64) std::atomic<uint64_t> consumed_{0};
    std::atomic<uint64_t> dropped_{0}, pushed_{0};
    alignas(8) char buf_[N]{};
    char tmp_[kMaxLogLine + 1]{};
};
static_assert(sizeof(std::atomic<uint64_t>) == 8 && std::atomic<uint64_t>::is_always_lock_free, "lock-free header");

// ---- value types (guest memory is big-endian)
enum class VType : uint8_t { bad, u8, u16, u32, f32, f64 };
inline VType parse_type(const std::string& s) {
    if (s == "u8") return VType::u8;
    if (s == "u16") return VType::u16;
    if (s == "u32") return VType::u32;
    if (s == "f32") return VType::f32;
    if (s == "f64") return VType::f64;
    return VType::bad;
}
inline const char* type_name(VType t) {
    switch (t) {
    case VType::u8: return "u8";
    case VType::u16: return "u16";
    case VType::u32: return "u32";
    case VType::f32: return "f32";
    case VType::f64: return "f64";
    default: return "?";
    }
}
inline uint32_t type_size(VType t) {
    switch (t) {
    case VType::u8: return 1;
    case VType::u16: return 2;
    case VType::u32: case VType::f32: return 4;
    case VType::f64: return 8;
    default: return 0;
    }
}
inline uint64_t be_load(const uint8_t* p, uint32_t n) {
    uint64_t v = 0;
    for (uint32_t i = 0; i < n; ++i) v = (v << 8) | p[i];
    return v;
}
// Host value of `type_size(t)` big-endian guest bytes, as text ("%u" / "%.9g" / "%.17g", plus hex for integers).
inline std::string format_value(VType t, const uint8_t* p) {
    char b[64];
    const uint64_t raw = be_load(p, type_size(t));
    switch (t) {
    case VType::u8: case VType::u16: case VType::u32:
        std::snprintf(b, sizeof b, "%llu (0x%llx)", static_cast<unsigned long long>(raw), static_cast<unsigned long long>(raw));
        break;
    case VType::f32: {
        const uint32_t w = static_cast<uint32_t>(raw);
        float f;
        std::memcpy(&f, &w, 4);
        std::snprintf(b, sizeof b, "%.9g", static_cast<double>(f));
        break;
    }
    case VType::f64: {
        double d;
        std::memcpy(&d, &raw, 8);
        std::snprintf(b, sizeof b, "%.17g", d);
        break;
    }
    default: return "?";
    }
    return b;
}
inline std::string hex_bytes(const uint8_t* p, uint32_t n) {
    static const char* k = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (uint32_t i = 0; i < n; ++i) { s += k[p[i] >> 4]; s += k[p[i] & 15]; }
    return s;
}

// ---- guest address ranges a PEEK / WATCH may touch (Wii U virtual map; the runtime page check comes on top)
struct Range { uint32_t lo, hi; const char* name; };  // [lo, hi)
inline constexpr Range kGuestRanges[] = {
    {0x01000000u, 0x10000000u, "code+rodata"},
    {0x10000000u, 0x50000000u, "mem2"},
    {0xE0000000u, 0xE4000000u, "fg-bucket"},
    {0xF4000000u, 0xF6000000u, "mem1"},
};
// true when [addr, addr+len) lies inside ONE guest range and len is 1..max_len (no wrap).
inline bool range_ok(uint32_t addr, uint32_t len, uint32_t max_len, const char** why) {
    if (len == 0 || len > max_len) { *why = "length out of range"; return false; }
    const uint64_t end = uint64_t{addr} + len;
    for (const Range& r : kGuestRanges)
        if (addr >= r.lo && end <= r.hi) { *why = r.name; return true; }
    *why = "address outside the guest memory map";
    return false;
}

// ---- commands
enum class Op : uint8_t { none, bad, log, stats, peek, watch, unwatch, sym };
struct Cmd {
    Op op{Op::none};   // none = not a netdbg command (try the nxab parser)
    bool on{};
    uint32_t addr{}, len{};
    VType type{VType::bad};
    int hz{}, ms{}, id{-1};  // UNWATCH: id -1 = all
    std::string name, why;
};
inline bool parse_u32(const std::string& s, int base, uint32_t& out) {
    if (s.empty() || s.size() > 18) return false;
    size_t i = 0;
    if (base == 16 && s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) i = 2;
    if (i >= s.size()) return false;
    uint64_t v = 0;
    for (; i < s.size(); ++i) {
        const char c = s[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (base == 16 && c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (base == 16 && c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        v = v * static_cast<uint64_t>(base) + static_cast<uint64_t>(d);
        if (v > 0xFFFFFFFFull) return false;
    }
    out = static_cast<uint32_t>(v);
    return true;
}
inline std::string upper(std::string s) {
    for (char& c : s) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    return s;
}
inline Cmd parse(const char* line) {
    Cmd c;
    if (line == nullptr) return c;
    std::string s(line);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    if (s.size() > 256) return c;
    std::vector<std::string> t;
    for (size_t i = 0; i < s.size();) {
        while (i < s.size() && s[i] == ' ') ++i;
        size_t j = i;
        while (j < s.size() && s[j] != ' ') ++j;
        if (j > i) t.push_back(s.substr(i, j - i));
        i = j;
    }
    if (t.empty()) return c;
    for (const std::string& x : t)
        for (const char ch : x)
            if (ch <= ' ' || ch > '~') { c.op = Op::bad; c.why = "control characters"; return c; }
    const std::string k = upper(t[0]);
    auto bad = [&](const char* why) { c.op = Op::bad; c.why = why; return c; };
    if (k == "LOG") {
        if (t.size() != 2) return bad("usage: LOG on|off");
        const std::string v = upper(t[1]);
        if (v != "ON" && v != "OFF") return bad("usage: LOG on|off");
        c.op = Op::log;
        c.on = v == "ON";
    } else if (k == "STATS") {
        uint32_t ms = 0;
        if (t.size() != 2 || !parse_u32(t[1], 10, ms) || (ms != 0 && (ms < 100 || ms > 10000)))
            return bad("usage: STATS <ms> (0 or 100..10000)");
        c.op = Op::stats;
        c.ms = static_cast<int>(ms);
    } else if (k == "PEEK") {
        if (t.size() != 3 || !parse_u32(t[1], 16, c.addr) || !parse_u32(t[2], 10, c.len))
            return bad("usage: PEEK <hex addr> <len>");
        const char* why = "";
        if (!range_ok(c.addr, c.len, kMaxPeek, &why)) return bad(why);
        c.op = Op::peek;
    } else if (k == "WATCH") {
        uint32_t hz = 0;
        if (t.size() != 4 || !parse_u32(t[1], 16, c.addr) || !parse_u32(t[3], 10, hz))
            return bad("usage: WATCH <hex addr> u8|u16|u32|f32|f64 <hz>");
        c.type = parse_type(t[2]);
        if (c.type == VType::bad) return bad("type must be u8|u16|u32|f32|f64");
        if (hz < 1 || hz > static_cast<uint32_t>(kMaxHz)) return bad("hz must be 1..60");
        c.len = type_size(c.type);
        const char* why = "";
        if (!range_ok(c.addr, c.len, 8, &why)) return bad(why);
        if (c.addr % c.len != 0) return bad("address not aligned to the type");
        c.hz = static_cast<int>(hz);
        c.op = Op::watch;
    } else if (k == "UNWATCH") {
        uint32_t id = 0;
        if (t.size() != 2) return bad("usage: UNWATCH <id>|all");
        if (upper(t[1]) == "ALL") c.id = -1;
        else if (parse_u32(t[1], 10, id) && id < 1000) c.id = static_cast<int>(id);
        else return bad("usage: UNWATCH <id>|all");
        c.op = Op::unwatch;
    } else if (k == "SYM") {
        if (t.size() != 2 || t[1].size() > 128) return bad("usage: SYM <name>");
        c.op = Op::sym;
        c.name = t[1];
    }
    return c;
}

// ---- watch table (server thread only): rate-bounded sampling schedule
struct Watch {
    int id{};
    uint32_t addr{};
    VType type{VType::bad};
    int hz{};
    uint64_t next_us{};
};
class Watches {
public:
    // id >= 1 on success, else -1 + why.
    int add(uint32_t addr, VType t, int hz, uint64_t now_us, const char** why) {
        if (w_.size() >= kMaxWatches) { *why = "too many watches (max 8)"; return -1; }
        if (total_hz() + hz > kMaxSamplesPerSec) { *why = "rate budget exceeded (max 240 samples/s)"; return -1; }
        Watch w;
        w.id = ++last_id_;
        w.addr = addr;
        w.type = t;
        w.hz = hz;
        w.next_us = now_us;
        w_.push_back(w);
        *why = "ok";
        return w.id;
    }
    // id -1 = all; returns how many were removed.
    size_t remove(int id) {
        size_t n = 0;
        for (size_t i = 0; i < w_.size();)
            if (id < 0 || w_[i].id == id) { w_.erase(w_.begin() + static_cast<long>(i)); ++n; }
            else ++i;
        return n;
    }
    int total_hz() const {
        int s = 0;
        for (const Watch& w : w_) s += w.hz;
        return s;
    }
    // Calls fn(const Watch&) for each due watch and schedules its next sample (no catch-up bursts).
    template <typename Fn> size_t due(uint64_t now_us, Fn&& fn) {
        size_t n = 0;
        for (Watch& w : w_) {
            if (now_us < w.next_us) continue;
            fn(static_cast<const Watch&>(w));
            const uint64_t period = 1000000u / static_cast<uint64_t>(w.hz);
            w.next_us += period;
            if (w.next_us <= now_us) w.next_us = now_us + period;
            ++n;
        }
        return n;
    }
    // microseconds until the next sample is due (UINT64_MAX when empty)
    uint64_t wait_us(uint64_t now_us) const {
        uint64_t m = UINT64_MAX;
        for (const Watch& w : w_) m = std::min<uint64_t>(m, w.next_us > now_us ? w.next_us - now_us : 0);
        return m;
    }
    size_t size() const { return w_.size(); }

private:
    std::vector<Watch> w_;
    int last_id_{0};
};

// Peer rule for the debug server: the nxabwifi private-LAN ranges plus loopback (the console itself / an emulator
// host); never a public address.
inline bool peer_ok(uint32_t a, bool lan) { return lan || (a >> 24) == 127; }

inline std::string format_stats(uint64_t swaps, uint64_t frames, double wall_ms_f, double main_ms_f, double draws_f,
                                uint64_t ring_used, uint64_t dropped) {
    char b[200];
    std::snprintf(b, sizeof b, "S swaps=%llu frames=%llu wall_ms_f=%.3f main_ms_f=%.3f draws_f=%.1f ring_used=%llu dropped=%llu",
                  static_cast<unsigned long long>(swaps), static_cast<unsigned long long>(frames), wall_ms_f, main_ms_f,
                  draws_f, static_cast<unsigned long long>(ring_used), static_cast<unsigned long long>(dropped));
    return b;
}

}  // namespace nwii::nx::netdbg
