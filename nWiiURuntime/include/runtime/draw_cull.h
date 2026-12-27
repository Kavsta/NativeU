#pragma once
// nxcull NWIIU_NX_DRAW_CULL=profile|verify|1 (default off): exact drop of draws whose triangles
// are provably outside the clip volume.
//
// Per vertex shader (once per translation): the statements that feed gl_Position are compiled
// with the socpu front end (latte_shader translate_position_slice + socpu::compile with
// poison_dead), and the slice is PROVEN affine in the components of ONE vertex input: adds,
// negations and products with per-draw values (uniforms, constants and the scalar code over
// them) only. Any product of two inputs, select, abs, integer op, vertex id or a second input
// rejects the shader (no verdict, the draw is kept).
//
// Per draw: the uniform words the slice reads give the exact affine map x, y, w = A p + c (and a
// magnitude form |A| |p| + |c| that bounds float rounding on the GPU, any evaluation order, FMA
// or not). The object-space box of the input over the drawn vertices (the decoded stream the GPU
// reads) then bounds every clip-space plane function w - x, w + x, w - y, w + y. A draw is dropped
// only when one of them is below -margin over the whole box, margin = max(2^-10, 8 gamma_N) * M +
// 2^-20 (M = the magnitude form over the box, gamma_N the float error factor of N rounded ops). A
// plane function is affine in p, so its maximum over the box is exact, for any sign of w; all
// vertices strictly outside one clip plane put the triangle (a convex combination) outside it.
// Depth planes are not used (depth clamp).
//
// Modes: profile = counters only, nothing dropped; verify = nothing dropped, every would-drop
// draw's vertices are run through the slice in float exactly as the kernel text says and must
// all be strictly outside the tagged plane (cullbad otherwise); 1 = the draw's GPU call is skipped
// (the renderer keeps all target bookkeeping; draws carrying a depth/stencil clear or inside an
// open guest query are never dropped).
// No game content: the proof is per shader, generic.
#include "runtime/so_cpu.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace nwii::runtime::drawcull {

enum class Mode : uint8_t { off, profile, verify, on };

inline Mode parse_mode(const char* v) {
    if (v == nullptr) return Mode::off;
    const std::string_view s(v);
    if (s == "profile") return Mode::profile;
    if (s == "verify") return Mode::verify;
    if (s == "1" || s == "on") return Mode::on;
    return Mode::off;
}
inline const char* mode_name(Mode m) {
    switch (m) {
    case Mode::profile: return "profile";
    case Mode::verify: return "verify";
    case Mode::on: return "1";
    default: return "off";
    }
}

// Why a shader or a draw has no verdict (counted per swap window).
enum Why : uint8_t {
    kOk,
    kTranslate,  // translate_position_slice threw
    kParse,      // socpu front end rejected a needed line (or poison reached the position)
    kNoPos,      // no x/y/w store (no POS0 export)
    kTwoInputs,
    kProduct,    // product of two input-dependent values
    kVid,        // vertex / instance id
    kSelect,
    kAbs,
    kIntOp,
    kUniforms,   // uniform image shorter than the slice reads / read failed
    kNonFinite,  // a coefficient, magnitude or bound is inf / NaN
    kAmbiguous,  // a select condition within float error of 0 / integer op on a rounded value
    kNoStream,   // the input's decoded stream is not on the CPU (GPU gather) or too short
    kNoKey,      // translation without a content key
    kWhyCount
};
inline const char* why_name(uint32_t w) {
    static const char* const names[kWhyCount] = {"ok",      "translate", "parse",    "nopos",
                                                 "two_inputs", "product", "vid",      "select",
                                                 "abs",     "intop",     "uniforms", "nonfinite",
                                                 "ambiguous", "nostream", "nokey"};
    return w < kWhyCount ? names[w] : "?";
}

// A proven position slice: program stores buffer 0 words 0, 1, 2 = x, y, w.
struct Slice {
    Why why{kOk};
    std::string detail;     // the front end's error for kParse
    socpu::Program program;
    int slot{-1};           // the one input slot read; -1 = position constant per draw
    uint32_t comps{};       // bit c: component c of that slot is read
    uint32_t ops{};         // rounded operations (scalar + vertex code), for gamma_N
    bool ok() const { return why == kOk; }
};

// Classifies a compiled position program (socpu::compile output of translate_position_slice).
Slice prove(socpu::Program program);
// Text -> Slice (compile with poison_dead, then prove).
Slice prove_text(std::string_view glsl);

// c[0] + sum c[1 + i] p_i; m: the magnitude form (non-negative), bounding the computation's
// intermediate magnitudes the same way.
struct Aff {
    double c[5]{};
    double m[5]{};
};
struct Map {
    Aff x, y, w;
    uint32_t ops{};
};
// The affine map of a proven slice under one uniform image (the gpu_uniforms layout). False = no
// verdict (why set): image too short, non-finite value, ambiguous select / integer op.
bool reconstruct(const Slice& s, const uint32_t* uniforms, size_t words, Map& out, Why* why = nullptr);

struct Box {
    float lo[4]{};
    float hi[4]{};
    uint32_t comps{};  // bit c: lo/hi[c] valid
};
// Float error factor gamma_n = n u / (1 - n u), u = 2^-24.
double gamma(uint32_t n);
// The margin the test uses for a plane with magnitude bound `mag` over the box.
double margin(double mag, uint32_t ops);
// 0..3 = the plane (w-x, w+x, w-y, w+y) every point of the box is below -margin of; -1 = none.
// `slack` (tests only) scales the margin: 0 = no margin (negative control).
int test_box(const Map& map, const Box& box, double slack = 1.0);
// Plane value of one clip-space point (the order test_box numbers them).
inline float plane_value(int plane, float x, float y, float w) {
    switch (plane) {
    case 0: return w - x;
    case 1: return w + x;
    case 2: return w - y;
    default: return w + y;
    }
}

// Object-space bounds of the `comps` components of a decoded float stream (pitch bytes per
// vertex): every vertex (idx empty) or the listed vertices. False = a value is inf / NaN, a
// component past the pitch, an index past the stream, or no vertex.
bool bounds(std::span<const uint8_t> data, uint32_t pitch, uint32_t comps, std::span<const uint32_t> idx,
            Box& out);

// verify: the slice in float (socpu::run, exactly the kernel text) over the stream's vertices
// (all, or the listed ones); returns how many are NOT strictly outside `plane` (0 = proof held).
// UINT64_MAX = the program could not run on this data.
uint64_t verify_outside(const Slice& s, const uint32_t* uniforms, size_t words, std::span<const uint8_t> data,
                        uint32_t pitch, int plane, std::span<const uint32_t> idx);

// Counters for one swap window (render thread).
struct Stats {
    uint64_t draws{};      // draws seen at the GPU call
    uint64_t eligible{};   // plain triangle draws (1 instance, no stream-out)
    uint64_t proven{};     // eligible draws whose vertex shader passed the proof
    uint64_t bounded{};    // ... and whose bounds + map were found
    uint64_t would{};      // ... and the test drops
    uint64_t dropped{};    // mode 1: GPU calls skipped
    uint64_t kept_clear{}, kept_query{};  // would-drop draws kept (pass clear / open query)
    uint64_t slice_ns{};   // render-thread time in this module (translate + compile on misses too)
    uint64_t slices{};     // shaders compiled this window
    uint64_t cullbad{};    // verify: draws whose vertices were not all outside
    uint64_t verified{};   // verify: draws checked
    uint64_t why[kWhyCount]{};
    // by target size (w << 16 | h): eligible / would; 8 slots, the rest in "other"
    struct Class { uint32_t key{}; uint64_t draws{}, would{}; };
    Class cls[8]{};
    uint64_t other_draws{}, other_would{};
    void note_class(uint32_t key, bool would);
};
std::string format_line(const Stats& s, Mode mode, uint64_t swap, double frames);

}  // namespace nwii::runtime::drawcull
