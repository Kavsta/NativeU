// nxdrawdirect: runtime/draw_direct.h (words, SPIR-V c[] extent scan, extent memo, assemble width) together with the
// pieces it drives: assemble_reuse with the shorter register extent (image equal on what the shader reads, zero past
// it, stale words of a longer earlier image cleared), the stencil-reference generation on the state shadow (DD_SREF)
// and the wide UNIFORM_REUSE table (DD_REUSE). Synthetic data only.
#undef NDEBUG
#include "runtime/draw_direct.h"
#include "runtime/uniform_direct.h"
#include "nx/state_shadow.h"
#include "nx/uniform_reuse.h"
#include "draw_direct_spv.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace nwii::runtime;
namespace dd = nwii::runtime::drawdirect;

static int g_fail = 0;
static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        ++g_fail;
    }
}
template <size_t N>
static std::span<const uint32_t> sp(const uint32_t (&a)[N]) {
    return {a, N};
}

int main() {
    {  // words
        auto w = dd::parse(nullptr, nullptr, nullptr, nullptr);
        require(!w.umbrella && !w.any(), "all off by default");
        w = dd::parse("1", nullptr, nullptr, nullptr);
        require(w.umbrella && w.used && w.sref && w.reuse, "umbrella turns every sub-word on");
        w = dd::parse("1", "0", nullptr, "0");
        require(!w.used && w.sref && !w.reuse, "sub-word 0 switches off under the umbrella");
        w = dd::parse(nullptr, nullptr, "1", nullptr);
        require(!w.umbrella && !w.used && w.sref && !w.reuse, "sub-word alone");
        w = dd::parse("0", "1", nullptr, nullptr);
        require(w.used && !w.sref, "umbrella 0 + sub-word 1");
        require(dd::boot_line(dd::parse("1", "0", nullptr, nullptr)) ==
                    "nxdrawdirect: umbrella=1 used=0 sref=1 reuse=1", "boot line");
#if !defined(__SWITCH__)
        require(!dd::words().any(), "off the Switch the process words stay off");
#endif
    }
    {  // SPIR-V scan on glslang output
        auto e = dd::cfile_extent(sp(kConstVert));
        require(e.found && !e.whole && e.words == 18 * 4, "constant reads: c[3], c[17], c[5].w -> 18 vectors");
        e = dd::cfile_extent(sp(kDynVert));
        require(e.whole && e.words == dd::kBankWords, "AR-relative index keeps the bank");
        e = dd::cfile_extent(sp(kNoneVert));
        require(e.found && !e.whole && e.words == 0, "no c[] read: 0 register words (b[] / fb0 are not the bank)");
        e = dd::cfile_extent(sp(kWholeVert));
        require(e.whole, "whole-array load (array passed by value) keeps the bank");
        e = dd::cfile_extent(sp(kFrag));
        require(e.found && !e.whole && e.words == dd::kBankWords, "c[255] -> 256 vectors; binding-1 c2[200] ignored");
        // malformed input: whole
        std::vector<uint32_t> bad(kConstVert, kConstVert + std::size(kConstVert));
        bad[0] = 0x12345678u;
        require(dd::cfile_extent(bad).whole, "bad magic");
        bad.assign(kConstVert, kConstVert + std::size(kConstVert) / 2);
        require(dd::cfile_extent(bad).whole || dd::cfile_extent(bad).words <= 18 * 4, "truncated: never larger trust");
        require(dd::cfile_extent({}).whole, "empty");
        // a truncated stream in the middle of an instruction must be refused, not read past the end
        std::vector<uint32_t> cut(kConstVert, kConstVert + 6);
        cut[5] = (40u << 16) | 17u;  // word count past the end
        require(dd::cfile_extent(cut).whole, "instruction past the end");
    }
    {  // memo
        dd::Memo m;
        int scans = 0;
        auto scan = [&] {
            ++scans;
            return dd::PairExtent{8, 12};
        };
        auto a = m.get(1, 2, scan);
        auto b = m.get(1, 2, scan);
        require(scans == 1 && a.vs == 8 && b.ps == 12 && m.hits == 1 && m.misses == 1, "one scan per key");
        m.get(1, 3, scan);
        require(scans == 2, "other key scans");
        dd::Memo m2;
        int n2 = 0;
        for (int round = 0; round < 2; ++round)
            for (uint64_t k = 0; k < 20000; ++k) m2.get(k, 7, [&] { ++n2; return dd::PairExtent{uint32_t(k % 1024), 4}; });
        require(n2 >= 20000 && n2 <= 40000, "bounded table");
        bool all_right = true;
        for (uint64_t k = 0; k < 20000; ++k) {
            const auto v = m2.get(k, 7, [&] { return dd::PairExtent{uint32_t(k % 1024), 4}; });
            all_right &= v.vs == uint32_t(k % 1024);
        }
        require(all_right, "a hit always returns its own key's value");
        require(dd::assemble_words(SIZE_MAX, 72) == 72 && dd::assemble_words(40, 72) == 40 &&
                    dd::assemble_words(1024, dd::kBankWords) == 1024, "assemble width = min");
    }
    {  // assemble_reuse with the used extent
        std::vector<uint32_t> regs(1024);
        for (uint32_t i = 0; i < 1024; ++i) regs[i] = 0x1000u + i;
        std::vector<Gx2UniformBlockState> blocks;
        std::vector<LatteUniformBlockRef> refs;
        std::vector<uint32_t> fetch;
        auto up = [](uint32_t, std::span<uint32_t>) {};
        std::vector<uint32_t> full, used;
        unidirect::ZeroTails zf, zu;
        unidirect::assemble_reuse(full, zf, regs, blocks, refs, fetch, 4, up);
        unidirect::assemble_reuse(used, zu, regs, blocks, refs, fetch, 4, up, 72);
        require(full.size() == used.size(), "same image size (layout unchanged)");
        bool head = true, tail_zero = true;
        for (size_t i = 0; i < 72; ++i) head &= used[i] == full[i];
        for (size_t i = 72; i < 1024; ++i) tail_zero &= used[i] == 0;
        require(head, "words the shader reads are the full image's");
        require(tail_zero, "bank past the extent is zero");
        for (size_t i = 1024; i < full.size(); ++i) head &= used[i] == full[i];
        require(head, "b[] and suffix unchanged");
        // a later, shorter extent clears what a longer earlier one left behind (reused scratch)
        unidirect::assemble_reuse(used, zu, regs, blocks, refs, fetch, 4, up, 8);
        bool cleared = true;
        for (size_t i = 8; i < 1024; ++i) cleared &= used[i] == 0;
        require(cleared, "stale register words of the earlier image cleared");
        // and a longer one after a shorter one copies again
        unidirect::assemble_reuse(used, zu, regs, blocks, refs, fetch, 4, up, 400);
        bool again = true;
        for (size_t i = 0; i < 400; ++i) again &= used[i] == regs[i];
        for (size_t i = 400; i < 1024; ++i) again &= used[i] == 0;
        require(again, "longer extent after a shorter one");
    }
    {  // DD_SREF on the state shadow: the shim's SetStencilReference path
        namespace ss = nwii::nx::stateshadow;
        ss::Shadow sh;
        int emitted = 0;
        auto set_ref = [&](uint32_t wmask, uint32_t ref, uint32_t cmask) {
            const uint32_t st[3] = {wmask, ref, cmask};
            if (sh.update(ss::kStencil, st, sizeof st)) ++emitted;
        };
        set_ref(0xFF, 0, 0xFF);  // pipeline bind
        for (int i = 0; i < 10; ++i) set_ref(0xFF, 0, 0xFF);  // per-draw SetStencilReference, unchanged
        require(emitted == 1, "unchanged ref emits nothing");
        set_ref(0xFF, 3, 0xFF);
        require(emitted == 2, "new ref emits");
        set_ref(0x0F, 3, 0xFF);
        require(emitted == 3, "other pipeline masks emit");
        sh.reset();  // pass begin
        set_ref(0x0F, 3, 0xFF);
        require(emitted == 4, "after pass begin the block is emitted again");
    }
    {  // DD_REUSE: wide table keeps far more distinct pushes per recording
        nwii::nx::ureuse::Table narrow, wide{true};
        require(narrow.sets() == 32 && wide.sets() == 512, "sizes");
        const auto h = [](uint64_t i) { return (i + 1) * 0x9E3779B97F4A7C15ull; };
        for (uint64_t i = 0; i < 600; ++i) {
            narrow.put(h(i), 256, 256, 0x1000 + i * 256, nullptr);
            wide.put(h(i), 256, 256, 0x1000 + i * 256, nullptr);
        }
        int hn = 0, hw = 0;
        bool right = true;
        for (uint64_t i = 0; i < 600; ++i) {
            hn += narrow.find(h(i), 256) != nullptr;
            if (const auto* e = wide.find(h(i), 256)) {
                ++hw;
                right &= e->gpu == 0x1000 + i * 256;
            }
        }
        require(hn <= 64, "narrow holds at most 64");
        require(hw > 400 && right, "wide holds most of 600 and returns the right slot");
        require(wide.find(h(1), 128) == nullptr, "length is part of the key");
        wide.clear();
        require(wide.find(h(1), 256) == nullptr, "clear at acquire");
    }
    {  // SPIR-V dropped by NWIIU_SPIRV_LEASE: extents survive through the side table
        struct T {
            std::vector<uint32_t> vertex_spirv, fragment_spirv;
            std::array<uint64_t, 2> cache_key{};
        };
        T t{{kConstVert, kConstVert + std::size(kConstVert)}, {kNoneVert, kNoneVert + std::size(kNoneVert)}, {11, 22}};
        auto v = dd::extents_of(t);
        require(v.vs == 72 && v.ps == 0, "extents from SPIR-V");
        dd::Words w{};
        w.used = true;
        dd::set_words_for_test(w);
        dd::note_before_lean(t);
        T lean{{}, {}, {11, 22}};
        bool side = false;
        v = dd::extents_of(lean, &side);
        require(side && v.vs == 72 && v.ps == 0, "lean translation reads the side table");
        T other{{}, {}, {11, 23}};
        v = dd::extents_of(other);
        require(v.vs == dd::kBankWords && v.ps == dd::kBankWords, "unknown lean translation keeps the bank");
        dd::set_words_for_test(dd::Words{});
        T t2{t.vertex_spirv, t.fragment_spirv, {5, 6}};
        dd::note_before_lean(t2);
        T lean2{{}, {}, {5, 6}};
        require(dd::extents_of(lean2).vs == dd::kBankWords, "word off: nothing noted");
    }
    if (g_fail) return 1;
    std::printf("draw_direct_test: ok\n");
    return 0;
}
