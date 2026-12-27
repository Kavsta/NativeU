#pragma once
// nxhwalpha: NWIIU_NX_HW_ALPHA=1|verify (default off). The GX2 alpha test runs on the GPU's fixed-function alpha test
// (deko3d DkColorState.alphaCompareOp + dkCmdBufSetAlphaRef) instead of the `if (at.x > 0.5) { ... discard; }`
// block the translator puts in every pixel shader. Needs a pack built with `nx_dksh_build --alpha-hw`: its
// meta/alpha_hw record lists every fragment DKSH whose alpha block was removed, with the byte offset of `at` in the
// fragment uniform block (PsRegs, slot 0). Opaque draws then run a shader with no kill, so the GPU can test depth
// before the shader (MK8 Deluxe does the same: nvnColorStateSetAlphaTest).
// `at` = (GX2 compare func + 1, or 0 = off; ref). func + 1 is already the DkCompareOp value (Never = 1 .. Always = 8).
// Pure logic: the shim (nx_sdl_gpu.cpp) supplies the pushed uniform bytes and the deko3d calls.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <unordered_map>

namespace nwii::nx::hwalpha {

enum class Mode : uint8_t { off, on, verify };

inline Mode parse(const char* v) {
    if (v == nullptr) return Mode::off;
    if (std::strcmp(v, "1") == 0) return Mode::on;
    if (std::strcmp(v, "verify") == 0) return Mode::verify;
    return Mode::off;
}

constexpr uint32_t kNever = 1;   // DkCompareOp_Never
constexpr uint32_t kAlways = 8;  // DkCompareOp_Always (deko3d: alpha test disabled)

// at.x -> DkCompareOp, exactly as latte_alpha_test_glsl() decides: not above 0.5 (also NaN) = no test; f = int(at.x
// + 0.5) - 1 in 0..7 = that func; any other f passes nothing (= Never).
inline uint32_t compare_op(float atx) {
    if (!(atx > 0.5f)) return kAlways;
    if (!(atx < 9.0f)) return kNever;  // int() of a huge value is undefined; f >= 8 fails every compare anyway
    const int op = int(atx + 0.5f);
    return op >= 1 && op <= 8 ? uint32_t(op) : kNever;
}

// meta/alpha_hw: one line per fragment DKSH whose alpha block was removed: "<16 hex>\t<at offset>\t<native kill 0|1>".
// Lines starting with '#' are comments.
struct Entry {
    uint32_t offset = 0;
    bool native_kill = false;  // the shader still has a discard of its own (only the alpha block was removed)
};

class Table {
public:
    // Returns the number of entries read; bad lines are skipped and counted in bad().
    size_t parse(std::string_view text) {
        size_t at = 0;
        while (at < text.size()) {
            size_t nl = text.find('\n', at);
            if (nl == std::string_view::npos) nl = text.size();
            std::string_view line = text.substr(at, nl - at);
            at = nl + 1;
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (line.empty() || line[0] == '#') continue;
            if (!parse_line(line)) ++bad_;
        }
        return map_.size();
    }
    const Entry* find(uint64_t hash) const {
        const auto it = map_.find(hash);
        return it == map_.end() ? nullptr : &it->second;
    }
    size_t size() const { return map_.size(); }
    size_t bad() const { return bad_; }
    bool empty() const { return map_.empty(); }

private:
    bool parse_line(std::string_view line) {
        const size_t t1 = line.find('\t');
        if (t1 != 16) return false;
        uint64_t h = 0;
        for (size_t i = 0; i < 16; ++i) {
            const char c = line[i];
            const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                          : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (v < 0) return false;
            h = (h << 4) | uint64_t(v);
        }
        const size_t t2 = line.find('\t', t1 + 1);
        const std::string_view off = line.substr(t1 + 1, (t2 == std::string_view::npos ? line.size() : t2) - t1 - 1);
        if (off.empty() || off.size() > 6) return false;
        uint32_t o = 0;
        for (char c : off) {
            if (c < '0' || c > '9') return false;
            o = o * 10 + uint32_t(c - '0');
        }
        if (o % 16 != 0) return false;  // std140 vec4
        Entry e;
        e.offset = o;
        e.native_kill = t2 != std::string_view::npos && line.substr(t2 + 1) == "1";
        map_[h] = e;
        return true;
    }
    std::unordered_map<uint64_t, Entry> map_;
    size_t bad_ = 0;
};

// What to do with the word and the pack record at boot.
enum class Boot : uint8_t {
    off,          // no word, no record: today's behaviour
    use,          // word + record: hardware alpha test on
    ignore_word,  // word without the record: log once, change nothing (the shaders still test alpha themselves)
    refuse_pack,  // record without the word: the pack's shaders have no alpha test; load the default pack instead
};
inline Boot boot(Mode mode, bool record) {
    if (mode == Mode::off) return record ? Boot::refuse_pack : Boot::off;
    return record ? Boot::use : Boot::ignore_word;
}

struct Counters {
    uint64_t draws_by_op[9] = {};  // [DkCompareOp], [0] = draws whose shader is not in the table (shader tests alpha)
    uint64_t color_binds = 0;
    uint64_t ref_sets = 0;
    uint64_t native = 0;  // alpha-on draws whose shader still has a native kill (hwalpha_native)
    uint64_t at_reads = 0;
};

// Mirrors what the command buffer has bound. A pipeline bind binds that pipeline's colour state (alpha test off).
struct Tracker {
    uint32_t bound_op = kAlways;
    bool ref_valid = false;
    uint32_t ref_bits = 0;
    const uint8_t* last_src = nullptr;  // memo of the last `at` read (same uniform push + same offset)
    int32_t last_off = -1;
    float last_x = 0.0f, last_y = 0.0f;

    void reset() { *this = Tracker{}; }           // new command buffer
    void on_pipeline_bound() { bound_op = kAlways; }
    void on_uniform_moved() { last_src = nullptr; }  // the fragment slot-0 push moved
};

inline uint32_t float_bits(float f) {
    uint32_t b;
    std::memcpy(&b, &f, sizeof b);
    return b;
}

// Before every draw. fs0 / fs0_size = the CPU view of the bound fragment slot-0 uniform data (what the GPU reads;
// bytes past fs0_size read as 0). entry = the bound fragment shader's table row (nullptr: it keeps its own alpha
// block, so the hardware test stays off). Gpu: bind_color(uint32_t op) binds the pipeline's colour state with that
// alphaCompareOp; set_ref(float) = dkCmdBufSetAlphaRef.
template <class Gpu>
inline void before_draw(Tracker& t, Counters* c, const Entry* entry, const uint8_t* fs0, uint32_t fs0_size, Gpu& gpu) {
    uint32_t op = kAlways;
    float ref = 0.0f;
    if (entry != nullptr) {
        const int32_t off = int32_t(entry->offset);
        if (fs0 != t.last_src || off != t.last_off) {
            float at[2] = {0.0f, 0.0f};
            if (fs0 != nullptr && entry->offset + 8 <= fs0_size) std::memcpy(at, fs0 + entry->offset, sizeof at);
            t.last_src = fs0;
            t.last_off = off;
            t.last_x = at[0];
            t.last_y = at[1];
            if (c) ++c->at_reads;
        }
        op = compare_op(t.last_x);
        ref = t.last_y;
        if (c) {
            ++c->draws_by_op[op];
            if (op != kAlways && entry->native_kill) ++c->native;
        }
    } else if (c) {
        ++c->draws_by_op[0];
    }
    if (op != t.bound_op) {
        gpu.bind_color(op);
        t.bound_op = op;
        if (c) ++c->color_binds;
    }
    if (op != kAlways && op != kNever && (!t.ref_valid || float_bits(ref) != t.ref_bits)) {
        gpu.set_ref(ref);
        t.ref_valid = true;
        t.ref_bits = float_bits(ref);
        if (c) ++c->ref_sets;
    }
}

}  // namespace nwii::nx::hwalpha
