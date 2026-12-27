#pragma once

// nxstage NWIIU_NX_GX2_STAGE=off|1|check (default off; Switch builds only, NWIIU_PLATFORM_SWITCH; Mac never reads it).
//
// Why: with GX2_REC every GX2 call made while a display list records became one RecordedDisplayListCommand on the
// recording core (a CPUContext copy at the call, a ~140-byte object built and moved into a vector, a payload vector,
// the arena scope / probe TLS), and Yoshi re-records its top-level lists every frame.
//
// How (=1):
//  - The recording core appends one compact record per call to its own staging stream: blocks of kBlockWords
//    (1,024) 32-bit words, chained; a record never straddles two blocks (an oversize record gets a block of its own).
//    No lock, no atomic, no heap call once the blocks exist (they are kept and reused after every flush).
//  - Record = header word (command 16 | gpr count 4 | fpr count 4 | stack words 3 | payload flag 1), payload bytes
//    (only with the flag), r3.. up to the last non-zero GPR, f1.. up to the last non-zero FPR (two words each), the
//    stack words, the payload padded to whole words. Decoding fills the trimmed registers with zero, so it is lossless.
//  - Merges at append (only with the record just before, never across a flush):
//      same:    a payload-less record identical to the previous one, of an idempotent setter (shader / uniform
//               block / texture / attribute buffer binds), is dropped: the second call writes the same state.
//      uniform: GX2Set{Vertex,Pixel}UniformReg(o2, c2, data) right after the same call with o1 + c1 == o2 extends
//               the previous record to (o1, c1 + c2) with both payloads back to back (one bank write, same words).
//  - Flush = hand-off: the staged records become the list's RecordedDisplayListCommand vector at GX2EndDisplayList,
//    before a nested Begin pushes the outer list, before GX2CopyDisplayList appends into the recording and before a
//    save state. From there everything (End accounting, replay, memo, xfer, seg) is unchanged. The guest-visible list
//    size still advances by one token per call.
// check: both paths record. Each flush decodes the staged records and compares them with the old path's records
//    passed through the same merge rules (reference implementation below, separate from the in-stream merge);
//    mismatches are counted; the old records are the ones kept. `nxstage:` line every 300 swaps.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string_view>
#include <vector>

namespace nwii::runtime::gx2stage {

enum class Mode : uint8_t { off, on, check };

inline Mode parse(const char* value) {
    if (value == nullptr) return Mode::off;
    const std::string_view v(value);
    if (v == "1" || v == "on") return Mode::on;
    if (v == "check") return Mode::check;
    return Mode::off;
}

// Host tests may switch the word on outside a Switch build.
inline bool& host_allowed_for_test() {
    static bool allowed = false;
    return allowed;
}

// Read per runtime (not cached), so tests run every mode in one process.
inline Mode mode_from_env() {
#if defined(NWIIU_PLATFORM_SWITCH)
    return parse(std::getenv("NWIIU_NX_GX2_STAGE"));
#else
    return host_allowed_for_test() ? parse(std::getenv("NWIIU_NX_GX2_STAGE")) : Mode::off;
#endif
}

inline const char* mode_name(Mode m) {
    return m == Mode::on ? "1" : m == Mode::check ? "check" : "off";
}

// Merge class of a display-list command (set once per command at registration, by name).
enum class Merge : uint8_t { none, same, uniform };

inline Merge merge_class(std::string_view name) {
    if (name == "GX2SetVertexUniformReg" || name == "GX2SetPixelUniformReg") return Merge::uniform;
    if (name == "GX2SetVertexShader" || name == "GX2SetPixelShader" || name == "GX2SetFetchShader" ||
        name == "GX2SetVertexUniformBlock" || name == "GX2SetPixelUniformBlock" ||
        name == "GX2SetVertexTexture" || name == "GX2SetPixelTexture" || name == "GX2SetAttribBuffer")
        return Merge::same;
    return Merge::none;
}

constexpr uint32_t kBlockWords = 1024;
constexpr uint32_t kMaxGpr = 8, kMaxFpr = 8, kMaxStack = 5;

// One call as the recorder sees it (registers r3..r10, f1..f8 lane 0, stack argument words).
struct In {
    uint32_t command{};
    const uint32_t* gpr{};  // 8
    const uint64_t* fpr{};  // 8
    const uint32_t* stack{};
    uint32_t nstack{};
    uint32_t bytes{};  // payload size
    Merge merge{Merge::none};
};

// A decoded record.
struct View {
    uint32_t command{};
    std::array<uint32_t, kMaxGpr> gpr{};
    std::array<uint64_t, kMaxFpr> fpr{};
    std::array<uint32_t, kMaxStack> stack{};
    uint32_t nstack{};
    const uint8_t* data{};
    uint32_t bytes{};
};

struct Stats {
    uint64_t calls{};       // appends
    uint64_t stored{};      // records kept in the stream
    uint64_t same{};        // dropped duplicates
    uint64_t uniform{};     // uniform writes merged into the previous record
    uint64_t words{};       // words appended
    uint64_t flushes{};
    uint64_t blocks{};      // blocks allocated (warm-up only)
    uint64_t rollbacks{};   // payload read faults
    uint64_t check_flushes{};
    uint64_t check_records{};
    uint64_t check_bad{};   // flushes whose decoded records differ
};

namespace detail {
inline uint32_t trim32(const uint32_t* v, uint32_t n) {
    while (n != 0 && v[n - 1] == 0) --n;
    return n;
}
inline uint32_t trim64(const uint64_t* v, uint32_t n) {
    while (n != 0 && v[n - 1] == 0) --n;
    return n;
}
}  // namespace detail

class Stream {
public:
    // Appends one call. Returns where its payload goes (in.bytes bytes; the caller fills them), or nullptr when
    // there is no payload or the record was merged away as a duplicate. Call rollback() if filling the payload
    // fails: the stream is then exactly as before this append.
    uint8_t* append(const In& in, Stats& st) {
        ++st.calls;
        const uint32_t ngpr = detail::trim32(in.gpr, kMaxGpr);
        const uint32_t nfpr = detail::trim64(in.fpr, kMaxFpr);
        const uint32_t nstack = in.nstack > kMaxStack ? kMaxStack : in.nstack;
        const uint32_t pw = (in.bytes + 3) / 4;
        const uint32_t hp = in.bytes != 0 ? 1u : 0u;
        const uint32_t need = 1 + hp + ngpr + 2 * nfpr + nstack + pw;
        const uint32_t header = (in.command & 0xFFFFu) | (ngpr << 16) | (nfpr << 20) | (nstack << 24) | (hp << 27);
        undo_ = Undo{};
        undo_.cur = cur_;
        undo_.used = cur_ < blocks_.size() ? blocks_[cur_].used : 0;
        undo_.has_last = has_last_;
        undo_.last_block = last_block_;
        undo_.last_off = last_off_;
        undo_.last_words = last_words_;
        undo_.last_merge = last_merge_;
        undo_.st = st;
        if (has_last_ && in.merge == last_merge_) {
            uint32_t* last = blocks_[last_block_].words.get() + last_off_;
            if (in.merge == Merge::same && in.bytes == 0 && last[0] == header &&
                last_words_ == need) {
                uint32_t* p = scratch_;
                write_body(p, in, ngpr, nfpr, nstack);
                if (std::memcmp(last + 1, scratch_, (need - 1) * 4) == 0) {
                    ++st.same;
                    undo_.valid = true;
                    return nullptr;
                }
            }
            if (in.merge == Merge::uniform && last_block_ == cur_ && in.bytes != 0 && (in.bytes & 3) == 0 &&
                (last[0] & 0xFFFFu) == (in.command & 0xFFFFu) && ((last[0] >> 27) & 1) != 0 &&
                ((last[0] >> 16) & 0xF) >= 2 && in.gpr[1] != 0 &&
                last_off_ + last_words_ == blocks_[cur_].used) {
                if (last[3] != 0 && last[2] + last[3] == in.gpr[0] && (last[1] & 3) == 0) {
                    if (blocks_[cur_].used + pw > blocks_[cur_].cap && blocks_[cur_].used == last_words_) {
                        // the record fills its block alone: grow that block, contents kept (same offsets)
                        Block& b = blocks_[cur_];
                        const uint32_t cap = b.used + pw > kBlockWords ? b.used + pw : kBlockWords;
                        std::unique_ptr<uint32_t[]> words(new uint32_t[cap]);
                        std::memcpy(words.get(), b.words.get(), b.used * 4);
                        b.words = std::move(words);
                        b.cap = cap;
                        ++st.blocks;
                        last = b.words.get() + last_off_;
                    } else if (blocks_[cur_].used + pw > blocks_[cur_].cap) {
                        // no room to extend in place: copy the record to the next block (the original stays
                        // intact until the next append, so a rollback restores it by the saved block usage)
                        const uint32_t lw = last_words_;
                        const size_t from_block = cur_;
                        const uint32_t from_off = last_off_;
                        blocks_[cur_].used -= lw;
                        Block& nb = room(lw + pw, st);
                        std::memcpy(nb.words.get() + nb.used, blocks_[from_block].words.get() + from_off, lw * 4);
                        last_block_ = cur_;
                        last_off_ = nb.used;
                        nb.used += lw;
                        last = nb.words.get() + last_off_;
                        undo_.relocated = true;
                    }
                    uint32_t* lgpr = last + 2;  // header, payload bytes, then r3, r4
                    undo_.merged = true;
                    undo_.old_count = lgpr[1];
                    undo_.old_bytes = last[1];
                    lgpr[1] += in.gpr[1];
                    last[1] += in.bytes;
                    uint8_t* to = reinterpret_cast<uint8_t*>(blocks_[cur_].words.get() + blocks_[cur_].used);
                    blocks_[cur_].used += pw;
                    last_words_ += pw;
                    st.words += pw;
                    ++st.uniform;
                    undo_.valid = true;
                    return to;
                }
            }
        }
        Block& b = room(need, st);
        uint32_t* p = b.words.get() + b.used;
        last_block_ = cur_;
        last_off_ = b.used;
        last_words_ = need;
        last_merge_ = in.merge;
        has_last_ = true;
        *p++ = header;
        if (hp) *p++ = in.bytes;
        write_body(p, in, ngpr, nfpr, nstack);
        uint8_t* payload = nullptr;
        if (pw != 0) {
            p[pw - 1] = 0;  // padding bytes are defined
            payload = reinterpret_cast<uint8_t*>(p);
        }
        b.used += need;
        ++st.stored;
        st.words += need;
        undo_.valid = true;
        return payload;
    }

    void rollback(Stats& st) {
        if (!undo_.valid) return;
        undo_.valid = false;
        if (undo_.merged && !undo_.relocated) {
            uint32_t* last = blocks_[undo_.last_block].words.get() + undo_.last_off;
            last[3] = undo_.old_count;
            last[1] = undo_.old_bytes;
        }
        cur_ = undo_.cur;
        if (cur_ < blocks_.size()) blocks_[cur_].used = undo_.used;
        has_last_ = undo_.has_last;
        last_block_ = undo_.last_block;
        last_off_ = undo_.last_off;
        last_words_ = undo_.last_words;
        last_merge_ = undo_.last_merge;
        const uint64_t calls = st.calls, blocks = st.blocks, rollbacks = st.rollbacks;
        st = undo_.st;
        st.calls = calls;
        st.blocks = blocks;
        st.rollbacks = rollbacks + 1;
    }

    bool empty() const { return blocks_.empty() || (cur_ == 0 && blocks_[0].used == 0); }

    template <class F>
    void for_each(F&& f) const {
        View v;
        for (size_t bi = 0; bi <= cur_ && bi < blocks_.size(); ++bi) {
            const Block& b = blocks_[bi];
            uint32_t at = 0;
            while (at < b.used) {
                const uint32_t* p = b.words.get() + at;
                const uint32_t h = *p++;
                v = View{};
                v.command = h & 0xFFFFu;
                const uint32_t ngpr = (h >> 16) & 0xF, nfpr = (h >> 20) & 0xF, nstack = (h >> 24) & 7;
                const uint32_t hp = (h >> 27) & 1;
                v.bytes = hp ? *p++ : 0;
                for (uint32_t i = 0; i < ngpr; ++i) v.gpr[i] = *p++;
                for (uint32_t i = 0; i < nfpr; ++i) {
                    v.fpr[i] = uint64_t{p[0]} | (uint64_t{p[1]} << 32);
                    p += 2;
                }
                v.nstack = nstack;
                for (uint32_t i = 0; i < nstack; ++i) v.stack[i] = *p++;
                v.data = v.bytes != 0 ? reinterpret_cast<const uint8_t*>(p) : nullptr;
                p += (v.bytes + 3) / 4;
                at = static_cast<uint32_t>(p - b.words.get());
                f(static_cast<const View&>(v));
            }
        }
    }

    // After a flush: the blocks are kept for the next records; merges never reach back past this point.
    void reset() {
        for (size_t i = 0; i <= cur_ && i < blocks_.size(); ++i) blocks_[i].used = 0;
        cur_ = 0;
        has_last_ = false;
        undo_.valid = false;
    }

    size_t block_count() const { return blocks_.size(); }

private:
    struct Block {
        std::unique_ptr<uint32_t[]> words;
        uint32_t cap{};
        uint32_t used{};
    };
    struct Undo {
        size_t cur{};
        uint32_t used{};
        bool has_last{};
        size_t last_block{};
        uint32_t last_off{};
        uint32_t last_words{};
        Merge last_merge{};
        bool merged{};
        uint32_t old_count{}, old_bytes{};
        bool relocated{};
        Stats st{};
        bool valid{};
    };

    static void write_body(uint32_t*& p, const In& in, uint32_t ngpr, uint32_t nfpr, uint32_t nstack) {
        for (uint32_t i = 0; i < ngpr; ++i) *p++ = in.gpr[i];
        for (uint32_t i = 0; i < nfpr; ++i) {
            *p++ = static_cast<uint32_t>(in.fpr[i]);
            *p++ = static_cast<uint32_t>(in.fpr[i] >> 32);
        }
        for (uint32_t i = 0; i < nstack; ++i) *p++ = in.stack[i];
    }

    Block& room(uint32_t need, Stats& st) {
        if (blocks_.empty()) add_block(need, st);
        if (blocks_[cur_].used + need <= blocks_[cur_].cap) return blocks_[cur_];
        if (blocks_[cur_].used == 0) {  // an empty block too small for an oversize record: grow it
            add_block_at(cur_, need, st);
            return blocks_[cur_];
        }
        ++cur_;
        if (cur_ == blocks_.size()) add_block(need, st);
        else if (blocks_[cur_].cap < need) add_block_at(cur_, need, st);
        blocks_[cur_].used = 0;
        return blocks_[cur_];
    }
    void add_block(uint32_t need, Stats& st) {
        blocks_.emplace_back();
        add_block_at(blocks_.size() - 1, need, st);
    }
    void add_block_at(size_t i, uint32_t need, Stats& st) {
        const uint32_t cap = need > kBlockWords ? need : kBlockWords;
        blocks_[i].words.reset(new uint32_t[cap]);
        blocks_[i].cap = cap;
        blocks_[i].used = 0;
        ++st.blocks;
    }

    std::vector<Block> blocks_;
    size_t cur_{};
    bool has_last_{};
    size_t last_block_{};
    uint32_t last_off_{};
    uint32_t last_words_{};
    Merge last_merge_{Merge::none};
    Undo undo_{};
    uint32_t scratch_[1 + kMaxGpr + 2 * kMaxFpr + kMaxStack]{};
};

// Reference merge for check mode: the old path's records (full registers, owned payload) through the same rules,
// written separately from the in-stream merge.
struct Ref {
    uint32_t command{};
    std::array<uint32_t, kMaxGpr> gpr{};
    std::array<uint64_t, kMaxFpr> fpr{};
    std::array<uint32_t, kMaxStack> stack{};
    uint32_t nstack{};
    std::vector<uint8_t> data;
};

template <class MergeOf>
inline std::vector<Ref> reference_merge(const std::vector<Ref>& in, MergeOf merge_of) {
    std::vector<Ref> out;
    out.reserve(in.size());
    for (const Ref& r : in) {
        if (!out.empty()) {
            Ref& l = out.back();
            const Merge m = merge_of(r.command);
            if (l.command == r.command && m == Merge::same && r.data.empty() && l.data.empty() &&
                l.gpr == r.gpr && l.fpr == r.fpr && l.nstack == r.nstack && l.stack == r.stack)
                continue;
            if (l.command == r.command && m == Merge::uniform && !l.data.empty() && !r.data.empty() &&
                l.gpr[1] != 0 && r.gpr[1] != 0 && l.gpr[0] + l.gpr[1] == r.gpr[0] && l.data.size() % 4 == 0 &&
                r.data.size() % 4 == 0) {
                l.gpr[1] += r.gpr[1];
                l.data.insert(l.data.end(), r.data.begin(), r.data.end());
                continue;
            }
        }
        out.push_back(r);
    }
    return out;
}

// True when the decoded stream equals the reference records (registers, stack words, payload bytes).
inline bool same_records(const Stream& s, const std::vector<Ref>& ref, size_t* first_bad = nullptr) {
    size_t i = 0;
    bool ok = true;
    s.for_each([&](const View& v) {
        if (!ok) return;
        if (i >= ref.size()) {
            ok = false;
            return;
        }
        const Ref& r = ref[i];
        if (v.command != r.command || v.gpr != r.gpr || v.fpr != r.fpr || v.nstack != r.nstack ||
            v.stack != r.stack || v.bytes != r.data.size() ||
            (v.bytes != 0 && std::memcmp(v.data, r.data.data(), v.bytes) != 0)) {
            ok = false;
            return;
        }
        ++i;
    });
    if (ok && i != ref.size()) ok = false;
    if (!ok && first_bad != nullptr) *first_bad = i;
    return ok;
}

// `nxstage:` line (per frame over `frames` swaps).
inline int format_line(char* out, size_t cap, uint64_t swap, Mode m, const Stats& d, double frames) {
    const double f = frames > 0 ? frames : 1.0;
    return std::snprintf(out, cap,
                         "nxstage: swap=%llu mode=%s calls/f=%.1f stored/f=%.1f same/f=%.1f uniform/f=%.1f "
                         "kw/f=%.2f flushes/f=%.1f blocks=%llu rollbacks=%llu check_flushes=%llu "
                         "check_records=%llu mismatches=%llu",
                         static_cast<unsigned long long>(swap), mode_name(m), d.calls / f, d.stored / f,
                         d.same / f, d.uniform / f, d.words / f / 1000.0, d.flushes / f,
                         static_cast<unsigned long long>(d.blocks), static_cast<unsigned long long>(d.rollbacks),
                         static_cast<unsigned long long>(d.check_flushes),
                         static_cast<unsigned long long>(d.check_records),
                         static_cast<unsigned long long>(d.check_bad));
}

}  // namespace gx2stage
