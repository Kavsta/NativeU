#pragma once

// Full start prewarm on a changed build (macyoshi-prewarm-start 12-31, USER: "if changes get made, shaders
// should be invalidated at the beginning and recompiled at the start, not in game").
//
//   NWIIU_PREWARM_FULL=0|1|stale (default 0 = off, old behaviour)
//     1      the start hold always covers the whole prewarm list: the priority tier is not used, the card
//            stays up until every record is built (translate + pipeline), no background tail.
//     stale  the same, but only when the prewarm fingerprint (runner build id, translator stamp, env profile,
//            title config bytes, shipped list + signature bytes) differs from the one this cache dir recorded after its last complete prewarm
//            (<cache>/prewarm-full.nwfm), or none is recorded. A matching fingerprint keeps the old path
//            (priority tier + background tail), so warm starts are unchanged.
//   NWIIU_PREWARM_FULL_MAX_S=s (default 0 = no cap: the card stays up until the whole list is built, main 12-31)
//            optional time cap of a full hold; it replaces NWIIU_SHADER_PREWARM_MAX_S for that start (which would
//            otherwise cut the pipeline tail on a fresh cache). A capped or cancelled prewarm records nothing.
//
// The fingerprint is written only after a complete prewarm (no deadline skips, not cancelled), .new + rename.
// Pure helpers here are tested in prewarm_full_test.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace nwii::runtime::prewarmfull {

enum class Mode { off, always, stale };

// NWIIU_PREWARM_FULL: unset, empty or "0" = off; "1" / "always" = always; anything else ("stale") = stale.
inline Mode mode_from_env(const char* v) {
    if (v == nullptr || v[0] == '\0' || std::strcmp(v, "0") == 0) return Mode::off;
    if (std::strcmp(v, "1") == 0 || std::strcmp(v, "always") == 0) return Mode::always;
    return Mode::stale;
}

inline const char* mode_name(Mode m) {
    return m == Mode::off ? "off" : (m == Mode::always ? "always" : "stale");
}

// NWIIU_PREWARM_FULL_MAX_S in ms; unset, unparsable or "0" = 0 = no cap.
inline uint64_t max_ms_from_env(const char* v) {
    if (v == nullptr || v[0] == '\0') return 0;
    char* end = nullptr;
    const unsigned long long s = std::strtoull(v, &end, 10);
    if (end == v) return 0;
    return static_cast<uint64_t>(s) * 1000ull;
}

inline uint64_t fnv1a(const void* data, size_t n, uint64_t h = 0xcbf29ce484222325ull) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

struct Inputs {
    std::string exe;      // savestate::build_id(): LC_UUID of the runner (new on every relink)
    std::string stamp;    // translator stamp (ShaderCache::stamp)
    std::string profile;  // NWIIU_PROFILE
    uint64_t config = 0;  // fnv1a of the NWIIU_TITLE_CONFIG bytes (0 = none / unreadable)
    uint64_t list = 0;    // fnv1a chain of the NWIIU_PREWARM_LIST, NWIIU_PREWARM_SIGS and translate-only sidecar bytes
};

// One line per field, fixed order; a value never holds a newline (replaced by a space).
inline std::string fingerprint(const Inputs& in) {
    const auto clean = [](std::string s) {
        for (auto& ch : s) {
            if (ch == '\n' || ch == '\r') ch = ' ';
        }
        return s;
    };
    char cfg[17], lst[17];
    std::snprintf(cfg, sizeof cfg, "%016llx", static_cast<unsigned long long>(in.config));
    std::snprintf(lst, sizeof lst, "%016llx", static_cast<unsigned long long>(in.list));
    return "nwfm 1\nexe " + clean(in.exe) + "\nstamp " + clean(in.stamp) + "\nprofile " + clean(in.profile) +
           "\nconfig " + cfg + "\nlist " + lst + "\n";
}

// Value of `key` in a fingerprint text ("" when absent).
inline std::string field(std::string_view fp, std::string_view key) {
    size_t pos = 0;
    while (pos < fp.size()) {
        size_t eol = fp.find('\n', pos);
        if (eol == std::string_view::npos) eol = fp.size();
        const auto line = fp.substr(pos, eol - pos);
        if (line.size() > key.size() && line.substr(0, key.size()) == key && line[key.size()] == ' ') {
            return std::string(line.substr(key.size() + 1));
        }
        pos = eol + 1;
    }
    return {};
}

struct Decision {
    bool full = false;
    const char* why = "off";  // off | no_hold | read_only | always | no_marker | format | exe | stamp | profile | config | list | fresh
};

// `marker` = the recorded fingerprint (nullopt: no file), `current` = fingerprint(inputs now).
// `hold` = the start is held behind the card (NWIIU_SHADER_PREWARM_HOLD); `writable` = the cache can record the
// fingerprint (a read-only cache would hold fully on every start).
inline Decision decide(Mode mode, const std::optional<std::string>& marker, const std::string& current, bool hold = true,
                       bool writable = true) {
    if (mode == Mode::off) return {false, "off"};
    if (!hold) return {false, "no_hold"};
    if (!writable) return {false, "read_only"};
    if (mode == Mode::always) return {true, "always"};
    if (!marker) return {true, "no_marker"};
    if (*marker == current) return {false, "fresh"};
    if (field(*marker, "nwfm") != field(current, "nwfm")) return {true, "format"};
    for (const char* k : {"exe", "stamp", "profile", "config", "list"}) {
        if (field(*marker, k) != field(current, k)) return {true, k};
    }
    return {true, "format"};  // same fields, other bytes (damaged / extra lines)
}

// Record the fingerprint only after a full hold that built the whole list: no deadline skip / cancel, no
// translate-only record cut (those are outside complete()), at least one record, and the first-launch scan (when one
// ran) not refused or interrupted (its unresolved records were skipped).
inline bool should_commit(const Decision& d, bool prewarm_complete, uint64_t entries = 1, bool scan_ok = true,
                          uint64_t translate_only_cut = 0) {
    return d.full && prewarm_complete && entries != 0 && scan_ok && translate_only_cut == 0;
}

inline std::filesystem::path marker_path(const std::filesystem::path& cache_dir) {
    return cache_dir / "prewarm-full.nwfm";
}

inline std::optional<std::string> read_file(const std::filesystem::path& p, size_t cap = 1u << 16) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    std::string s;
    char buf[4096];
    while (f && s.size() <= cap) {
        f.read(buf, sizeof buf);
        s.append(buf, static_cast<size_t>(f.gcount()));
    }
    if (s.size() > cap) return std::nullopt;
    return s;
}

// fnv1a of a whole file (0 when missing / unreadable / larger than 64 MiB).
inline uint64_t file_hash(const std::filesystem::path& p) {
    auto s = read_file(p, 64u << 20);
    if (!s) return 0;
    return fnv1a(s->data(), s->size());
}

inline bool write_marker(const std::filesystem::path& cache_dir, const std::string& fp) {
    std::error_code ec;
    std::filesystem::create_directories(cache_dir, ec);
    const auto dst = marker_path(cache_dir);
    auto tmp = dst;
    tmp += ".new";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(fp.data(), static_cast<std::streamsize>(fp.size()));
        if (!f) return false;
    }
    std::filesystem::rename(tmp, dst, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

}  // namespace nwii::runtime::prewarmfull
