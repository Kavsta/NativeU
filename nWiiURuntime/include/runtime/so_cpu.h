#pragma once
// socpu NWIIU_SO_CPU: stream-out kernels on the CPU.
//
// The stream-out compute kernel text (latte_shader.h translate_streamout_compute)
// is compiled into a tiny register program and run over the draw's vertices on
// the CPU, structure-of-arrays, 64 vertices per chunk. The front end accepts
// ONLY the statement forms our emitter writes for straight-line float kernels
// (moves, adds, IEEE and Latte "zero wins" multiplies, -(x), abs(x), CND selects,
// MULLO_UINT and shifts on bit patterns); any other
// line rejects the whole kernel (Program::ok() false, Program::error names the
// first unmatched line) and the caller keeps the GPU path. Never guesses.
//
// Semantics follow GLSL exactly as the kernel text says, one rounding per op,
// left-to-right sums. src/so_cpu.cpp is built with floating-point contraction
// off and no fast-math, so Mac and Switch give identical bits.
// No game content: the kernels come from the running title.
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::socpu {

// NWIIU_SO_CPU: 0 off, 1 CPU result lands, 2 verify (GPU result lands, CPU compared).
inline int parse_mode(const char* v) {
    if (v == nullptr || v[0] == '\0' || v[0] == '0') return 0;
    return v[0] == '2' ? 2 : 1;
}

enum class Op : uint8_t {
    Load, Vid, Add, Mul, Mul0, Neg, Abs,
    IMul, Shl, Shr, Sar,             // MULLO_UINT, LSHL, LSHR, ASHR (bit patterns)
    IAdd,                            // ADD_INT (bit patterns, wraps) - lock60; appended: enum values above unchanged
    CndE, CndGt, CndGe,              // (a == / > / >= 0.0 ? b : c)
    CndEi, CndGti, CndGei,           // (floatBitsToInt(a) == / > / >= 0 ? b : c)
    // nusoport NWIIU_SO_GATHER: one component of fbK[clamp(floatBitsToInt(a) + off, 0, n - 1)]
    // (a uniform-block fetch with a per-vertex index, e.g. a bone palette). a = the index value,
    // b.index = Program::gathers id (b.scalar set; an immediate, not a slot). Appended.
    Gather,
};

// nusoport: where a Gather reads in the job's uniform image (Job::uniforms).
struct GatherSpec {
    uint32_t base{};     // first word of fbK in the VsRegs image
    uint32_t vectors{};  // fbK.length()
    uint32_t offset{};   // the fetch's vector offset, added as int (wraps like GLSL int +)
    uint32_t comp{};     // 0..3
    uint32_t block{};    // K (the fbK slot of the kernel's fetch-block list)
};

struct Operand {
    uint16_t index{};
    bool scalar{};  // index names a scalar slot (constant / uniform / per-job op), else a column
};

struct Instr {
    Op op{};
    uint16_t dst{};  // column (vertex code) or scalar slot (scalar code)
    Operand a, b, c;  // Load: a.index = input slot, b.index = component; c only for Cnd*
};

struct Store {
    uint8_t buffer{};
    uint16_t offset{};  // dword within the record
    Operand src;
};

struct Program {
    std::string error;  // empty = accepted
    std::vector<uint32_t> scalar_init;  // bits of every scalar slot before the uniform loads
    struct UniformLoad { uint16_t scalar; uint32_t word; };
    std::vector<UniformLoad> uniform_loads;
    std::vector<Instr> scalar_code;  // per job, operands are scalars
    std::vector<Instr> code;         // per vertex column ops (dst = physical column)
    std::vector<Store> stores;       // last writer per (buffer, offset)
    uint32_t columns{};              // physical columns after slot reuse
    uint32_t values{};               // virtual column values before reuse (stat)
    uint32_t uniform_words{};        // words the uniform image must have
    uint32_t input_slots{};          // input slots read (max + 1)
    uint32_t write_mask{};           // soBaseB declared
    std::array<uint32_t, 4> record_words{};  // max offset + 1 per buffer
    std::array<uint32_t, 4> written{};       // distinct offsets per buffer
    // yarn2: input slots the vertex code loads (bit s = slot s; slots past 63
    // all share bit 63) and the per-job scalars that are a latte_mul0 operand
    // of vertex code (NWIIU_SO_SPEC classifies these per job).
    uint64_t live_slots{};
    std::vector<uint16_t> spec_slots;
    std::vector<GatherSpec> gathers;  // nusoport: Op::Gather tables (b.index)
    bool ok() const { return error.empty(); }
    bool slot_live(uint32_t s) const { return (live_slots >> (s < 63 ? s : 63)) & 1u; }
};

Program compile(std::string_view glsl);

// nxcull (NWIIU_NX_DRAW_CULL): the position slice of a full vertex shader. With poison_dead a
// line the front end cannot read is accepted when every location it writes can be named
// syntactically: those become unknown ("poison"), an operation on poison is poison, and a store
// of poison rejects the program. Lines that could make later code conditional (exec-mask writes,
// loops, break, return, discard) still reject. Default: exactly compile(glsl).
struct CompileOptions {
    bool poison_dead{};
    // nusoport NWIIU_SO_GATHER: accept `{ vec4 f = fbK[clamp(floatBitsToInt(x) + n, 0, fbK.length() - 1)];`
    // (Op::Gather). Off: such a kernel is rejected as before (it stays on the GPU path).
    bool gather{};
};
// NWIIU_SO_GATHER (default 0 = off): what compile(glsl) without options uses.
bool gather_enabled();
void set_gather_for_test(int value);  // -1 = follow the env word
Program compile(std::string_view glsl, const CompileOptions& options);

struct Job {
    const uint32_t* input{};   // vertices * slots * 4 words, host order (the GPU path's soIn)
    uint32_t slots{};
    // yarn2 NWIIU_SO_FAST planar input (used when planes != nullptr, input is
    // then ignored): slot s, vertex v, component c = planes[s][v * plane_words[s] + c];
    // a null plane or c >= plane_words[s] reads 0 (same as the zero-filled soIn).
    const uint32_t* const* planes{};
    const uint32_t* plane_words{};
    const uint32_t* uniforms{};  // the GPU path's VsRegs image (gpu_uniforms)
    size_t uniform_words{};
    uint32_t vertices{};
    uint32_t first{};            // so.z (R[0].x = first + vertex)
    std::array<uint32_t, 4> base{};    // soBaseIn (dwords into out)
    std::array<uint32_t, 4> stride{};  // soStride (dwords per vertex)
    uint32_t* out{};
    size_t out_words{};
};

// Runs the program. Returns false (nothing written) when the job does not fit
// the program: an input slot or uniform word past the given data, a record
// offset past the stride, or a write past out_words; why gets the reason.
bool run(const Program& program, const Job& job, std::string* why = nullptr);

// ---- yarn2 NWIIU_SO_SPEC: value-specialised variants -----------------------
// Per job, every scalar in Program::spec_slots is classed zero (+-0), one
// (exactly 1.0f) or other (2 bits each, first 32 slots; the rest count as
// other). A variant for that class key rewrites only exact identities:
//   latte_mul0(x, +-0) -> +0 constant (latte_mul0 defines it for inf / NaN too)
//   latte_mul0(x, 1.0) -> x + 0.0 (same bits for every x)
//   x + 0.0 -> x when x is an arithmetic result that is never -0 (so already quiet)
//   operations on constants only fold; operations on per-job scalars only move
//   to the per-job scalar code. Plain IEEE multiplies are never specialised.
// Then dead code (and the loads feeding it: live_slots) is removed.
// NWIIU_SO_SPEC: 0 off, 1 on, 2 verify (generic lands, variant compared).
inline int parse_spec_mode(const char* v) { return parse_mode(v); }

// The per-job scalar values (constants, uniform loads, scalar code); false if
// the uniform image is too short (run() would refuse the job).
bool eval_scalars(const Program& program, const uint32_t* uniforms, size_t uniform_words,
                  std::vector<uint32_t>& scalars);
uint64_t spec_key(const Program& program, const uint32_t* scalars);
// The variant of `program` for one class key (a complete Program; run() takes it).
Program specialise(const Program& program, uint64_t key);

// Small per-kernel variant cache (cap entries, the generic program beyond).
class SpecCache {
public:
    explicit SpecCache(size_t cap = 16) : cap_(cap) {}
    // Returns the variant for this key, or &generic when the cache is full.
    const Program* get(const Program& generic, uint64_t key, bool* built = nullptr);
    size_t size() const { return variants_.size(); }

private:
    size_t cap_;
    std::deque<std::pair<uint64_t, Program>> variants_;  // stable addresses
};

// nusoport NWIIU_SO_GATHER: fill the uniform image words the program's gathers read.
// The image is the renderer's VsRegs layout: c[256] (1024 words), then ref_words of
// uniform-block refs, then each fetch block as fv vectors. read(K, span) copies the
// guest words of fetch-block slot K into span (as many as the block holds, rest left
// as they are) and returns false when it can not. False = do not run the job: a gather
// whose base does not match that layout, does not fit uni / image_words, or a failed
// read (run() would otherwise read zeros the GPU path never sees).
template <class Read>
bool fill_gathers(const Program& p, size_t ref_words, uint32_t fv, size_t image_words, std::vector<uint32_t>& uni,
                  Read&& read) {
    uint64_t done = 0;  // fetch-block slots already filled (latte_shader allows 3)
    for (const auto& ins : p.code) {
        if (ins.op != Op::Gather) continue;  // only gathers that survived dead-code removal
        if (ins.b.index >= p.gathers.size()) return false;
        const GatherSpec& g = p.gathers[ins.b.index];
        if (g.block >= 64) return false;
        if ((done >> g.block) & 1u) continue;
        const size_t want = 1024u + ref_words + size_t{g.block} * fv * 4u;
        const size_t end = size_t{g.base} + size_t{fv} * 4u;
        if (g.base != want || g.vectors != fv || end > image_words || end > uni.size()) return false;
        if (!read(g.block, std::span<uint32_t>(uni.data() + g.base, size_t{fv} * 4u))) return false;
        done |= uint64_t{1} << g.block;
    }
    return true;
}

// Vertex (column) instructions per 64-vertex chunk (stat).
inline uint32_t vertex_ops(const Program& p) { return static_cast<uint32_t>(p.code.size()); }

// Whether every dword of buffer b's record is written by the program (else the
// caller keeps the target's old words, like hardware with a component mask).
inline bool covers(const Program& p, uint32_t b, uint32_t stride_words) {
    return b < 4 && p.written[b] == stride_words && p.record_words[b] == stride_words;
}

// Units in the last place between two float bit patterns (sign-magnitude order).
inline uint32_t ulp_distance(uint32_t a, uint32_t b) {
    const auto key = [](uint32_t v) -> int64_t {
        return (v & 0x80000000u) ? -static_cast<int64_t>(v & 0x7FFFFFFFu) : static_cast<int64_t>(v);
    };
    const int64_t d = key(a) - key(b);
    const int64_t m = d < 0 ? -d : d;
    return m > 0xFFFFFFFFll ? 0xFFFFFFFFu : static_cast<uint32_t>(m);
}

}  // namespace nwii::runtime::socpu
