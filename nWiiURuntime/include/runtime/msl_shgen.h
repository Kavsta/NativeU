#pragma once

// macshgen (2026-12-26): generic MSL text passes for the Metal path (any Wii U title), each behind its own word,
// default off. They act on the MSL that SPIRV-Cross produced, after metal_text_passes, so the MSL cache is
// untouched. Validated per shader on real captured draws (tools/shcap: shcap capture + shreplay byte compare and
// GPU timing); a pass only runs on the shaders of its verified list unless the word says "all".
//
//   NWIIU_MSL_FRAG_PLAIN=1|all  fragment stage: the SPIRV-Cross invariant-math helpers (spvFMul / spvFAdd /
//                               spvFSub, [[clang::optnone]] fma wrappers emitted under NWIIU_POS_INVARIANT=1) become
//                               plain operators the compiler can inline: the same code NWIIU_POS_INVARIANT=2 gives
//                               the fragment stage, without touching the vertex stage or any cache key.
//                               1 = only shaders listed in NWIIU_MSL_FRAG_PLAIN_LIST (file of msl_source_hash
//                               values, one hex per line, or the comma-separated hashes themselves when the
//                               value has no '/' or '.'), all = every fragment shader.
//   Boot line `MSL-SHGEN: on plain= inline= plain_list= inline_list=`, one `MSL-SHGEN: applied=<pass> hash=` per
//   shader the pass changed (feature-presence check for reviews).
//   NWIIU_MSL_FRAG_INLINE=1|all same helpers keep their fma() bodies but lose [[clang::optnone]] (inlinable, same
//                               single-rounding operations). List: NWIIU_MSL_FRAG_INLINE_LIST.
//   NWIIU_MSL_VERT_INLINE=1     (macvtx) the same inline text pass on the VERTEX stage (also the statically
//                               specialized VS), listed shaders only: NWIIU_MSL_VERT_INLINE_LIST (msl_source_hash of
//                               the vertex text as it stands after the vertex text passes). "all" is refused and
//                               treated as 1 (only the list): the vertex stage feeds positions, so only shaders
//                               whose every covered captured draw was bit-exact (colour + depth, shreplay v:inline)
//                               may be listed. Boot line `MSL-SHGEN-VERT: on list=`, per shader
//                               `MSL-SHGEN-VERT: applied=inline hash= n=`.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace nwii::runtime::msl::shgen {

// True when the text carries a SPIRV-Cross invariant-math helper.
bool has_invariant_helpers(std::string_view msl);
// Helpers keep fma() but drop [[clang::optnone]]. Returns the input unchanged when there is none.
std::string inline_invariant_helpers(std::string msl);
// spvFMul -> l * r, spvFAdd -> l + r, spvFSub -> l - r; every helper drops [[clang::optnone]]
// (the matrix helpers keep their fma loops).
std::string plain_invariant_helpers(std::string msl);
// Removes the Latte alpha-test block (`if (<regs>.at.x > 0.5) { ... discard_fragment(); ... }`, the form
// latte_alpha_test_glsl emits and SPIRV-Cross keeps). nullopt when no such block is found. Only exact for a draw
// whose `at.x` uniform is <= 0.5 (the block is then skipped), which alpha_test_inactive checks.
std::optional<std::string> remove_alpha_test_block(std::string_view msl);
// Byte offset of `at` in the fragment register struct named by the alpha-test block (parsed from the MSL struct:
// float4 arrays/scalars before it); nullopt if the layout is not understood.
std::optional<size_t> alpha_test_uniform_offset(std::string_view msl);
// at.x of the uniform image <= 0.5 (alpha test off for this draw). False when the offset is unknown or out of range.
bool alpha_test_inactive(std::string_view msl, const void* uniform, size_t size);

// Word modes: 0 off, 1 listed shaders only, 2 all.
int parse_mode(const char* value);
std::unordered_set<uint64_t> load_hash_list(const char* path);
// The runtime pass for a fragment MSL text (after metal_text_passes, before the cold salt): applies the words that
// are on for `hash` (msl_source_hash of the text before this pass). `applied` (optional) receives a short tag.
std::string fragment_passes(std::string msl, uint64_t hash, int plain_mode,
                            const std::unordered_set<uint64_t>& plain_list, int inline_mode,
                            const std::unordered_set<uint64_t>& inline_list, const char** applied = nullptr);
// Vertex stage: word mode (0 off, 1 listed only; "all"/2 is clamped to 1) and the pass for one vertex MSL text.
int vertex_mode(const char* value);
std::string vertex_passes(std::string msl, uint64_t hash, int mode, const std::unordered_set<uint64_t>& list,
                          const char** applied = nullptr);
// vertex_passes with the process words (NWIIU_MSL_VERT_INLINE[_LIST]).
std::string vertex_passes_env(std::string msl, uint64_t hash);
// fragment_passes with the process words (NWIIU_MSL_FRAG_PLAIN[_LIST], NWIIU_MSL_FRAG_INLINE[_LIST]).
std::string fragment_passes_env(std::string msl, uint64_t hash);

}  // namespace nwii::runtime::msl::shgen
