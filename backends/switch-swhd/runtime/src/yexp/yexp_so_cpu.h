// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
//
// Stream-out (transform feedback) on the CPU: YEXP_SO_CPU.
//
// A draw with VGT_STRMOUT_EN runs its vertex shader for every vertex and writes the MEM_STREAM records to the
// stream-out buffers in guest memory; later draws read them as vertex data (Yoshi: the yarn / wool strands). The
// renderers here have no stream-out, so these draws used to be skipped (gx2_core.cpp yexp_skip_draw) and the strands
// came out stale or empty. This file decodes the Latte vertex program itself (no GLSL), accepts only straight-line
// programs built from the instructions listed in so_compile's table and runs them structure-of-arrays over chunks of
// vertices. Anything else is refused at compile time with a reason; a refused kernel keeps the old behaviour (draw
// skipped, counted). Never guesses.
//
// Semantics followed (field layouts as Cemu's LatteDecompiler parser reads them):
// - ALU groups: every instruction of a group reads its sources before any of them writes; PV.xyzw / PS are the
//   previous group's unit results (written even when the GPR write is masked off).
// - MUL / DOT4 / MULADD are the legacy multiply: 0 * anything = 0 (Latte "zero wins"); *_IEEE are plain IEEE.
// - Inputs come from the fetch shader's attributes (SQ_VTX_SEMANTIC table: semantic -> R(slot + 1)); R0 = (vertex id,
//   0, 0, instance id) as integers; every other GPR starts at 0.
// - Uniform blocks (kcache and VFETCH from buffer 128 + n) are read as stored in guest memory (the game writes them
//   already in the GPU's little-endian order); attribute data follows the fetch shader's endian swap. A VFETCH index
//   outside its block is clamped to the block (NativeU's rule); a kcache vector or attribute outside reads 0.
// - Stream-out records are written little-endian (GPU order) at base + offset + vertex * stride, as many vertices as
//   fit in the buffer; the offset advances by the bytes written.
// Pure logic: guest memory is a base pointer + a readability callback, so the host tests run it on fake memory.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace yexp_so {

// YEXP_SO_CPU: 0 off (draws skipped as before), 1 on, 2 on + one log line per new kernel / refusal reason
int parse_mode(const char* v);

// one fetch-shader attribute (LatteParsedFetchShaderAttribute, the fields that matter here)
struct Attr {
    uint8_t buffer = 0;       // 0..15 (>= 16: an invalid buffer, inputs read as 0 then ds applied)
    uint8_t semantic = 0;
    uint8_t format = 0;       // Latte::E_HWFMT
    uint8_t nfa = 0;          // 0 norm, 1 int, 2 scaled
    uint8_t isSigned = 0;
    uint8_t endian = 0;       // 0 none, 1 8in16, 2 8in32
    uint8_t ds[4] = {0, 1, 2, 3};
    uint8_t perInstance = 0;  // fetch type INSTANCE_DATA
    uint32_t divisor = 1;
    uint32_t offset = 0;
};

// register numbers used (absolute, as RegDefines.h; the register file is indexed by them)
enum : uint32_t {
    kRegStrmoutEn = 0xA2AC,
    kRegStrmoutSize0 = 0xA2B4,    // + 4 * i, dwords
    kRegStrmoutStride0 = 0xA2B5,  // + 4 * i, dwords
    kRegStrmoutBase0 = 0xA2B6,    // + 4 * i, address >> 8
    kRegStrmoutOffset0 = 0xA2B7,  // + 4 * i, bytes (as GX2SetStreamOutContext writes it here)
    kRegVtxSemantic0 = 0xA0E0,    // SQ_VTX_SEMANTIC_0 .. _31
    kRegVtxSemanticClear = 0xA238,
    kRegVsAluConst0 = 0xC400,        // SQ_ALU_CONSTANT0_0 + 0x400: VS uniform registers (+ 4 * n + c), draw.cpp aluBase
    kRegVtxUniformBlock0 = 0xE7E0,   // mmSQ_VTX_UNIFORM_BLOCK_START (7 words per block: address, size - 1, ...)
    kRegVtxAttribBlock0 = 0xE8C0,    // mmSQ_VTX_ATTRIBUTE_BLOCK_START (7 words per buffer: address, size - 1, stride << 11)
    kRegPaClClipCntl = 0xA204,       // bit 22 DX_RASTERIZATION_KILL
};

struct Kernel;  // compiled program (opaque)
struct KernelDeleter { void operator()(Kernel*) const; };
using KernelPtr = std::unique_ptr<Kernel, KernelDeleter>;

// Decodes and checks a Latte vertex program (little-endian words as in guest memory). Null + why on refusal.
KernelPtr compile(const uint8_t* program, uint32_t bytes, std::string* why);
// the stream-out buffers the kernel writes (bit i = buffer i) and how many instructions it has (for logs)
uint32_t write_mask(const Kernel& k);
uint32_t instruction_count(const Kernel& k);

struct Memory {
    uint8_t* base = nullptr;  // guest address a is base + a
    bool (*readable)(uint32_t addr, uint32_t size) = nullptr;  // and writable for the stream-out ranges
};

struct Draw {
    uint32_t count = 0;       // vertices per instance
    uint32_t instances = 1;
    uint32_t baseVertex = 0;  // vertex id of the first vertex (R0.x, attribute index)
};

struct Result {
    uint32_t vertices = 0;          // vertices run (count * instances)
    uint32_t written[4] = {};       // vertices written per buffer (bounded by the buffer's room)
    uint32_t bytes[4] = {};         // bytes written per buffer (the offset advance)
    uint32_t addr[4] = {};          // first byte written per buffer
    uint32_t oobFetches = 0;        // attribute or uniform fetches outside their buffer (read as 0)
    uint32_t verifyDiffs = 0;       // kVerify: output words (or result fields) where kFast and kReference differ
    uint8_t whole = 0;              // (base/p7) the whole-program kernel ran it (YEXP_SO_WHOLE); 2: it was asked but
                                    // the draw did not fit (a uniform block not wholly readable): the engine ran it
};

// Which engine runs a kernel (YEXP_SO_FAST, read by the glue):
// - kReference: the first interpreter (per-lane operand decode); kept as the oracle.
// - kFast: the same semantics with every operand resolved to a lane row once per kernel (registers, PV / PS, and
//   per-draw constants broadcast into rows), so each instruction is one branch-free loop over the chunk that the
//   compiler vectorises; attribute and uniform-block reads skip the per-lane range checks when the whole range was
//   checked once. Bit-identical to kReference (the unit tests run every case on both; tools/swhdbase/bench_so_cpu.cpp
//   diffs them on real programs).
// - kVerify: runs kFast, keeps its output aside, runs kReference over the same input and counts the words that
//   differ (Result::verifyDiffs); the reference's output is the one left in memory.
enum class Engine : uint8_t { kReference = 0, kFast = 1, kVerify = 2 };
// YEXP_SO_FAST: unset / "1" kFast, "0" kReference, "2" or "verify" kVerify
Engine parse_engine(const char* v);

// Runs kernel k for draw d. regs is the live register file (kNumRegs words): read for state, and the stream-out
// offsets of the buffers written are advanced in it. attrs = the fetch shader's attributes. False + why: nothing
// was written (e.g. a buffer or uniform block address that guest memory cannot hold).
bool run(const Kernel& k, uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem, const Draw& d,
         Result* out, std::string* why, Engine engine = Engine::kFast);

// Splitting one draw between threads (the glue's helper core): run_part runs vertices [lo, hi) with the fast engine,
// reads regs only and writes only those vertices' records, so disjoint ranges can run at the same time; the
// fields of Result are those of the whole draw except oobFetches (this range's; sum them). False: nothing written
// (refused, or "attribute format": use run(), which hands such a draw to the reference). After every part: finish()
// advances the stream-out offsets once (as run does).
uint64_t vertex_total(const Draw& d);
bool run_part(const Kernel& k, const uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem,
              const Draw& d, uint64_t lo, uint64_t hi, Result* out, std::string* why);
void finish(const Kernel& k, uint32_t* regs, const Result& r);
// Whether the draw's vertices are independent, so ranges may run in any order / at once: no stream-out range overlaps
// another, an attribute buffer or a uniform block the kernel reads (else a later range would read what an earlier one
// wrote, or kcache constants re-read per range would differ). The Splitter runs other draws whole.
bool split_safe(const Kernel& k, const uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Draw& d);

// ---- compiled-ahead kernels (YEXP_SO_AOT)
// tools/swhdbase/gen_so_aot.cpp turns a list of programs into C++ (emit_aot_file): for every run of consecutive ALU
// groups (a "segment") one function that keeps the registers in locals over the 32 lanes of a chunk (no
// per-instruction dispatch, every PV / PS a named value, no row traffic inside the run). The kInputs / VFETCH /
// MEM_STREAM steps stay the fast engine's code and meet the segments in the plan's rows: a segment loads the register
// rows it reads before writing and stores the rows a later step reads. Same operations in the same order as the
// reference (one rounding each, -ffp-contract=off; float constants are loaded from their rows, never literals the C
// compiler could fold). The generated file is game-derived: it lives in a gitignored folder (local/so_aot) and is
// built in when present (CMakeLists.txt); otherwise yexp_so_aot_stub.cpp links an empty table.
using AotSegment = void (*)(uint32_t* rows);
// (base/p7) whole-program kernels (YEXP_SO_WHOLE): one generated function per program runs one chunk of kLanes vertices
// after the engine's inputs step: every uniform-block fetch, ALU group and stream store of the program with the values
// in locals (no row traffic between the steps), 4 lanes at a time. The engine fills this per draw / chunk.
struct WholeCtx {
    uint32_t* rows = nullptr;           // the plan's rows: inputs (this chunk), cleared rows, constants (broadcast)
    const uint8_t* fetchBase[16] = {};  // per fetch step (k.fetches order): the block's first byte (host pointer)
    uint32_t fetchLast[16] = {};        // its last vector index (indices are clamped to [0, last])
    uint8_t* streamDst[4] = {};         // per buffer: the chunk's first record (null: nothing to write in this chunk)
    uint32_t streamStride[4] = {};      // bytes
    uint32_t streamRoom[4] = {};        // records of this chunk that fit (lanes [0, room) are written)
    uint32_t n = 0;                     // lanes of this chunk that are vertices (fetches past them are not counted)
    uint32_t oob = 0;                   // (out, added to) clamped fetch indices of lanes < n
};
using AotWhole = void (*)(WholeCtx& c);
struct AotKernel {
    uint64_t hash;              // kernel_hash of the program it was generated from
    uint32_t lanes, rows, constBase, consts, segments;  // the plan's shape, checked when attached
    const AotSegment* seg;      // [segments]
    AotWhole whole;             // (base/p7) null: not generated (the program's CALL_FS is not its first step, or more
                                // than 16 fetches)
};
static_assert(sizeof(void*) != 8 || sizeof(AotKernel) == 0x30, "tools/swhdbase/so_aot_count.py counts 0x30-byte entries");
const AotKernel* aot_table(size_t* count);  // this build's table (generated file or the empty stub)
// a hash of the decoded program (steps, instructions, operands, constants, register slots), independent of the
// program's padding; generated kernels are keyed by it
uint64_t kernel_hash(const Kernel& k);
// uses the table's kernel for k from now on (run / run_part, every engine but kReference): false when the table has
// none for it or its shape differs from k's plan. table null: aot_table().
bool attach_aot(Kernel& k, const AotKernel* table = nullptr, size_t count = 0);
bool has_aot(const Kernel& k);
// (base/p7) YEXP_SO_WHOLE: 0 / unset off, 1 on (needs YEXP_SO_AOT: the whole kernels are in the same table), 2 on and
// every draw verified against the reference (the glue then runs kVerify)
int parse_whole(const char* v);
// from now on the fast engine runs k's draws with its whole-program kernel when it has one (attach_aot) and the draw
// fits (every uniform block it fetches from readable whole); false when k has none
bool set_whole(Kernel& k, bool on);
bool has_whole(const Kernel& k);
// YEXP_SO_AOT: 0 / unset off, 1 on, 2 on and every draw verified against the reference (the glue then runs kVerify)
int parse_aot(const char* v);
// generator: one C++ file (includes yexp_so_aot_rt.h) with the segments of every kernel given (duplicates by hash
// once) and its aot_table(). A kernel that cannot be generated is left out and named in *skipped.
std::string emit_aot_file(const std::vector<const Kernel*>& kernels, std::string* skipped = nullptr);

// ---- output reuse (yexp_so_reuse.h): what a draw's records depend on besides the kernel
struct Range {
    uint32_t addr = 0, size = 0;
    bool operator==(const Range& o) const { return addr == o.addr && size == o.size; }
};
struct Deps {
    std::vector<uint32_t> sig;  // the register words, attribute descriptions and draw fields the run reads
    std::vector<Range> in;      // guest bytes it can read: attribute element ranges, whole uniform blocks it reads
    std::vector<Range> out;     // bytes it writes: base + offset .. + room * stride per enabled buffer
};
// False: the draw cannot be described that way (a range guest memory does not hold or larger than maxRange, an
// output range overlapping an input or another output); such a draw is always run.
bool draw_deps(const Kernel& k, const uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem,
               const Draw& d, Deps* out, uint32_t maxRange = 4u << 20);

// 64-bit FNV-1a over bytes (kernel cache keys)
uint64_t fnv(const void* data, size_t bytes, uint64_t h = 0xcbf29ce484222325ull);

// Test helpers: Latte attribute decode of one element (4 components as bits), exposed for the unit tests.
bool decode_attr(const Attr& a, const uint8_t* p, uint32_t out[4]);

}  // namespace yexp_so

// the GX2 front end's entry points (yexp_so_glue.cpp; global namespace)
bool yexp_so_cpu_on();  // YEXP_SO_CPU set
bool yexp_so_cpu_draw(uint32_t* regs, uint32_t count, uint32_t instances, uint32_t baseVertex, bool indexed);
// (base/p8) a guest GX2Invalidate (render thread, command order); a save state loaded (any thread); the exit's table
void yexp_so_cpu_invalidate(uint32_t flags, uint32_t addr, uint32_t size);
void yexp_so_cpu_state_load();
void yexp_so_cpu_report();
