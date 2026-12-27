// nxshpack: alternative DKSH builds of the same SPIR-V (host tool only). The DKSH keeps the name of the INPUT
// module's hash, so the console loads a variant pack without any key change (NWIIU_NX_PAK=<file>).
#pragma once

#include "dk_glsl.h"
#include "shader_preds.h"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace nwii::nx {

struct VariantOptions {
    bool opt = false;      // --opt: SPIRV-Tools unroll hint + performance passes
    bool fastmul = false;  // --fastmul: latte_mul0() becomes one OpFMul (0 * Inf / NaN differ from the Latte)
    bool early_z = false;  // --early-z=measure: early_fragment_tests on one-discard shaders (measurement only)
    // --mulz (nxuamzw): exact Latte multiply at one instruction. latte_mul0() keeps its body; uam (our fork,
    // `-z latte`) turns the inlined helper into FMUL/FFMA.FMZ (0 * anything = 0). Wins over --fastmul.
    bool mulz = false;
    // --tex-gate (nxpredgate): texture fetches move into the uniform-masked block that reads them
    // (shader_preds.h). Runs first, on the plain GLSL; with any SPIR-V option after it the gated text goes back
    // to SPIR-V through the frontend.
    bool tex_gate = false;
    // --pred-table (nxpredgate): fill VariantResult::preds from the plain GLSL. No variant build of its own.
    bool pred_table = false;
    // --alpha-fold (nxalphafold): ALSO write <name>.af.frag.dksh, the shader with its alpha-test block folded away
    // (build_alpha_fold). Never changes the plain DKSH; not part of any() for that reason.
    bool alpha_fold = false;
    // nxhwalpha: remove the translator's alpha-test block (`if (at.x > 0.5) { ... discard; }`) from fragment shaders
    // and run the --opt passes. --alpha-strip=measure: no record, so the console runs the pack without any alpha
    // test (cut-outs are not cut: measurement only). --alpha-hw: the tool also writes alpha_hw.tsv (packed as
    // meta/alpha_hw) so NWIIU_NX_HW_ALPHA moves the test to the GPU's fixed-function alpha test.
    bool alpha_strip = false;
    bool alpha_hw = false;
    // --pred-variants (item 1): non-empty = build the variant with these predicate values (shader_preds.h
    // apply_pred_values), after --tex-gate, before the SPIR-V options.
    std::string pred_bits;
    // --litmul (nxrswview): a latte_mul0() call with a literal, finite, non-zero operand is a plain multiply (only
    // the sign of a zero result can differ). Other calls keep the helper; works with --mulz.
    bool litmul = false;
    // --rsw-fold (nxrswview): latte_rsw() returns its texel; the runtime swizzles the image view instead
    // (runtime/rsw_view.h). The pack must carry meta/rsw_fold.
    bool rsw_fold = false;
    // --mask-merge (nxmaskmerge, mask_merge.h): after --opt, selections on the same mask in the optimised text are
    // merged, then the text goes back through the frontend and the optimiser. Kept only when it compiles and has
    // fewer instructions than the unmerged variant; otherwise the unmerged variant stays (mm_fallback / mm_note).
    // Needs opt; changes no name. Also applied to the .af variant when the caller passes a frontend.
    bool mask_merge = false;
    bool any() const {
        return opt || fastmul || early_z || mulz || tex_gate || alpha_strip || alpha_hw || !pred_bits.empty() || litmul || rsw_fold;
    }
};

// Replace the body of every function named latte_mul0(...) with a * b. Returns how many were replaced; the module
// is untouched when 0.
unsigned replace_mul0(std::vector<uint32_t>& spirv);
// --litmul: returns how many calls became OpFMul; the module is untouched when 0.
unsigned replace_literal_mul0(std::vector<uint32_t>& spirv);
// --rsw-fold: replace the body of latte_rsw(...) with "return the texel". Returns how many functions.
unsigned replace_rsw(std::vector<uint32_t>& spirv);
// Number of functions named latte_mul0(...) (0 for a malformed module).
unsigned count_mul0(const std::vector<uint32_t>& spirv);
// Fragment GLSL with exactly one `discard` and no gl_FragDepth gets early_fragment_tests. False = untouched.
bool force_early_z(std::string& glsl);

struct Built {
    bool ok = false;
    std::vector<uint8_t> dksh;
    std::string error;
    unsigned mulz_hits = 0;  // latte_mul0 sites uam turned into FMZ multiplies (uam prints them)
};
// GLSL of one stage -> DKSH (uam in the tool, a fake in tests). mul_zero_wins = pass `-z latte` to uam.
using Compiler = std::function<Built(const std::string& glsl, DkGlslStage stage, bool mul_zero_wins)>;
using Optimizer = std::function<std::vector<uint32_t>(const std::vector<uint32_t>&)>;
// deko3d GLSL of a fragment stage -> SPIR-V (empty on failure). The tool passes glsl_to_spirv_fragment.
using Frontend = std::function<std::vector<uint32_t>(const std::string& glsl)>;
// shaderc, Vulkan 1.0 rules (the runtime's own compile options): the spirv-cross text of a translated fragment
// shader compiles back. Empty on failure.
std::vector<uint32_t> glsl_to_spirv_fragment(const std::string& glsl);

struct VariantResult {
    DkGlslStage stage{DkGlslStage::unknown};
    bool glsl_ok = false;
    bool ok = false;           // dksh holds a shader (variant, or the plain build after a fallback)
    std::string glsl;          // the GLSL the dksh was built from
    std::vector<uint8_t> dksh;
    std::vector<uint8_t> base; // plain build (same as dksh without options)
    unsigned mul0 = 0;         // replaced helpers (--fastmul) / helpers left for uam (--mulz)
    bool mulz = false;         // the dksh was built with uam -z latte
    unsigned mulz_hits = 0;    // call sites uam matched
    bool early_z = false;
    unsigned alpha_matches = 0;  // --alpha-strip / --alpha-hw: alpha branches found (removed only when exactly 1)
    bool alpha_removed = false;  // dksh was built from the module without the alpha block
    int32_t alpha_at = -1;       // byte offset of `at` in the fragment uniform block (-1 = none)
    bool native_kill = false;    // the module still has a discard of its own after the removal
    unsigned litmul = 0;       // calls turned into a plain multiply (--litmul)
    unsigned rsw = 0;          // latte_rsw bodies folded (--rsw-fold)
    std::string note;          // why a fallback happened / error
    bool fallback = false;
    unsigned gate_sites = 0;   // --tex-gate: fetches followed by an `if (execActive)` block
    unsigned gated = 0;        // --tex-gate: fetches moved into it
    PredScan preds;            // --pred-table: uniform-only predicates of the plain GLSL
    unsigned merged_ifs = 0;   // --mask-merge: selection pairs merged in the kept build (0 = unmerged kept)
    unsigned mm_moved = 0;     // --mask-merge: statements moved out of the way
    uint32_t mm_insns_before = 0;  // --mask-merge: instructions of the unmerged variant (0 = no attempt)
    bool mm_fallback = false;  // --mask-merge: the merged text failed (frontend / optimiser / spirv-cross / uam)
    std::string mm_note;       // --mask-merge: why the unmerged variant was kept
};

// nxalphafold (shared with nxhwalpha): the translator's alpha-test block is `if (at.x > 0.5) { ... discard; }`
// (latte_alpha_test_glsl(), `at` = member of the pixel uniform block). fold_alpha_branch finds the conditional
// branches whose condition is `<at>.x > 0.5` (traced through OpMemberName "at", the access chain / load / extract
// and the 0.5 constant) and, only when there is exactly one, sets that condition to false. Returns the number of
// matches (module untouched unless it is 1).
unsigned fold_alpha_branch(std::vector<uint32_t>& spirv);
// OpKill / OpTerminateInvocation / OpDemoteToHelperInvocation anywhere in the module.
bool has_native_discard(std::span<const uint32_t> spirv);
// A FragDepth built-in decoration (the shader writes depth: early tests would change the result).
bool writes_frag_depth(std::span<const uint32_t> spirv);
// nxhwalpha: byte offset (OpMemberDecorate Offset) of the block member named "at"; -1 when absent or ambiguous.
int32_t alpha_at_offset(std::span<const uint32_t> spirv);
// Fragment GLSL with NO `discard` and no gl_FragDepth gets early_fragment_tests. False = untouched.
bool force_early_z_no_discard(std::string& glsl);
// Name of the alpha-folded variant of <key>.<stage>: "<key>.af.<stage>" (the console shim opens
// <hash>.af.frag.dksh, hash = the unchanged SPIR-V's name).
std::string alpha_fold_name(const std::string& key, const std::string& stage);

struct AlphaFoldResult {
    bool made = false;          // dksh holds the alpha-off variant
    unsigned matches = 0;       // alpha branches found (variant only for exactly 1)
    std::string why;            // no variant: reason
    std::string glsl;
    std::vector<uint8_t> dksh;
    unsigned merged_ifs = 0;    // --mask-merge
    std::string mm_note;
};
// Alpha-off variant: fold the one alpha branch, (fastmul as in `options`), optimise (dead-branch removal), then
// require no native discard and no depth output, add early_fragment_tests, compile. Anything else = no variant.
// --mask-merge with a frontend: the variant text is merged too (result fields merged_ifs / mm_note).
AlphaFoldResult build_alpha_fold(std::span<const uint32_t> spirv, const VariantOptions& options,
                                 const Optimizer& optimize, const Compiler& compile, const Frontend& frontend = {});

VariantResult build_variant(std::span<const uint32_t> spirv, const VariantOptions& options,
                            const Optimizer& optimize, const Compiler& compile, const Frontend& frontend = {});

}  // namespace nwii::nx
