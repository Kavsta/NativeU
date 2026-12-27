#include "shader_variant.h"

#include "mask_merge.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <string_view>

namespace nwii::nx {
namespace {
// SPIR-V opcodes used here.
constexpr uint32_t kOpName = 5, kOpMemberName = 6, kOpTypePointer = 32, kOpFunction = 54, kOpFunctionParameter = 55,
                   kOpFunctionEnd = 56, kOpLoad = 61, kOpDecorate = 71, kOpFMul = 133, kOpLabel = 248,
                   kOpReturnValue = 254;

uint32_t op_of(uint32_t w) { return w & 0xFFFFu; }
uint32_t len_of(uint32_t w) { return w >> 16; }
uint32_t head(uint32_t op, uint32_t len) { return (len << 16) | op; }

bool well_formed(const std::vector<uint32_t>& m) {
    if (m.size() < 5 || m[0] != 0x07230203u) return false;
    for (size_t at = 5; at < m.size(); at += len_of(m[at]))
        if (len_of(m[at]) == 0 || len_of(m[at]) > m.size() - at) return false;
    return true;
}

size_t count_word(const std::string& s, const std::string& what) {
    size_t n = 0;
    for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n;
    return n;
}
}  // namespace

namespace {
// ids of the functions whose OpName starts with `prefix` (glslang: "name(signature").
std::set<uint32_t> named_ids(const std::vector<uint32_t>& spirv, std::string_view prefix) {
    std::set<uint32_t> helpers;
    for (size_t at = 5; at < spirv.size(); at += len_of(spirv[at])) {
        const uint32_t len = len_of(spirv[at]);
        if (op_of(spirv[at]) != kOpName || len <= 2) continue;
        const char* name = reinterpret_cast<const char*>(&spirv[at + 2]);
        if ((len - 2) * 4 >= prefix.size() && std::memcmp(name, prefix.data(), prefix.size()) == 0)
            helpers.insert(spirv[at + 1]);
    }
    return helpers;
}
std::set<uint32_t> mul0_ids(const std::vector<uint32_t>& spirv) { return named_ids(spirv, "latte_mul0("); }
}  // namespace

unsigned count_mul0(const std::vector<uint32_t>& spirv) {
    if (!well_formed(spirv)) return 0;
    const auto ids = mul0_ids(spirv);
    unsigned n = 0;
    for (size_t at = 5; at < spirv.size(); at += len_of(spirv[at]))
        if (op_of(spirv[at]) == kOpFunction && len_of(spirv[at]) == 5 && ids.count(spirv[at + 2])) ++n;
    return n;
}

unsigned replace_mul0(std::vector<uint32_t>& spirv) {
    if (!well_formed(spirv)) return 0;
    std::set<uint32_t> helpers;
    std::set<uint32_t> pointer_types;
    for (size_t at = 5; at < spirv.size(); at += len_of(spirv[at])) {
        const uint32_t op = op_of(spirv[at]), len = len_of(spirv[at]);
        if (op == kOpName && len > 2) {
            const char* name = reinterpret_cast<const char*>(&spirv[at + 2]);
            const size_t max = (len - 2) * 4;
            if (max >= 11 && std::memcmp(name, "latte_mul0(", 11) == 0) helpers.insert(spirv[at + 1]);
        } else if (op == kOpTypePointer && len == 4) {
            pointer_types.insert(spirv[at + 1]);
        }
    }
    if (helpers.empty()) return 0;

    std::vector<uint32_t> out(spirv.begin(), spirv.begin() + 5);
    uint32_t bound = spirv[3];
    std::set<uint32_t> removed;  // result ids of the old bodies that may carry names / decorations
    unsigned replaced = 0;
    for (size_t at = 5; at < spirv.size();) {
        const uint32_t len = len_of(spirv[at]);
        if (op_of(spirv[at]) != kOpFunction || len != 5 || !helpers.count(spirv[at + 2])) {
            out.insert(out.end(), spirv.begin() + at, spirv.begin() + at + len);
            at += len;
            continue;
        }
        const uint32_t float_type = spirv[at + 1];
        out.insert(out.end(), spirv.begin() + at, spirv.begin() + at + len);
        at += len;
        struct Param { uint32_t type, id; };
        std::vector<Param> params;
        while (at < spirv.size() && op_of(spirv[at]) == kOpFunctionParameter && len_of(spirv[at]) == 3) {
            params.push_back({spirv[at + 1], spirv[at + 2]});
            out.insert(out.end(), spirv.begin() + at, spirv.begin() + at + 3);
            at += 3;
        }
        if (params.size() != 2) return 0;
        uint32_t label = 0;
        while (at < spirv.size() && op_of(spirv[at]) != kOpFunctionEnd) {
            const uint32_t op = op_of(spirv[at]);
            if (op == kOpLabel && label == 0) label = spirv[at + 1];
            // result ids in this helper: OpLabel (word 1), everything with a result type (word 2)
            if (op == kOpLabel) removed.insert(spirv[at + 1]);
            else if (len_of(spirv[at]) >= 3 && op != 62 /*Store*/ && op != 247 && op != 249 && op != 250)
                removed.insert(spirv[at + 2]);
            at += len_of(spirv[at]);
        }
        if (at >= spirv.size() || label == 0) return 0;
        removed.erase(label);
        out.insert(out.end(), {head(kOpLabel, 2), label});
        uint32_t value[2];
        for (int i = 0; i < 2; ++i) {
            if (!pointer_types.count(params[i].type)) {
                value[i] = params[i].id;
                continue;
            }
            value[i] = bound++;
            out.insert(out.end(), {head(kOpLoad, 4), float_type, value[i], params[i].id});
        }
        const uint32_t product = bound++;
        out.insert(out.end(), {head(kOpFMul, 5), float_type, product, value[0], value[1]});
        out.insert(out.end(), {head(kOpReturnValue, 2), product});
        out.insert(out.end(), {head(kOpFunctionEnd, 1)});
        at += 1;
        ++replaced;
    }
    if (!replaced) return 0;
    out[3] = bound;
    // names / decorations of ids that no longer exist would make the module invalid
    std::vector<uint32_t> clean(out.begin(), out.begin() + 5);
    for (size_t at = 5; at < out.size(); at += len_of(out[at])) {
        const uint32_t op = op_of(out[at]);
        if ((op == kOpName || op == kOpMemberName || op == kOpDecorate) && len_of(out[at]) >= 2 &&
            removed.count(out[at + 1]))
            continue;
        clean.insert(clean.end(), out.begin() + at, out.begin() + at + len_of(out[at]));
    }
    spirv = std::move(clean);
    return replaced;
}

unsigned replace_literal_mul0(std::vector<uint32_t>& spirv) {
    constexpr uint32_t kOpExtInst = 12, kOpTypeFloat = 22, kOpConstant = 43, kOpFunctionCall = 57, kOpStore = 62,
                       kOpBitcast = 124, kOpFNegate = 127, kGlslFAbs = 4;
    if (!well_formed(spirv)) return 0;
    const auto helpers = mul0_ids(spirv);
    if (helpers.empty()) return 0;
    std::set<uint32_t> float32, pointer_types, pointers;
    std::map<uint32_t, uint32_t> constant;  // id -> 32 bits
    std::map<uint32_t, uint32_t> alias;     // bitcast / negate / abs result -> operand
    std::map<uint32_t, uint32_t> stored;    // pointer -> value last stored in this block
    auto literal = [&](uint32_t id) {
        if (const auto s = stored.find(id); s != stored.end()) id = s->second;
        else if (pointers.count(id)) return false;
        for (auto a = alias.find(id); a != alias.end(); a = alias.find(id)) id = a->second;
        const auto c = constant.find(id);
        if (c == constant.end()) return false;
        const uint32_t exponent = (c->second >> 23) & 0xFFu;
        return exponent != 0 && exponent != 0xFF;  // not zero, denormal (FMUL flushes it), Inf or NaN
    };
    std::vector<uint32_t> out(spirv.begin(), spirv.begin() + 5);
    uint32_t bound = spirv[3];
    unsigned replaced = 0;
    for (size_t at = 5; at < spirv.size(); at += len_of(spirv[at])) {
        const uint32_t* w = &spirv[at];
        const uint32_t op = op_of(w[0]), len = len_of(w[0]);
        if (op == kOpTypeFloat && len >= 3 && w[2] == 32) float32.insert(w[1]);
        else if (op == kOpTypePointer && len == 4) pointer_types.insert(w[1]);
        else if (op == kOpConstant && len == 4) constant[w[2]] = w[3];
        else if ((op == kOpBitcast || op == kOpFNegate) && len == 4) alias[w[2]] = w[3];
        else if (op == kOpExtInst && len == 6 && w[4] == kGlslFAbs) alias[w[2]] = w[5];
        else if (op == kOpStore && len >= 3) stored[w[1]] = w[2];
        else if (op == kOpLabel) stored.clear();
        if (len >= 3 && pointer_types.count(w[1]) && (op == 59 /*Variable*/ || op == kOpFunctionParameter))
            pointers.insert(w[2]);
        if (op == kOpFunctionCall && len == 6 && helpers.count(w[3]) && float32.count(w[1]) &&
            (literal(w[4]) || literal(w[5]))) {
            uint32_t value[2];
            for (int i = 0; i < 2; ++i) {
                value[i] = w[4 + i];
                if (!pointers.count(value[i])) continue;
                const uint32_t loaded = bound++;
                out.insert(out.end(), {head(kOpLoad, 4), w[1], loaded, value[i]});
                value[i] = loaded;
            }
            out.insert(out.end(), {head(kOpFMul, 5), w[1], w[2], value[0], value[1]});
            ++replaced;
            continue;
        }
        // any other call may write through its pointer arguments
        if (op == kOpFunctionCall)
            for (uint32_t i = 4; i < len; ++i) stored.erase(w[i]);
        out.insert(out.end(), w, w + len);
    }
    if (!replaced) return 0;
    out[3] = bound;
    spirv = std::move(out);
    return replaced;
}

unsigned replace_rsw(std::vector<uint32_t>& spirv) {
    if (!well_formed(spirv)) return 0;
    const auto helpers = named_ids(spirv, "latte_rsw(");
    if (helpers.empty()) return 0;
    std::set<uint32_t> pointer_types;
    std::vector<uint32_t> out(spirv.begin(), spirv.begin() + 5);
    uint32_t bound = spirv[3];
    std::set<uint32_t> removed;
    unsigned replaced = 0;
    for (size_t at = 5; at < spirv.size();) {
        const uint32_t len = len_of(spirv[at]);
        if (op_of(spirv[at]) == kOpTypePointer && len == 4) pointer_types.insert(spirv[at + 1]);
        if (op_of(spirv[at]) != kOpFunction || len != 5 || !helpers.count(spirv[at + 2])) {
            out.insert(out.end(), spirv.begin() + at, spirv.begin() + at + len);
            at += len;
            continue;
        }
        const uint32_t result_type = spirv[at + 1];
        out.insert(out.end(), spirv.begin() + at, spirv.begin() + at + len);
        at += len;
        if (at + 6 > spirv.size() || op_of(spirv[at]) != kOpFunctionParameter) return 0;
        const uint32_t texel_type = spirv[at + 1], texel = spirv[at + 2];
        while (at < spirv.size() && op_of(spirv[at]) == kOpFunctionParameter) {
            out.insert(out.end(), spirv.begin() + at, spirv.begin() + at + len_of(spirv[at]));
            at += len_of(spirv[at]);
        }
        uint32_t label = 0;
        while (at < spirv.size() && op_of(spirv[at]) != kOpFunctionEnd) {
            const uint32_t op = op_of(spirv[at]);
            if (op == kOpLabel) {
                if (label == 0) label = spirv[at + 1];
                else removed.insert(spirv[at + 1]);
            } else if (len_of(spirv[at]) >= 3 && op != 62 /*Store*/ && op != 247 && op != 249 && op != 250 &&
                       op != kOpReturnValue) {
                removed.insert(spirv[at + 2]);
            }
            at += len_of(spirv[at]);
        }
        if (at >= spirv.size() || label == 0) return 0;
        out.insert(out.end(), {head(kOpLabel, 2), label});
        uint32_t value = texel;
        if (pointer_types.count(texel_type)) {
            value = bound++;
            out.insert(out.end(), {head(kOpLoad, 4), result_type, value, texel});
        }
        out.insert(out.end(), {head(kOpReturnValue, 2), value, head(kOpFunctionEnd, 1)});
        at += 1;
        ++replaced;
    }
    if (!replaced) return 0;
    out[3] = bound;
    std::vector<uint32_t> clean(out.begin(), out.begin() + 5);
    for (size_t at = 5; at < out.size(); at += len_of(out[at])) {
        const uint32_t op = op_of(out[at]);
        if ((op == kOpName || op == kOpMemberName || op == kOpDecorate) && len_of(out[at]) >= 2 &&
            removed.count(out[at + 1]))
            continue;
        clean.insert(clean.end(), out.begin() + at, out.begin() + at + len_of(out[at]));
    }
    spirv = std::move(clean);
    return replaced;
}

bool force_early_z(std::string& glsl) {
    if (count_word(glsl, "discard") != 1 || glsl.find("gl_FragDepth") != std::string::npos) return false;
    const size_t at = glsl.find("void main()");
    if (at == std::string::npos) return false;
    glsl.insert(at, "layout(early_fragment_tests) in;\n\n");
    return true;
}

// ---------------------------------------------------------------- nxalphafold
namespace {
constexpr uint32_t kOpEntryPoint = 15, kOpTypeInt = 21, kOpTypeFloat = 22,
                   kOpConstantFalse = 42, kOpConstant = 43, kOpVariable = 59, kOpAccessChain = 65,
                   kOpInBoundsAccessChain = 66, kOpCompositeExtract = 81, kOpFOrdGreaterThan = 186,
                   kOpFUnordGreaterThan = 187, kOpBranchConditional = 250, kOpKill = 252,
                   kOpTerminateInvocation = 4416, kOpDemoteToHelperInvocation = 5380;
constexpr uint32_t kDecorationBuiltIn = 11, kBuiltInFragDepth = 22, kExecutionModelFragment = 4;

bool name_is(std::span<const uint32_t> m, size_t at, size_t word, const char* want) {
    const uint32_t len = len_of(m[at]);
    if (len <= word) return false;
    const char* s = reinterpret_cast<const char*>(&m[at + word]);
    const size_t max = (len - word) * 4, n = std::strlen(want);
    return max > n && std::memcmp(s, want, n + 1) == 0;
}

bool is_fragment(std::span<const uint32_t> m) {
    for (size_t at = 5; at < m.size(); at += len_of(m[at]))
        if (op_of(m[at]) == kOpEntryPoint && len_of(m[at]) > 1) return m[at + 1] == kExecutionModelFragment;
    return false;
}

struct AlphaMatch {
    std::vector<size_t> branches;  // word offsets of the matching OpBranchConditional
    uint32_t bool_type = 0;
};

AlphaMatch find_alpha_branches(const std::vector<uint32_t>& m) {
    AlphaMatch r;
    if (!well_formed(m)) return r;
    std::map<uint32_t, uint32_t> at_member;           // struct type -> member index named "at"
    std::set<uint32_t> int_types, float32_types;
    std::map<uint32_t, uint32_t> int_const;           // id -> value
    std::set<uint32_t> half_const;                    // float constants equal to 0.5
    std::map<uint32_t, uint32_t> pointee;             // pointer type -> pointee
    std::map<uint32_t, uint32_t> var_type;            // variable -> pointer type
    for (size_t at = 5; at < m.size(); at += len_of(m[at])) {
        const uint32_t op = op_of(m[at]), len = len_of(m[at]);
        if (op == kOpMemberName && len >= 4 && name_is(m, at, 3, "at")) at_member[m[at + 1]] = m[at + 2];
        else if (op == kOpTypeInt && len == 4) int_types.insert(m[at + 1]);
        else if (op == kOpTypeFloat && len == 3 && m[at + 2] == 32) float32_types.insert(m[at + 1]);
        else if (op == kOpTypePointer && len == 4) pointee[m[at + 1]] = m[at + 3];
        else if (op == kOpVariable && len >= 4) var_type[m[at + 2]] = m[at + 1];
        else if (op == kOpConstant && len == 4) {
            if (int_types.count(m[at + 1])) int_const[m[at + 2]] = m[at + 3];
            else if (float32_types.count(m[at + 1]) && m[at + 3] == 0x3F000000u) half_const.insert(m[at + 2]);
        }
    }
    if (at_member.empty()) return r;
    // variables whose pointee is a struct with an `at` member
    std::map<uint32_t, uint32_t> block_vars;  // var -> member index
    for (const auto& [var, ptr] : var_type) {
        const auto p = pointee.find(ptr);
        if (p == pointee.end()) continue;
        const auto s = at_member.find(p->second);
        if (s != at_member.end()) block_vars[var] = s->second;
    }
    std::set<uint32_t> atx_ptr, at_ptr, at_vec, atx, cond;
    std::map<uint32_t, uint32_t> cond_type;
    for (size_t at = 5; at < m.size(); at += len_of(m[at])) {
        const uint32_t op = op_of(m[at]), len = len_of(m[at]);
        if ((op == kOpAccessChain || op == kOpInBoundsAccessChain) && len >= 5) {
            const auto v = block_vars.find(m[at + 3]);
            if (v == block_vars.end()) continue;
            const auto i0 = int_const.find(m[at + 4]);
            if (i0 == int_const.end() || i0->second != v->second) continue;
            if (len == 5) at_ptr.insert(m[at + 2]);
            else if (len == 6) {
                const auto i1 = int_const.find(m[at + 5]);
                if (i1 != int_const.end() && i1->second == 0) atx_ptr.insert(m[at + 2]);
            }
        } else if (op == kOpLoad && len >= 4) {
            if (atx_ptr.count(m[at + 3])) atx.insert(m[at + 2]);
            else if (at_ptr.count(m[at + 3])) at_vec.insert(m[at + 2]);
        } else if (op == kOpCompositeExtract && len == 5) {
            if (at_vec.count(m[at + 3]) && m[at + 4] == 0) atx.insert(m[at + 2]);
        } else if ((op == kOpFOrdGreaterThan || op == kOpFUnordGreaterThan) && len == 5) {
            if (atx.count(m[at + 3]) && half_const.count(m[at + 4])) {
                cond.insert(m[at + 2]);
                cond_type[m[at + 2]] = m[at + 1];
            }
        } else if (op == kOpBranchConditional && len >= 4 && cond.count(m[at + 1])) {
            r.branches.push_back(at);
            r.bool_type = cond_type[m[at + 1]];
        }
    }
    return r;
}
}  // namespace

unsigned fold_alpha_branch(std::vector<uint32_t>& spirv) {
    const AlphaMatch found = find_alpha_branches(spirv);
    if (found.branches.size() != 1) return unsigned(found.branches.size());
    uint32_t false_id = 0;
    size_t first_function = 0;
    for (size_t at = 5; at < spirv.size(); at += len_of(spirv[at])) {
        const uint32_t op = op_of(spirv[at]);
        if (op == kOpConstantFalse && len_of(spirv[at]) == 3 && spirv[at + 1] == found.bool_type && !false_id)
            false_id = spirv[at + 2];
        if (op == kOpFunction) { first_function = at; break; }
    }
    if (!first_function) return 0;
    spirv[found.branches.front() + 1] = false_id ? false_id : spirv[3];
    if (!false_id) {
        false_id = spirv[3]++;
        spirv.insert(spirv.begin() + std::ptrdiff_t(first_function),
                     {head(kOpConstantFalse, 3), found.bool_type, false_id});
    }
    return 1;
}

bool has_native_discard(std::span<const uint32_t> m) {
    if (m.size() < 5) return false;
    for (size_t at = 5; at < m.size() && len_of(m[at]); at += len_of(m[at])) {
        const uint32_t op = op_of(m[at]);
        if (op == kOpKill || op == kOpTerminateInvocation || op == kOpDemoteToHelperInvocation) return true;
    }
    return false;
}

bool writes_frag_depth(std::span<const uint32_t> m) {
    if (m.size() < 5) return false;
    for (size_t at = 5; at < m.size() && len_of(m[at]); at += len_of(m[at]))
        if (op_of(m[at]) == kOpDecorate && len_of(m[at]) >= 4 && m[at + 2] == kDecorationBuiltIn &&
            m[at + 3] == kBuiltInFragDepth)
            return true;
    return false;
}


// nxhwalpha: OpMemberDecorate <struct> <member "at"> Offset <n>.
int32_t alpha_at_offset(std::span<const uint32_t> m) {
    constexpr uint32_t kOpMemberDecorate = 72, kDecorationOffset = 35;
    if (m.size() < 5 || m[0] != 0x07230203u) return -1;
    std::map<uint32_t, uint32_t> at_member;  // struct type -> member index named "at"
    for (size_t at = 5; at < m.size() && len_of(m[at]); at += len_of(m[at]))
        if (op_of(m[at]) == kOpMemberName && len_of(m[at]) >= 4 && name_is(m, at, 3, "at")) at_member[m[at + 1]] = m[at + 2];
    if (at_member.size() != 1) return -1;
    const auto [type, member] = *at_member.begin();
    int32_t found = -1;
    for (size_t at = 5; at < m.size() && len_of(m[at]); at += len_of(m[at]))
        if (op_of(m[at]) == kOpMemberDecorate && len_of(m[at]) == 5 && m[at + 1] == type && m[at + 2] == member &&
            m[at + 3] == kDecorationOffset)
            found = int32_t(m[at + 4]);
    return found;
}

bool force_early_z_no_discard(std::string& glsl) {
    if (count_word(glsl, "discard") != 0 || glsl.find("gl_FragDepth") != std::string::npos) return false;
    const size_t at = glsl.find("void main()");
    if (at == std::string::npos) return false;
    glsl.insert(at, "layout(early_fragment_tests) in;\n\n");
    return true;
}

std::string alpha_fold_name(const std::string& key, const std::string& stage) { return key + ".af." + stage; }

// nxmaskmerge: merge the optimised text, then frontend -> optimiser -> spirv-cross -> uam. The merged build replaces
// `built` / `text` only when every step works and it has fewer instructions.
namespace {
uint32_t size_metric(const std::vector<uint8_t>& dksh) {
    const auto c = class_count(dksh.data(), dksh.size());
    return c.insns ? c.insns : uint32_t(dksh.size());
}
struct MergeTry {
    bool kept = false;
    bool failed = false;
    unsigned merged = 0, moved = 0;
    std::string note;
};
MergeTry try_mask_merge(std::string& text, Built& built, DkGlslStage stage, bool mulz, const Optimizer& optimize,
                        const Compiler& compile, const Frontend& frontend) {
    MergeTry t;
    const auto mm = mask_merge(text);
    if (!mm.note.empty()) {
        t.note = "mask-merge: " + mm.note;
        return t;
    }
    if (mm.merged == 0) return t;
    auto fail = [&](const std::string& why) {
        t.failed = true;
        t.note = "mask-merge: " + why;
        return t;
    };
    if (!frontend) return fail("no frontend");
    auto words = frontend(mm.glsl);
    if (words.empty()) return fail("merged GLSL does not compile");
    auto optimised = optimize(words);
    if (optimised == words) return fail("optimiser rejected the merged module");
    const auto conv = spirv_to_deko_glsl(optimised);
    if (!conv.ok || conv.stage != stage) return fail("glsl: " + conv.error);
    Built again = compile(conv.glsl, stage, mulz);
    if (!again.ok) return fail(again.error.empty() ? "compile failed" : again.error);
    if (size_metric(again.dksh) >= size_metric(built.dksh)) {
        t.note = "mask-merge: no gain";
        return t;
    }
    t.kept = true;
    t.merged = mm.merged;
    t.moved = mm.moved;
    text = conv.glsl;
    built = std::move(again);
    return t;
}
}  // namespace

AlphaFoldResult build_alpha_fold(std::span<const uint32_t> spirv, const VariantOptions& options,
                                 const Optimizer& optimize, const Compiler& compile, const Frontend& frontend) {
    AlphaFoldResult r;
    std::vector<uint32_t> words(spirv.begin(), spirv.end());
    if (!well_formed(words) || !is_fragment(words)) {
        r.why = "not a fragment shader";
        return r;
    }
    r.matches = fold_alpha_branch(words);
    if (r.matches != 1) {
        r.why = r.matches == 0 ? "no alpha branch" : std::to_string(r.matches) + " alpha branches";
        return r;
    }
    if (options.litmul) replace_literal_mul0(words);  // nxrswview: the .af variant gets them too
    if (options.rsw_fold) replace_rsw(words);
    if (options.fastmul && !options.mulz) replace_mul0(words);  // --mulz wins (uam -z keeps the helper exact)
    const bool mulz = options.mulz && count_mul0(words) > 0;
    words = optimize(words);
    if (has_native_discard(words)) {
        r.why = "discard left after the fold";
        return r;
    }
    if (writes_frag_depth(words)) {
        r.why = "depth output";
        return r;
    }
    const auto conv = spirv_to_deko_glsl(words);
    if (!conv.ok || conv.stage != DkGlslStage::fragment) {
        r.why = "glsl: " + conv.error;
        return r;
    }
    std::string text = conv.glsl;
    if (!force_early_z_no_discard(text)) {
        r.why = "discard or depth in the glsl";
        return r;
    }
    Built built = compile(text, DkGlslStage::fragment, mulz);
    if (!built.ok) {
        r.why = built.error.empty() ? "compile failed" : built.error;
        return r;
    }
    if (options.mask_merge && frontend) {
        std::string merged_text = text;
        Built merged_built = built;
        const auto t = try_mask_merge(merged_text, merged_built, DkGlslStage::fragment, mulz, optimize, compile, frontend);
        // the merged module must keep the early tests (an execution mode, so spirv-cross writes it back)
        if (t.kept && merged_text.find("early_fragment_tests") != std::string::npos) {
            text = std::move(merged_text);
            built = std::move(merged_built);
            r.merged_ifs = t.merged;
        } else {
            r.mm_note = t.kept ? "mask-merge: early tests lost" : t.note;
        }
    }
    r.made = true;
    r.glsl = std::move(text);
    r.dksh = std::move(built.dksh);
    return r;
}

VariantResult build_variant(std::span<const uint32_t> spirv, const VariantOptions& options,
                            const Optimizer& optimize, const Compiler& compile, const Frontend& frontend) {
    VariantResult r;
    const auto plain = spirv_to_deko_glsl(spirv);
    r.stage = plain.stage;
    if (!plain.ok) {
        r.note = plain.error;
        return r;
    }
    r.glsl_ok = true;
    r.glsl = plain.glsl;
    if (options.pred_table && plain.stage == DkGlslStage::fragment) r.preds = scan_preds(plain.glsl);
    const Built base = compile(plain.glsl, plain.stage, false);
    if (!base.ok) {
        r.note = base.error;
        return r;
    }
    r.ok = true;
    r.base = r.dksh = base.dksh;
    if (!options.any()) return r;

    std::vector<uint32_t> words(spirv.begin(), spirv.end());
    auto fall_back = [&](const std::string& why) {
        r.fallback = true;
        r.note = why;
        return r;
    };
    // --tex-gate first, on the plain text. Only the text changes; SPIR-V options after it need the text compiled
    // back (frontend).
    std::string gated_text;
    if (options.tex_gate && plain.stage == DkGlslStage::fragment) {
        auto g = tex_gate(plain.glsl);
        r.gate_sites = g.sites;
        r.gated = g.moved;
        if (g.moved) gated_text = std::move(g.glsl);
        else if (!g.note.empty()) r.note = "tex-gate: " + g.note;
    }
    // item 1: predicate values on the (gated) text
    if (!options.pred_bits.empty() && plain.stage == DkGlslStage::fragment) {
        const PredScan scan = options.pred_table ? r.preds : scan_preds(plain.glsl);
        std::string err;
        auto v = apply_pred_values(gated_text.empty() ? plain.glsl : gated_text, scan, options.pred_bits, &err);
        if (v.empty()) return fall_back("pred values: " + err);
        gated_text = std::move(v);
    }
    // --mulz alone works on the text (uam matches the helper), so only these need the module rebuilt
    // (nxhwalpha: the alpha removal works on the module too)
    const bool spirv_options = options.opt || options.fastmul || options.alpha_strip || options.alpha_hw ||
                               options.litmul || options.rsw_fold;
    if (!gated_text.empty() && spirv_options) {
        if (!frontend) return fall_back("tex-gate: no frontend for the SPIR-V options");
        auto again = frontend(gated_text);
        if (again.empty()) return fall_back("tex-gate: gated GLSL does not compile");
        words = std::move(again);
    }
    // literal calls first: what is left keeps the helper for --mulz / --fastmul
    const unsigned litmul = options.litmul ? replace_literal_mul0(words) : 0;
    const unsigned rsw = options.rsw_fold ? replace_rsw(words) : 0;
    // --mulz keeps the helper body (uam matches its exact shape); --fastmul replaces it
    const unsigned mul0 = options.mulz ? count_mul0(words) : options.fastmul ? replace_mul0(words) : 0;
    const bool mulz = options.mulz && mul0 != 0;
    bool changed = (mul0 != 0 && !mulz) || litmul != 0 || rsw != 0;
    // the gated module differs from the input even when no other option changes it
    const bool regated = !gated_text.empty() && spirv_options;
    changed |= regated;
    // nxhwalpha: the alpha block goes (exactly one match), then the optimiser removes the dead code behind it
    bool folded = false;
    if ((options.alpha_strip || options.alpha_hw) && plain.stage == DkGlslStage::fragment) {
        const int32_t at = alpha_at_offset(words);
        if (options.alpha_hw && at < 0) {
            // no offset for the console to read `at` from: keep the block (the shader tests alpha itself)
            r.alpha_matches = 0;
        } else {
            r.alpha_matches = fold_alpha_branch(words);
        }
        folded = r.alpha_matches == 1;
        changed |= folded;
    }
    bool opt_skipped = false;
    if (options.opt || folded) {
        auto optimised = optimize(words);
        opt_skipped = optimised == words;  // the optimiser returns its input when it fails validation
        changed |= !opt_skipped;
        words = std::move(optimised);
    }
    std::string text = gated_text.empty() ? plain.glsl : gated_text;
    if (changed) {
        const auto conv = spirv_to_deko_glsl(words);
        if (!conv.ok || conv.stage != plain.stage) return fall_back("glsl: " + conv.error);
        text = conv.glsl;
    }
    const bool early = options.early_z && plain.stage == DkGlslStage::fragment && force_early_z(text);
    if (!changed && !early && !mulz && gated_text.empty()) {
        if (opt_skipped) return fall_back("optimiser returned the input");
        return r;
    }
    Built built = compile(text, plain.stage, mulz);
    if (!built.ok) return fall_back(built.error);
    if (options.mask_merge && options.opt && plain.stage == DkGlslStage::fragment) {
        r.mm_insns_before = size_metric(built.dksh);
        const auto t = try_mask_merge(text, built, plain.stage, mulz, optimize, compile, frontend);
        r.merged_ifs = t.merged;
        r.mm_moved = t.moved;
        r.mm_fallback = t.failed;
        r.mm_note = t.note;
    }
    r.glsl = std::move(text);
    r.dksh = std::move(built.dksh);
    r.mul0 = mul0;
    r.mulz = mulz;
    r.mulz_hits = built.mulz_hits;
    r.early_z = early;
    if (folded) {
        r.alpha_removed = true;
        r.alpha_at = alpha_at_offset(spirv);  // same block layout in the gated / re-compiled module
        r.native_kill = has_native_discard(words);
    }
    r.litmul = litmul;
    r.rsw = rsw;
    if (opt_skipped) {
        r.fallback = true;
        r.note = "optimiser returned the input";
    }
    return r;
}

}  // namespace nwii::nx
