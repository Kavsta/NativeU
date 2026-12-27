#pragma once
// nxdeltatex (nxslow "fable28-hw54" partial go of the delta draws: tex_skip% = samp_skip% 67-75 % on HW, shader
// triples only 36-48 %) NWIIU_NX_DRAW_DELTA_TEX=1|verify (default off): the texture and sampler units of a draw
// reuse what the render thread resolved for the same stage slot at an earlier draw, when every input of that
// result is unchanged. Render thread only (gpu_draw); the guest-side capture is unchanged.
//   texture units: the rules of the draw-packet texture slot (drawpkt::tex_slot, draw_packet.h), keyed by stage
//     slot instead of by site: same descriptor and sampler address, same effective descriptor bytes (binding copy /
//     captured / live, as desc_read32 reads them), same sampler bytes when RT_MIP reads them, same renderer epoch
//     (insert / erase counters of the target, depth, surface-cache, texture and preload maps), not this draw's
//     depth image, and only results of the static decoded-texture path that no target names. A hit still runs the
//     content refresh (write generation / signature / movie serial), so a rewritten texture image is uploaded
//     again exactly as on the slow path. With packets on, a miss asks the packet slot first and takes its result.
//   sampler units: the host sampler of a pixel sampler slot, kept with the 12 sampler bytes it was decoded from
//     (one source: captured or live, as read32 reads them), the bound texture's level count, the MetalFX LOD bias
//     and the device. A hit returns the same word 0 (shadow compare slot) and the same SDL_GPUSampler.
//   Reset: any non-draw command (clear, scan copy, swap, surface op) drops every kept unit (Cemu's rule: texture
//     and target updates end the sequence).
//   verify: every hit also runs today's lookup (without packets) and compares texture handle + source / word 0 +
//     sampler; a mismatch counts bad= and drops the unit; the draw uses today's result.
// Line every 300 swaps: `dtex: swap= mode= tex look/f= hit/f= hit%= miss/f(new= key= epoch=) uncache/f= | samp
// look/f= hit/f= hit%= uncache/f= | resets/f= checked= bad=` (bad / checked cumulative).
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "runtime/draw_packet.h"

namespace nwii::runtime::drawdeltatex {

enum class Mode { off, on, verify };
inline Mode parse(const char* v) {
    if (v == nullptr) return Mode::off;
    const std::string_view s(v);
    if (s == "1") return Mode::on;
    if (s == "verify") return Mode::verify;
    return Mode::off;
}

// Negative controls (tests only, NWIIU_NX_DRAW_DELTA_TEX_FAULT=comma list): each drops one rule. The low byte is
// passed to drawpkt::tex_slot (kTexFault*).
enum : uint32_t {
    kFaultNoRefresh = 1u << 8,   // a texture hit skips the content refresh
    kFaultSampBytes = 1u << 9,   // a sampler hit ignores the sampler bytes
    kFaultNoReset = 1u << 10,    // non-draw commands keep the units
    kFaultSampLevels = 1u << 11,  // a sampler hit ignores the texture's level count
    kFaultSampTorn = 1u << 12     // a sampler rewritten during today's decode is stored anyway
};
inline uint32_t parse_faults(const char* v) {
    uint32_t f = 0;
    if (v == nullptr) return 0;
    std::string_view s(v);
    while (!s.empty()) {
        const size_t comma = s.find(',');
        const std::string_view w = s.substr(0, comma);
        if (w == "desc") f |= drawpkt::kTexFaultDesc;
        else if (w == "epoch") f |= drawpkt::kTexFaultEpoch;
        else if (w == "shared") f |= drawpkt::kTexFaultShared;
        else if (w == "torn") f |= drawpkt::kTexFaultTorn;
        else if (w == "dim") f |= drawpkt::kTexFaultDim;
        else if (w == "norefresh") f |= kFaultNoRefresh;
        else if (w == "samp") f |= kFaultSampBytes;
        else if (w == "noreset") f |= kFaultNoReset;
        else if (w == "levels") f |= kFaultSampLevels;
        else if (w == "samptorn") f |= kFaultSampTorn;
        if (comma == std::string_view::npos) break;
        s.remove_prefix(comma + 1);
    }
    return f;
}

struct SampStats {
    uint64_t lookups{}, hit{}, miss{}, uncache{}, checked{}, bad{};
};
struct Stats {
    drawpkt::SlotStats tex;
    SampStats samp;
    uint64_t resets{};
};

inline constexpr uint32_t kSampBytes = 12;

// One renderer's kept units. Entry = drawpkt::TexEntry<...> of the renderer. Stage slot as the packet slot names
// it: vertex 0..31, pixel 32..63.
template <class Entry>
class State {
public:
    static constexpr uint32_t kTexSlots = 64, kSampSlots = 32;
    struct Samp {
        bool valid{};
        uint32_t at{};
        std::array<uint8_t, kSampBytes> bytes{};
        uint32_t levels{}, bias_bits{};
        const void* device{};
        uint32_t word0{};
        void* sampler{};
    };

    explicit State(uint32_t faults = 0) : faults_(faults) {
        for (auto& l : tex_) l.reserve(1);
    }
    uint32_t faults() const { return faults_; }

    // A non-draw command: every unit is resolved again at the next draw.
    void reset() {
        ++s_.resets;
        if (faults_ & kFaultNoReset) return;
        for (auto& l : tex_)
            for (auto& e : l) e.valid = false;
        for (auto& e : samp_) e.valid = false;
    }

    // Texture unit `stage_slot`: R as drawpkt::tex_slot needs it (see draw_packet.h).
    template <class R, class Probe>
    auto texture(R& r, uint32_t stage_slot, uint32_t d, uint32_t sampler, bool verify) {
        const uint64_t bad0 = s_.tex.bad, checked0 = s_.tex.checked;
        auto out = drawpkt::tex_slot<R, Entry, Probe>(r, tex_[stage_slot % kTexSlots], stage_slot, d, sampler, s_.tex,
                                                      verify, faults_ & 0xFFu);
        bad_ += s_.tex.bad - bad0;
        checked_ += s_.tex.checked - checked0;
        return out;
    }

    // Sampler unit `slot` (pixel stage) at guest address `at` (non-zero). bytes(at) = the 12 sampler bytes from one
    // source, null when none covers them; full(at) = today's decode: {word 0, host sampler (null = not created)}.
    // Returns {word 0, sampler}.
    template <class Sampler, class Bytes, class Full>
    std::pair<uint32_t, Sampler*> sampler(uint32_t slot, uint32_t at, uint32_t levels, uint32_t bias_bits,
                                          const void* device, Bytes&& bytes, Full&& full, bool verify) {
        auto& st = s_.samp;
        ++st.lookups;
        if (slot >= kSampSlots) {
            ++st.miss;
            ++st.uncache;
            return full(at);
        }
        Samp& e = samp_[slot];
        const uint8_t* b = bytes(at);
        const bool hit = e.valid && b != nullptr && e.at == at && e.device == device && e.bias_bits == bias_bits &&
                         ((faults_ & kFaultSampLevels) || e.levels == levels) &&
                         ((faults_ & kFaultSampBytes) || std::memcmp(b, e.bytes.data(), kSampBytes) == 0);
        if (hit) {
            ++st.hit;
            if (!verify) return {e.word0, static_cast<Sampler*>(e.sampler)};
            ++st.checked;
            ++checked_;
            const std::pair<uint32_t, Sampler*> fresh = full(at);
            if (fresh.first != e.word0 || static_cast<void*>(fresh.second) != e.sampler) {
                ++st.bad;
                ++bad_;
                e.valid = false;
            }
            return fresh;
        }
        ++st.miss;
        std::array<uint8_t, kSampBytes> before{};
        if (b != nullptr) std::memcpy(before.data(), b, kSampBytes);
        const std::pair<uint32_t, Sampler*> fresh = full(at);
        e.valid = false;
        const uint8_t* after = bytes(at);
        if (b == nullptr || after == nullptr ||
            (!(faults_ & kFaultSampTorn) && std::memcmp(after, before.data(), kSampBytes) != 0) ||
            fresh.second == nullptr) {
            ++st.uncache;  // no single source, torn, or no host sampler (not cached by the device either)
            return fresh;
        }
        e.valid = true;
        e.at = at;
        e.bytes = before;
        e.levels = levels;
        e.bias_bits = bias_bits;
        e.device = device;
        e.word0 = fresh.first;
        e.sampler = static_cast<void*>(fresh.second);
        return fresh;
    }

    // Counters since the last take (checked / bad are reported cumulative).
    Stats take() {
        Stats out = s_;
        s_ = {};
        return out;
    }
    uint64_t checked() const { return checked_; }
    uint64_t bad() const { return bad_; }

    static std::string format(const Stats& s, uint64_t swap, double frames, Mode mode, uint64_t checked,
                              uint64_t bad) {
        const double f = frames > 0 ? frames : 1;
        const auto pct = [](uint64_t a, uint64_t b) { return b ? 100.0 * static_cast<double>(a) / b : 0.0; };
        char text[512];
        std::snprintf(text, sizeof text,
                      "dtex: swap=%llu mode=%s tex look/f=%.1f hit/f=%.1f hit%%=%.1f miss/f(new=%.1f key=%.1f "
                      "epoch=%.1f) uncache/f=%.1f | samp look/f=%.1f hit/f=%.1f hit%%=%.1f uncache/f=%.1f | "
                      "resets/f=%.1f checked=%llu bad=%llu",
                      static_cast<unsigned long long>(swap), mode == Mode::verify ? "verify" : "1",
                      s.tex.lookups / f, s.tex.hit / f, pct(s.tex.hit, s.tex.lookups), s.tex.miss_new / f,
                      s.tex.miss_key / f, s.tex.miss_epoch / f, s.tex.uncache / f, s.samp.lookups / f,
                      s.samp.hit / f, pct(s.samp.hit, s.samp.lookups), s.samp.uncache / f, s.resets / f,
                      static_cast<unsigned long long>(checked), static_cast<unsigned long long>(bad));
        return text;
    }

private:
    uint32_t faults_{};
    std::array<std::vector<Entry>, kTexSlots> tex_{};
    std::array<Samp, kSampSlots> samp_{};
    Stats s_;
    uint64_t checked_{}, bad_{};
};

}  // namespace nwii::runtime::drawdeltatex
