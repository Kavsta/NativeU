// shreplay variants (macshgen): named fragment-MSL transforms, built on the runtime passes (runtime/msl_shgen.h)
// so the harness tests exactly the text the runtime words produce. A name is a '+'-joined list:
//   stock        no change (control: stock against stock)
//   negctl       adds 0.25 to outColor0.x (negative control: the compare must see it)
//   negdisc      discards every fragment (negative control that also covers colour-masked depth draws)
//   plain        NWIIU_MSL_FRAG_PLAIN (invariant helpers -> operators)
//   inline       NWIIU_MSL_FRAG_INLINE (helpers keep fma, lose optnone)
//   nodisc       alpha-test block removed; applies only to draws whose at.x uniform is <= 0.5 (= NWIIU_ALPHA_FOLD
//                on a draw the raster key folds)
//   contractoff  prepend "#pragma METAL fp contract(off)"
//   safepragma   prepend the NWIIU_MSL_SAFE_MATH prologue (math_mode(safe) + contract(off))
//   opt_safe / opt_relaxed / opt_inv / opt_lang24 / opt_lang30 / opt_lang31: MTLCompileOptions (informational:
//                SDL_GPU compiles with its own options, the runtime cannot pass these)
#pragma once
#include <sstream>
#include <string>
#include "runtime/msl_shgen.h"

namespace shv {
struct CompileOpts {
    bool math_safe = false, math_relaxed = false, preserve_invariance = false;
    int lang = 0;
    bool any() const { return math_safe || math_relaxed || preserve_invariance || lang != 0; }
    std::string key() const {
        return std::to_string(math_safe) + std::to_string(math_relaxed) + std::to_string(preserve_invariance) +
               std::to_string(lang);
    }
};
struct Result { bool applies = true; std::string text; CompileOpts opts; };
inline Result apply(const std::string& name, const std::string& fs, const std::string& fu0) {
    namespace g = nwii::runtime::msl::shgen;
    Result r;
    r.text = fs;
    std::stringstream ss(name);
    std::string part;
    while (std::getline(ss, part, '+')) {
        if (part == "stock") {
        } else if (part == "plain") {
            if (!g::has_invariant_helpers(r.text)) r.applies = false;
            r.text = g::plain_invariant_helpers(r.text);
        } else if (part == "inline") {
            if (!g::has_invariant_helpers(r.text)) r.applies = false;
            r.text = g::inline_invariant_helpers(r.text);
        } else if (part == "nodisc") {
            auto t = g::remove_alpha_test_block(r.text);
            if (!t || !g::alpha_test_inactive(fs, fu0.data(), fu0.size())) r.applies = false;
            else r.text = *t;
        } else if (part == "negctl") {  // negative control: must show diffs wherever the draw covers pixels
            const size_t at = r.text.rfind("    return out;");
            if (at == std::string::npos || r.text.find("outColor0") == std::string::npos) r.applies = false;
            else r.text.insert(at, "    out.outColor0.x += 0.25;\n");
        } else if (part == "negdisc") {  // negative control 2: every fragment discarded (colour and depth must differ)
            const size_t at = r.text.rfind("    return out;");
            if (at == std::string::npos) r.applies = false;
            else r.text.insert(at, "    discard_fragment();\n");
        } else if (part == "contractoff") {
            r.text = "#pragma METAL fp contract(off)\n" + r.text;
        } else if (part == "safepragma") {
            r.text = "#pragma METAL fp math_mode(safe)\n#pragma METAL fp contract(off)\n" + r.text;
        } else if (part == "opt_safe") {
            r.opts.math_safe = true;
        } else if (part == "opt_relaxed") {
            r.opts.math_relaxed = true;
        } else if (part == "opt_inv") {
            r.opts.preserve_invariance = true;
        } else if (part == "opt_lang24") {
            r.opts.lang = 24;
        } else if (part == "opt_lang30") {
            r.opts.lang = 30;
        } else if (part == "opt_lang31") {
            r.opts.lang = 31;
        } else {
            r.applies = false;
        }
    }
    return r;
}
}  // namespace shv
