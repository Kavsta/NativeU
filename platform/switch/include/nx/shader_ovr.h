// nxlive49 (2026-12-26): live shader override table for the Wi-Fi debug server (NWIIU_NX_NETDBG=1).
// `SHADER override <key> default|plain|base|off`:
//   plain = the pack's plain DKSH of that key: no runtime variant (.p predicate variants, .af alpha-fold variant)
//   base  = the stock DKSH of that key from NWIIU_NX_SHADER_ALT (a second .nxpak or a folder of DKSH; e.g. the plain
//           cg2 pack = the default translation without the bobz / opt text rewrites); not there = plain, counted
//   off   = draws with that shader are skipped
//   inject = a DKSH sent over the connection (`SHADER inject <key> <bytes>` + raw bytes; validated: DKSH magic,
//           header sizes inside the payload, size cap, stage = the key's stage). GPU code only: the bytes go to the
//           deko3d code block and dkShaderInitialize, nothing runs on the CPU. `SHADER revert <key>` = default.
//   default = remove the override
// Keys: the DKSH name hash as printed in DRAWS / logs (16 hex digits, or a prefix of 8..15), optional .vert / .frag.
// The server edits a Store; the SDL_GPU shim takes an immutable Table snapshot at command-buffer acquire when the
// Store's generation moved (frame boundary), so a buffer never sees a half-applied change. Pure, host-tested.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace nwii::nx::shovr {

enum class Mode : uint8_t { none = 0, plain, base, off, inject };
inline const char* mode_name(Mode m) {
    switch (m) {
    case Mode::plain: return "plain";
    case Mode::base: return "base";
    case Mode::off: return "off";
    case Mode::inject: return "inject";
    default: return "default";
    }
}
inline bool parse_mode(const std::string& s, Mode& out) {
    if (s == "default" || s == "none") out = Mode::none;
    else if (s == "plain") out = Mode::plain;
    else if (s == "base" || s == "stock") out = Mode::base;
    else if (s == "off" || s == "skip") out = Mode::off;
    else return false;
    return true;
}

// stage: 0 vertex, 1 fragment, 2 any. bits: 64 = exact, 32..60 = prefix (hex digits * 4).
struct Key {
    uint64_t hash{0};
    int bits{64};
    int stage{2};
};
inline bool parse_key(const std::string& in, Key& k, std::string* why = nullptr) {
    std::string s = in;
    k = Key{};
    const auto ends = [&](const char* suf) {
        const size_t n = std::char_traits<char>::length(suf);
        return s.size() > n && s.compare(s.size() - n, n, suf) == 0;
    };
    if (ends(".frag")) { k.stage = 1; s.resize(s.size() - 5); }
    else if (ends(".vert")) { k.stage = 0; s.resize(s.size() - 5); }
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s = s.substr(2);
    if (s.size() < 8 || s.size() > 16) {
        if (why) *why = "key = 8..16 hex digits [.vert|.frag]";
        return false;
    }
    uint64_t v = 0;
    for (const char c : s) {
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else {
            if (why) *why = "key has a non-hex digit";
            return false;
        }
        v = (v << 4) | static_cast<uint64_t>(d);
    }
    k.bits = static_cast<int>(s.size() * 4);
    k.hash = k.bits == 64 ? v : v << (64 - k.bits);
    return true;
}
inline std::string format_key(uint64_t hash, int stage) {
    char b[32];
    std::snprintf(b, sizeof b, "%016llx%s", static_cast<unsigned long long>(hash),
                  stage == 0 ? ".vert" : stage == 1 ? ".frag" : "");
    return b;
}

class Table {
public:
    static constexpr size_t kMax = 8192;
    bool empty() const { return exact_.empty() && prefix_.empty(); }
    size_t size() const { return exact_.size() + prefix_.size(); }
    // false = table full
    using Payload = std::shared_ptr<const std::vector<uint8_t>>;
    bool set(const Key& k, Mode m, Payload pay = nullptr, uint32_t serial = 0) {
        if (m == Mode::inject && (k.bits != 64 || !pay)) return false;
        if (k.bits == 64) {
            const uint64_t id = slot(k.hash, k.stage);
            if (m == Mode::none) { exact_.erase(id); return true; }
            if (exact_.size() >= kMax && !exact_.count(id)) return false;
            exact_[id] = {k, m, std::move(pay), serial};
            return true;
        }
        for (size_t i = 0; i < prefix_.size(); ++i) {
            if (prefix_[i].k.hash == k.hash && prefix_[i].k.bits == k.bits && prefix_[i].k.stage == k.stage) {
                if (m == Mode::none) prefix_.erase(prefix_.begin() + static_cast<long>(i));
                else prefix_[i].m = m;
                return true;
            }
        }
        if (m == Mode::none) return true;
        if (prefix_.size() >= 64) return false;
        prefix_.push_back({k, m, nullptr, 0});
        return true;
    }
    // inject: *pay / *serial filled (serial changes with every new payload for the same key)
    Mode find(uint64_t hash, int stage, const std::vector<uint8_t>** pay = nullptr, uint32_t* serial = nullptr) const {
        if (!exact_.empty()) {
            for (const int st : {stage, 2}) {
                if (auto it = exact_.find(slot(hash, st)); it != exact_.end()) {
                    if (pay) *pay = it->second.pay.get();
                    if (serial) *serial = it->second.serial;
                    return it->second.m;
                }
            }
        }
        for (const auto& e : prefix_) {
            if (e.k.stage != 2 && e.k.stage != stage) continue;
            const uint64_t mask = ~0ull << (64 - e.k.bits);
            if ((hash & mask) == e.k.hash) return e.m;
        }
        return Mode::none;
    }
    template <class F>
    void each(F&& f) const {
        for (const auto& [id, e] : exact_) f(e.k, e.m);
        for (const auto& e : prefix_) f(e.k, e.m);
    }

private:
    struct E {
        Key k;
        Mode m;
        Payload pay;
        uint32_t serial;
    };
    static uint64_t slot(uint64_t hash, int stage) {  // stage folded into the map key (hashes differ per stage anyway)
        return hash ^ (stage == 0 ? 0x5bd1e9955bd1e995ull : stage == 1 ? 0x9e3779b97f4a7c15ull : 0);
    }
    std::unordered_map<uint64_t, E> exact_;
    std::vector<E> prefix_;
};

// Server side: edits under a mutex, generation for the frame-boundary check, immutable snapshots for the shim.
class Store {
public:
    uint32_t gen() const { return gen_.load(std::memory_order_relaxed); }
    bool set(const Key& k, Mode m, Table::Payload pay = nullptr) {
        std::lock_guard<std::mutex> l(mu_);
        if (!t_.set(k, m, std::move(pay), ++serial_)) return false;
        snap_.reset();
        gen_.fetch_add(1, std::memory_order_release);
        return true;
    }
    void clear() {
        std::lock_guard<std::mutex> l(mu_);
        t_ = Table{};
        snap_.reset();
        gen_.fetch_add(1, std::memory_order_release);
    }
    // nullptr = no override at all (the shim's hot path then sees a null pointer per command buffer)
    std::shared_ptr<const Table> snapshot() {
        std::lock_guard<std::mutex> l(mu_);
        if (t_.empty()) return nullptr;
        if (!snap_) snap_ = std::make_shared<const Table>(t_);
        return snap_;
    }
    Table copy() const {
        std::lock_guard<std::mutex> l(mu_);
        return t_;
    }

private:
    mutable std::mutex mu_;
    Table t_;
    std::shared_ptr<const Table> snap_;
    uint32_t serial_{0};
    std::atomic<uint32_t> gen_{0};
};

// ---- injected DKSH validation (layout as the shim's DkshHeader: magic, header_sz, control_sz, code_sz,
// programs_off, num_programs; magic "DKSH")
inline constexpr size_t kMaxInject = 1u << 20;
inline constexpr uint32_t kDkshMagic = 0x48534B44u;  // "DKSH" little endian
// stage: 0 vertex, 1 fragment (the DkshProgramHeader type at programs_off), -1 = do not check
inline bool dksh_ok(const uint8_t* p, size_t n, int stage, std::string* why) {
    auto bad = [&](const char* w) { if (why) *why = w; return false; };
    if (n < 24) return bad("too short for a DKSH header");
    if (n > kMaxInject) return bad("larger than 1 MiB");
    uint32_t h[6];
    std::memcpy(h, p, sizeof h);
    if (h[0] != kDkshMagic) return bad("not a DKSH (magic)");
    if (h[1] < 24 || h[1] > h[2]) return bad("bad header size");
    if (h[3] == 0 || uint64_t{h[2]} + h[3] > n) return bad("control + code outside the payload");
    if (h[5] != 1) return bad("expected exactly one program");
    if (uint64_t{h[4]} + 4 > h[2]) return bad("program header outside the control section");
    uint32_t type;
    std::memcpy(&type, p + h[4], 4);
    if (type > 1) return bad("not a vertex / fragment program");
    if (stage >= 0 && static_cast<int>(type) != stage) return bad("stage does not match the key");
    return true;
}

inline Store& store() {
    static Store s;
    return s;
}

// ---- DRAWS dump: one record per draw of one frame (shim fills, server formats)
struct DrawRec {
    uint32_t pass{0};
    uint32_t tw{0}, th{0};
    int32_t tfmt{0};
    uint8_t ncol{0};
    bool depth{false};
    uint64_t vs{0}, fs{0};
    uint8_t fsv{0};   // 0 plain, 1 predicate variant, 2 alpha-fold variant, 3 base (alt), 4 skipped (off)
    uint8_t prim{0};
    bool indexed{false};
    bool hwalpha{false};
    bool blend{false};
    uint32_t count{0}, inst{0};
};
inline const char* fsv_name(uint8_t v) {
    switch (v) {
    case 1: return "pred";
    case 2: return "af";
    case 3: return "base";
    case 4: return "skip";
    default: return "plain";
    }
}
inline std::string format_draw(size_t i, const DrawRec& r) {
    char b[320];
    std::snprintf(b, sizeof b,
                  "R %zu pass=%u rt=%ux%u fmt=%d ncol=%u depth=%d vs=%016llx fs=%016llx fsv=%s prim=%u %s=%u inst=%u "
                  "hwalpha=%d blend=%d",
                  i, r.pass, r.tw, r.th, r.tfmt, r.ncol, r.depth ? 1 : 0, static_cast<unsigned long long>(r.vs),
                  static_cast<unsigned long long>(r.fs), fsv_name(r.fsv), r.prim, r.indexed ? "idx" : "vtx", r.count,
                  r.inst, r.hwalpha ? 1 : 0, r.blend ? 1 : 0);
    return b;
}

}  // namespace nwii::nx::shovr
