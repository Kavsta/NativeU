#pragma once
// macdirect (2026-12-26) NWIIU_MTL_DRAW_DIRECT=1|verify (default off; acts on the macOS Metal backend only): the Mac
// counterpart of the Switch NWIIU_NX_DRAW_DIRECT step. The umbrella turns on the sub-words below; each sub-word can be
// set alone ("1") or switched off under the umbrella ("0"):
//   NWIIU_MTL_DD_UNI   uniform images of the stream path live in a persistent ring of shared (unified-memory)
//                      MTLBuffers. An image is written once into the ring when the draw is recorded (no staging copy,
//                      no SDL_PushGPU*UniformData copy into SDL's 32 KiB uniform buffers, no uniform-buffer pool
//                      traffic) and the flush binds it by buffer offset on the pass's render encoder
//                      (setVertexBufferOffset / setFragmentBufferOffset when the ring buffer is already bound).
//                      An image byte-equal to the stage's previous one reuses its ring bytes and binds nothing.
//                      A ring segment is rewritten only after every Metal command buffer that bound it has completed.
//   NWIIU_MTL_DD_IDX   reused PREP-DRAW records keep their index buffer resident on the GPU (the NWIIU_RESIDENT_INDEX
//                      path; no per-frame stage + upload of unchanged indices).
// verify: the legacy path still feeds the GPU; every ring image is compared with the bytes the legacy push sends
// (per-draw binding equality: same length, same bytes) and counted in the `mtldd:` line (bad must be 0).
//
// Pure (host-testable) here: word parsing, the ring allocator with its in-flight rule, the bind shadow, the stage
// dedupe, counters and the report line. The Metal side is src/mtl_draw_direct_metal.cpp.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace nwii::runtime::mtldd {

enum class Mode : uint8_t { Off, On, Verify };

struct Words {
    Mode mode{Mode::Off};  // the umbrella
    bool uni{false};
    bool idx{false};
    bool verify{false};  // uni runs in verify (legacy renders, ring compared)
    bool any() const { return uni || idx; }
};

inline Mode parse_mode(const char* v) {
    if (v == nullptr || v[0] == '\0') return Mode::Off;
    if (std::strcmp(v, "1") == 0) return Mode::On;
    if (std::strcmp(v, "verify") == 0) return Mode::Verify;
    return Mode::Off;
}

inline int tri(const char* v) {  // -1 = unset, 0 = off, 1 = on, 2 = verify
    if (v == nullptr || v[0] == '\0') return -1;
    if (std::strcmp(v, "verify") == 0) return 2;
    return std::strcmp(v, "1") == 0 ? 1 : 0;
}

inline Words parse(const char* umbrella, const char* uni, const char* idx) {
    Words w;
    w.mode = parse_mode(umbrella);
    const int u = tri(uni), i = tri(idx);
    w.uni = u == -1 ? w.mode != Mode::Off : u != 0;
    w.idx = i == -1 ? w.mode != Mode::Off : i != 0;
    w.verify = w.uni && (u == 2 || (u == -1 && w.mode == Mode::Verify));
    return w;
}

inline Words env_words() {
    return parse(std::getenv("NWIIU_MTL_DRAW_DIRECT"), std::getenv("NWIIU_MTL_DD_UNI"),
                 std::getenv("NWIIU_MTL_DD_IDX"));
}

// The process-wide words. Off macOS every word is off unless a test sets them.
inline Words& words_ref() {
#if defined(__APPLE__)
    static Words w = env_words();
#else
    static Words w{};
#endif
    return w;
}
inline const Words& words() { return words_ref(); }
inline void set_words_for_test(const Words& w) { words_ref() = w; }

inline const char* mode_name(Mode m) { return m == Mode::On ? "1" : m == Mode::Verify ? "verify" : "0"; }

inline std::string boot_line(const Words& w, bool metal, const char* why) {
    char line[256];
    std::snprintf(line, sizeof(line), "mtldd: umbrella=%s uni=%s idx=%d metal=%d%s%s", mode_name(w.mode),
                  !w.uni ? "0" : w.verify ? "verify" : "1", w.idx ? 1 : 0, metal ? 1 : 0,
                  why != nullptr && why[0] != '\0' ? " " : "", why != nullptr ? why : "");
    return line;
}

// ---- ring ---------------------------------------------------------------------------------------------------------
// Segments of GPU-visible memory. A batch (one recorded stream = one command buffer) appends images; several batches
// share a segment until it is full. A segment may be rewritten from offset 0 only when no command buffer that bound
// it is still in flight: its last batch serial must be below the oldest in-flight serial, and it must not carry data
// of the batch being recorded.
struct Ref {
    static constexpr uint32_t kNone = UINT32_MAX;
    uint32_t seg{kNone};
    uint32_t offset{};
    bool ok() const { return seg != kNone; }
    bool operator==(const Ref&) const = default;
};

struct RingConfig {
    uint32_t seg_bytes{4u << 20};
    uint32_t slack{64u << 10};  // kept free at the end: a shader block longer than its image stays inside the buffer
    uint32_t align{64};
    uint64_t cap_bytes{256ull << 20};
};

struct RingStats {
    uint64_t allocs{}, bytes{}, declined{}, created{}, recycled{};
};

class Ring {
public:
    // bytes -> (handle, cpu pointer); false = no memory (the ring declines from then on for this call)
    using Create = std::function<bool(uint32_t bytes, void*& handle, uint8_t*& cpu)>;

    struct Seg {
        void* handle{};
        uint8_t* cpu{};
        uint32_t size{};
        uint32_t used{};
        uint64_t last_serial{};
    };

    Ring() = default;
    Ring(RingConfig cfg, Create create) : cfg_(cfg), create_(std::move(create)) {}

    const RingConfig& config() const { return cfg_; }
    size_t segments() const { return segs_.size(); }
    uint64_t total_bytes() const { return uint64_t{cfg_.seg_bytes} * segs_.size(); }
    const Seg& seg(uint32_t i) const { return segs_[i]; }
    uint8_t* cpu(Ref r) const { return segs_[r.seg].cpu + r.offset; }
    void* handle(Ref r) const { return segs_[r.seg].handle; }
    RingStats& stats() { return stats_; }

    // The serial of the batch being recorded. Serials start at 1 and only grow.
    uint64_t batch() const { return batch_; }
    // The recorded batch was flushed. `bound` = a command buffer bound ring bytes of it and will report completion
    // through completed(); false = nothing on the GPU refers to this batch.
    void end_batch(bool bound) {
        if (bound) inflight_.push_back(batch_);
        ++batch_;
    }
    // Completion of every batch up to `serial` (command buffers of one queue complete in order).
    void completed(uint64_t serial) {
        while (!inflight_.empty() && inflight_.front() <= serial) inflight_.pop_front();
    }
    size_t inflight() const { return inflight_.size(); }

    bool reusable(const Seg& s) const {
        if (s.last_serial == batch_) return false;  // carries data of the batch being recorded
        return inflight_.empty() || s.last_serial < inflight_.front();
    }

    Ref alloc(uint32_t bytes) {
        const uint32_t need = round_up(bytes);
        if (bytes == 0 || need > usable()) {
            ++stats_.declined;
            return {};
        }
        if (cur_ != Ref::kNone) {
            auto& s = segs_[cur_];
            if (s.used + need <= usable()) return take(cur_, need, bytes);
        }
        for (uint32_t i = 0; i < segs_.size(); ++i) {
            if (i == cur_ || !reusable(segs_[i])) continue;
            segs_[i].used = 0;
            ++stats_.recycled;
            cur_ = i;
            return take(i, need, bytes);
        }
        if (total_bytes() + cfg_.seg_bytes > cfg_.cap_bytes || !create_) {
            ++stats_.declined;
            return {};
        }
        Seg s;
        if (!create_(cfg_.seg_bytes, s.handle, s.cpu) || s.cpu == nullptr) {
            ++stats_.declined;
            return {};
        }
        s.size = cfg_.seg_bytes;
        segs_.push_back(s);
        ++stats_.created;
        cur_ = static_cast<uint32_t>(segs_.size() - 1);
        return take(cur_, need, bytes);
    }

private:
    uint32_t usable() const { return cfg_.seg_bytes > cfg_.slack ? cfg_.seg_bytes - cfg_.slack : 0; }
    uint32_t round_up(uint32_t n) const { return (n + cfg_.align - 1) / cfg_.align * cfg_.align; }
    Ref take(uint32_t i, uint32_t need, uint32_t bytes) {
        auto& s = segs_[i];
        const Ref r{i, s.used};
        s.used += need;
        s.last_serial = batch_;
        ++stats_.allocs;
        stats_.bytes += bytes;
        return r;
    }

    RingConfig cfg_{};
    Create create_{};
    std::vector<Seg> segs_;
    std::deque<uint64_t> inflight_;
    uint64_t batch_{1};
    uint32_t cur_{Ref::kNone};
    RingStats stats_{};
};

// ---- stage dedupe -------------------------------------------------------------------------------------------------
// The previous ring image of a stage within the batch. An image with the same length and bytes is that image.
struct LastImage {
    Ref ref{};
    uint32_t bytes{};
    uint32_t slot{UINT32_MAX};
    void reset() { *this = {}; }
    bool same(const Ring& ring, const void* data, uint32_t n) const {
        return ref.ok() && bytes == n && std::memcmp(ring.cpu(ref), data, n) == 0;
    }
};

// ---- bind shadow --------------------------------------------------------------------------------------------------
// What the pass's encoder has at uniform index 0 of each stage (0 vertex, 1 fragment). `handle` is the Metal buffer
// the encoder holds there (ours or SDL's), `direct` = the ring owns the index (SDL's own binds are dropped).
enum class BindOp : uint8_t { None, Offset, Full };

struct BindShadow {
    struct Stage {
        void* handle{};
        uint32_t offset{};
        bool direct{};
    };
    Stage stage[2]{};
    void reset() { stage[0] = stage[1] = {}; }
    // The op that makes (handle, offset) current for the stage.
    BindOp bind(int s, void* handle, uint32_t offset) {
        auto& b = stage[s & 1];
        BindOp op = BindOp::Full;
        if (b.handle == handle) op = b.direct && b.offset == offset ? BindOp::None : BindOp::Offset;
        b = {handle, offset, true};
        return op;
    }
    // The legacy path takes the stage back: SDL's next bind goes through. true = it was direct.
    bool release(int s) {
        auto& b = stage[s & 1];
        const bool was = b.direct;
        b.direct = false;
        return was;
    }
    // SDL bound its own buffer at the index (seen by the hook while the stage is not direct).
    void foreign(int s, void* handle, uint32_t offset) { stage[s & 1] = {handle, offset, false}; }
    bool drops_foreign(int s) const { return stage[s & 1].direct; }
};

// ---- counters -----------------------------------------------------------------------------------------------------
struct Stats {
    uint64_t images{};       // images offered (both stages)
    uint64_t ring{};         // written into the ring
    uint64_t ring_bytes{};
    uint64_t same{};         // equal to the stage's previous image: no write
    uint64_t declined{};     // no ring room / oversize: legacy
    uint64_t bind_full{}, bind_offset{}, bind_none{};
    uint64_t legacy_push{};  // pushes that still went through SDL
    uint64_t dropped{};      // SDL uniform binds dropped by the hook
    uint64_t checked{}, bad{};  // verify
    uint64_t no_encoder{};   // passes without a captured encoder (ring not used)
    uint64_t idx_resident{}, idx_staged{};
};

inline std::string report_line(uint64_t swap, uint32_t frames, const Words& w, const Stats& s, const Ring& ring) {
    const double f = frames != 0 ? double(frames) : 1.0;
    char line[640];
    std::snprintf(line, sizeof(line),
                  "mtldd: swap=%llu uni=%s idx=%d images/f=%.1f ring/f=%.1f ring_kb/f=%.1f same/f=%.1f declined/f=%.2f "
                  "bind_full/f=%.1f bind_offset/f=%.1f bind_none/f=%.1f legacy_push/f=%.1f dropped/f=%.1f segs=%zu "
                  "seg_mb=%.1f inflight=%zu recycled=%llu no_encoder=%llu idx_resident/f=%.1f idx_staged/f=%.1f "
                  "checked=%llu bad=%llu",
                  static_cast<unsigned long long>(swap), !w.uni ? "0" : w.verify ? "verify" : "1", w.idx ? 1 : 0,
                  s.images / f, s.ring / f, s.ring_bytes / 1024.0 / f, s.same / f, s.declined / f, s.bind_full / f,
                  s.bind_offset / f, s.bind_none / f, s.legacy_push / f, s.dropped / f, ring.segments(),
                  ring.total_bytes() / 1048576.0, ring.inflight(), static_cast<unsigned long long>(
                      const_cast<Ring&>(ring).stats().recycled),
                  static_cast<unsigned long long>(s.no_encoder), s.idx_resident / f, s.idx_staged / f,
                  static_cast<unsigned long long>(s.checked), static_cast<unsigned long long>(s.bad));
    return line;
}

// ---- Metal side (src/mtl_draw_direct_metal.cpp; stubs off macOS) --------------------------------------------------
namespace metal {
// Installs the command-buffer hook that notes the render encoder of each pass. false = no Metal / hook failed.
bool install();
// A shared MTLBuffer of `bytes`; false until the device is known (first encoder seen) or on failure.
bool create_segment(uint32_t bytes, void*& handle, uint8_t*& cpu);
// The encoder of the render pass the calling thread just began (SDL_BeginGPURenderPass). false = none seen.
bool pass_begin();
void pass_end();
// Makes (handle, offset) current at uniform index 0 of the stage (0 vertex, 1 fragment) on the pass encoder and
// takes the index from SDL (its own uniform binds there are dropped until release). Returns what was encoded.
BindOp bind(int stage, void* handle, uint32_t offset);
// The stage goes back to SDL (its next uniform bind is let through). true = the ring owned it.
bool release(int stage);
// The command buffer of the current pass reports `serial` when the GPU has finished it. false = not attached.
bool attach_completion(uint64_t serial);
// Highest serial reported so far.
uint64_t completed_serial();
// SDL uniform binds dropped since the last call.
uint64_t take_dropped();
}  // namespace metal

}  // namespace nwii::runtime::mtldd
