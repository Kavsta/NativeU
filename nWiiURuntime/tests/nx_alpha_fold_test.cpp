// nxalphafold (NWIIU_NX_ALPHA_FOLD): word parsing, the raster decision (bit 56 only under the word, never for a draw
// whose alpha test is live), the verify count, the variant key / name, and the shim's variant resolver (a missing
// variant loads the plain DKSH, a known miss is not looked up again, a pack never falls through to the card).
#include "runtime/gx2_raster_state.h"
#include "runtime/nx_alpha_fold.h"
#include "test_support.h"

#include <cstdio>
#include <string>

namespace {
using namespace nwii::runtime;
namespace af = nwii::runtime::nxaf;

void words() {
    test::require(af::parse(nullptr) == af::Mode::off && af::parse("") == af::Mode::off &&
                      af::parse("0") == af::Mode::off && af::parse("off") == af::Mode::off,
                  "unset / 0 / off = off");
    test::require(af::parse("1") == af::Mode::on && af::parse("on") == af::Mode::on, "1 / on = on");
    test::require(af::parse("verify") == af::Mode::verify, "verify");
    test::require(af::parse("2") == af::Mode::off && af::parse("yes") == af::Mode::off, "unknown = off");
}

void raster() {
    // word off: never the bit, whatever the draw (keys unchanged)
    for (bool valid : {false, true})
        for (uint32_t en : {0u, 1u})
            for (uint32_t func = 0; func <= 8; ++func) {
                const bool folds = alpha_test_folds(valid, en, func);
                test::require(!af::sets_alpha_off(af::Mode::off, true, folds), "off: key unchanged");
                test::require(!af::sets_alpha_off(af::Mode::on, false, folds), "alpha uniform absent: no bit");
                // a draw with a live test (enabled, func 0..6) never gets the variant
                const bool live = valid && en != 0 && func <= 6;
                test::require(af::sets_alpha_off(af::Mode::on, true, folds) == !live, "on: bit iff test not live");
                test::require(af::sets_alpha_off(af::Mode::verify, true, folds) == !live, "verify sets it as on");
            }
    // masked draws (NWIIU_ALPHA_OFF_MASKED) push at.x = 0: folding them is safe
    test::require(af::sets_alpha_off(af::Mode::on, true, false, true), "masked: bit set");
}

void verify() {
    const uint64_t on_key = (uint64_t{1} << 63) | kRasterKeyAlphaOff, plain_key = uint64_t{1} << 63;
    test::require(!af::ez_bad(plain_key, true, 1, 3, false), "plain pipeline: never bad");
    test::require(af::ez_bad(on_key, true, 1, 3, false), "alpha-off pipeline + live LEQUAL test = bad");
    test::require(!af::ez_bad(on_key, true, 1, 7, false), "ALWAYS passes: not bad");
    test::require(!af::ez_bad(on_key, true, 0, 3, false), "disabled: not bad");
    test::require(!af::ez_bad(on_key, false, 1, 3, false), "no state: not bad");
    test::require(!af::ez_bad(on_key, true, 1, 3, true), "masked (at.x pushed 0): not bad");
    test::require(!af::ez_bad(kRasterKeyAlphaOff, true, 1, 3, false), "no raster (bit 63 clear): not bad");
}

void names() {
    const uint64_t k = 0x1234567890abcdefull;
    test::require(af::variant_key(k) != k && af::variant_key(k) != (k ^ 0x9e3779b97f4a7c15ull), "variant key apart from the plain and stage-salted keys");
    test::require(af::variant_path("/d", "0011223344556677", "frag") == "/d/0011223344556677.af.frag.dksh",
                  "<hash>.af.frag.dksh");
}

void resolver() {
    af::Resolver r;
    int pack_calls = 0, loose_calls = 0;
    auto in_pack = [&](bool v) { return [&, v](const std::string&) { ++pack_calls; return v; }; };
    auto loose = [&](bool v) { return [&, v](const std::string&) { ++loose_calls; return v; }; };
    // pack present, variant in it
    test::require(r.resolve(1, "a.af", true, in_pack(true), loose(true)) == af::Resolver::Source::variant_pack,
                  "pack hit");
    // pack present, variant missing: plain, and the card is never asked
    test::require(r.resolve(2, "b.af", true, in_pack(false), loose(true)) == af::Resolver::Source::plain,
                  "pack miss -> plain");
    test::require(loose_calls == 0, "pack miss never opens loose files");
    // the same miss again: plain with no lookup
    const int pc = pack_calls;
    test::require(r.resolve(2, "b.af", true, in_pack(true), loose(true)) == af::Resolver::Source::plain &&
                      pack_calls == pc,
                  "known miss is memoised");
    // no pack: loose file present / absent
    test::require(r.resolve(3, "c.af", false, in_pack(true), loose(true)) == af::Resolver::Source::variant_loose,
                  "loose hit");
    test::require(r.resolve(4, "d.af", false, in_pack(true), loose(false)) == af::Resolver::Source::plain,
                  "loose miss -> plain");
    // a variant that later fails to load (bad DKSH) is marked and served plain from then on
    r.note_failed(1);
    test::require(r.resolve(1, "a.af", true, in_pack(true), loose(true)) == af::Resolver::Source::plain,
                  "failed variant -> plain");
    const auto st = r.stats();
    test::require(st.found == 2 && st.missing == 2 && st.failed == 1, "counts: found 2, missing 2, failed 1");
}
}  // namespace

int main() {
    words();
    raster();
    verify();
    names();
    resolver();
    std::printf("nx_alpha_fold_test: ok\n");
    return 0;
}
