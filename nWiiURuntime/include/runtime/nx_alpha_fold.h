// nxalphafold: early-Z on the Switch through alpha-off shader variants, word NWIIU_NX_ALPHA_FOLD=1|verify (default
// off). Every translated pixel shader carries the alpha-test block `if (at.x > 0.5) { ... discard; }`, so no draw
// can run early depth. Under the word a draw whose alpha test is off (or ALWAYS, or masked) gets raster key bit 56
// (kRasterKeyAlphaOff, the bit NWIIU_ALPHA_FOLD uses on Metal), and its pipeline asks the deko3d shim for the
// variant `<hash>.af.frag.dksh` built offline by `nx_dksh_build --alpha-fold` (the same SPIR-V with the block
// folded away and early_fragment_tests). The SPIR-V and its hash are unchanged, so with the word off every shader
// name, pipeline key, journal and prewarm row is as before. A missing variant loads the plain DKSH (Resolver).
// NWIIU_ALPHA_FOLD itself is NOT used: it changes the GLSL and so every pack name.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_set>

#include "runtime/gx2_raster_state.h"

namespace nwii::runtime::nxaf {

enum class Mode : uint8_t { off, on, verify };

inline Mode parse(const char* v) {
    if (v == nullptr) return Mode::off;
    if (!std::strcmp(v, "1") || !std::strcmp(v, "on")) return Mode::on;
    if (!std::strcmp(v, "verify")) return Mode::verify;
    return Mode::off;
}

// Process-wide word (read once).
inline Mode mode() {
    static const Mode m = parse(std::getenv("NWIIU_NX_ALPHA_FOLD"));
    return m;
}

// Raster bit 56 for this draw: the word is on, the alpha-test uniform exists (NWIIU_ALPHA_TEST) and the test is
// not live (alpha_test_folds: off / disabled / ALWAYS) or the draw writes no colour (masked: at.x is pushed 0).
constexpr bool sets_alpha_off(Mode m, bool alpha_test_enabled, bool folds, bool masked = false) {
    return m != Mode::off && alpha_test_enabled && (folds || masked);
}

// verify: a draw on an alpha-off pipeline (bit 63 = raster key valid, bit 56 set) whose pushed `at` still asks
// for a real compare (enabled, func 0..6, not masked). The variant has no discard, so such a draw would be wrong.
constexpr bool ez_bad(uint64_t raster_key, bool valid, uint32_t enable, uint32_t func, bool masked) {
    const bool af = (raster_key >> 63) != 0 && (raster_key & kRasterKeyAlphaOff) != 0;
    const bool live = valid && enable != 0 && func <= 6 && !masked;
    return af && live;
}

// Shim cache key of the variant: apart from the plain shader's key (plain keys are hash ^ stage salt).
constexpr uint64_t variant_key(uint64_t plain_key) { return plain_key ^ 0xa1fa0f01d0e2b3c4ull; }

inline std::string variant_path(const std::string& dir, const char* hex, const char* stage) {
    return dir + "/" + hex + ".af." + stage + ".dksh";
}

// The shim's decision for one variant request. Pack loaded: the variant is used only if the pack holds it (a miss
// never opens the card: loose FAT opens cost milliseconds on the console). No pack: one existence check of the
// loose file. A miss or a variant that failed to load is remembered per plain key and served plain from then on.
class Resolver {
public:
    enum class Source { variant_pack, variant_loose, plain };
    struct Stats {
        uint64_t found = 0, missing = 0, failed = 0;
    };
    template <class InPack, class LooseExists>
    Source resolve(uint64_t plain_key, const std::string& path, bool pack_loaded, InPack&& in_pack,
                   LooseExists&& loose_exists) {
        if (bad_.count(plain_key)) return Source::plain;
        if (pack_loaded ? in_pack(path) : loose_exists(path)) {
            ++stats_.found;
            return pack_loaded ? Source::variant_pack : Source::variant_loose;
        }
        ++stats_.missing;
        bad_.insert(plain_key);
        return Source::plain;
    }
    void note_failed(uint64_t plain_key) {
        ++stats_.failed;
        bad_.insert(plain_key);
    }
    Stats stats() const { return stats_; }

private:
    std::unordered_set<uint64_t> bad_;
    Stats stats_;
};

}  // namespace nwii::runtime::nxaf
