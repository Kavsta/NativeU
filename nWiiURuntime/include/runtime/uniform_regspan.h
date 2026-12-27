#pragma once
// nxregspan (2026-12-25) NWIIU_NX_UNIFORM_REGSPAN=profile|verify|1 (default off).
// A stage image starts with the 256 vec4 register bank (1024 words), copied whole on every draw although
// Gx2UniformBanks knows its high-water mark and every word past it is zero. With the word on, only [0, extent) is
// copied into the image and only spans are written into the (zero) uniform ring: registers [0, extent), the words
// between the bank and the hole, and the tail. The bytes the GPU sees are unchanged. Pure: no SDL, no renderer.
//   profile  counters only ('regspan:' line every 300 swaps)
//   verify   =1, plus: the image against a fresh assemble(), and the ring slot against the whole image
//   1        spans
// NWIIU_NX_UNIFORM_REGSPAN_FAULT=short: the extent is one vec4 short (negative control).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace nwii::runtime::regspan {

inline constexpr uint32_t kBankWords = 1024;  // Gx2UniformBanks::Bank
inline constexpr uint32_t kWhole = UINT32_MAX;  // "no spans": push the image the old way
inline constexpr uint32_t kMaxPieces = 3;

enum class Mode : uint8_t { Off, Profile, Verify, On };
inline Mode parse_mode(const char* v) {
    if (v == nullptr) return Mode::Off;
    if (std::strcmp(v, "profile") == 0) return Mode::Profile;
    if (std::strcmp(v, "verify") == 0) return Mode::Verify;
    return std::strcmp(v, "1") == 0 ? Mode::On : Mode::Off;
}
inline const char* mode_name(Mode m) {
    return m == Mode::Profile ? "profile" : m == Mode::Verify ? "verify" : m == Mode::On ? "1" : "off";
}
inline bool env_is(const char* name, const char* value) {
    const char* v = std::getenv(name);
    return v != nullptr && std::strcmp(v, value) == 0;
}

// Why verify / 1 cannot run (nullptr = it can). Spans need slots that read as zero where nothing is written.
inline const char* refusal(bool direct_on, int gpu_batch) {
    if (!direct_on) return "needs NWIIU_UNIFORM_DIRECT=1";
    if (gpu_batch != 2) return "needs NWIIU_GPU_BATCH=2";
    if (!env_is("NWIIU_NX_UNIFORM_ZERO_RING", "1")) return "needs NWIIU_NX_UNIFORM_ZERO_RING=1";
    if (env_is("NWIIU_NX_UNIFORM_TRIM", "1")) return "not with NWIIU_NX_UNIFORM_TRIM=1";
    return nullptr;
}

// Register words a stage image needs for a bank whose words at and past `written` are zero: whole vec4.
inline uint32_t extent(size_t written, bool fault_short = false) {
    uint32_t e = static_cast<uint32_t>(std::min<size_t>((written + 3) & ~size_t{3}, kBankWords));
    if (fault_short && e >= 4) e -= 4;
    return e;
}

struct Piece {
    const void* data;
    uint32_t offset, bytes;  // into the slot
};

// The non-zero parts of a staged slot. `base` = the slot's stored words: whole (pooled, or no hole) or compact
// (head then tail). Returns the piece count, or -1 when the image has no whole register bank (push it the old way).
inline int make_pieces(const uint32_t* base, uint32_t image_bytes, uint32_t hole_at, uint32_t hole_words, bool whole,
                       uint32_t reg_words, Piece (&out)[kMaxPieces]) {
    const uint32_t words = image_bytes / 4;
    if (reg_words > kBankWords || words < kBankWords || (hole_words != 0 && hole_at < kBankWords)) return -1;
    int n = 0;
    const auto add = [&](const uint32_t* data, uint32_t at, uint32_t end) {
        if (end > at) out[n++] = {data, at * 4, (end - at) * 4};
    };
    add(base, 0, reg_words);
    if (hole_words == 0) {
        add(base + kBankWords, kBankWords, words);
    } else {
        add(base + kBankWords, kBankWords, hole_at);
        const uint32_t tail = hole_at + hole_words;
        add(base + (whole ? tail : hole_at), tail, words);
    }
    return n;
}

// The image the pieces stand for (hosts without the Switch shim; verify).
inline void compose(const Piece* pieces, int n, uint32_t image_bytes, std::vector<uint32_t>& out) {
    out.assign(image_bytes / 4, 0u);
    for (int i = 0; i < n; ++i) std::memcpy(reinterpret_cast<uint8_t*>(out.data()) + pieces[i].offset, pieces[i].data, pieces[i].bytes);
}

struct Census {
    uint64_t images[2]{}, words[2]{};
    uint32_t max[2]{};
    uint64_t checked{}, bad{};  // verify
    void add(int stage, uint32_t e) {
        ++images[stage];
        words[stage] += e;
        max[stage] = std::max(max[stage], e);
    }
    // Go for the word: the mean extent is at most half the bank on both stages.
    bool go() const {
        return images[0] != 0 && images[1] != 0 && words[0] <= images[0] * 512 && words[1] <= images[1] * 512;
    }
    void line(char* out, size_t cap, unsigned long long swap, Mode mode, double frames) const {
        const double f = frames > 0 ? frames : 1;
        const uint64_t n = images[0] + images[1], w = words[0] + words[1];
        std::snprintf(out, cap,
                      "regspan: swap=%llu mode=%s images/f=%.1f reg_words_avg(vs,ps)=%.0f,%.0f reg_words_max=%u,%u "
                      "reg_kb/f=%.1f reg_kb_saved/f=%.1f go=%c checked=%llu bad=%llu",
                      swap, mode_name(mode), double(n) / f, images[0] ? double(words[0]) / double(images[0]) : 0,
                      images[1] ? double(words[1]) / double(images[1]) : 0, max[0], max[1], double(w) * 4 / 1024 / f,
                      double(n * kBankWords - w) * 4 / 1024 / f, go() ? 'Y' : 'N',
                      static_cast<unsigned long long>(checked), static_cast<unsigned long long>(bad));
    }
};

}  // namespace nwii::runtime::regspan
