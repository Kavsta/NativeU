// zshaders2: AGL shader archives (SHARCFB in SARC / Yaz0) for the shader scanner. Synthetic data only.
#include "runtime/gfd.h"
#include "runtime/sharc.h"
#include "support/gfd_builder.h"
#include "support/latte_fixtures.h"
#include "support/sharc_builder.h"
#include "test_support.h"

namespace {
using namespace nwii::runtime;
namespace fx = latte_fx;

int g_checks = 0;
void check(bool ok, const char* msg) {
    ++g_checks;
    test::require(ok, msg);
}

const std::vector<uint32_t> kVregs{0x108, 0, 4, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x7F, 1, 0x100};
const std::vector<uint32_t> kPregs{2, 2, 0x14000002, 0, 1, 0x100};

sharc_fx::Stage vs_stage(uint32_t seed = 0) {
    sharc_fx::Stage s;
    s.regs = kVregs;
    s.program = fx::vertex_program(seed);
    s.names = {"uMVP", "uLight"};
    s.attribs = {"aPosition"};
    return s;
}
sharc_fx::Stage ps_stage() {
    sharc_fx::Stage s;
    s.pixel = true;
    s.regs = kPregs;
    s.program = fx::pixel_program();
    s.mode = 0;
    s.names = {"uMaterial"};
    return s;
}

void S1_yaz0() {
    std::vector<uint8_t> raw;
    for (int i = 0; i < 300; ++i) raw.push_back(static_cast<uint8_t>(i < 40 ? i : i < 200 ? 0x55 : i < 210 ? 0x66 : i * 7));
    const auto z = sharc_fx::yaz0(raw);
    check(z.size() < raw.size(), "S1 the fixture encoder used back references");
    const auto out = sharc::yaz0_decompress(z);
    check(out && *out == raw, "S1 Yaz0 round trip (literals, short and long back references)");
    auto truncated = z;
    truncated.resize(z.size() - 3);
    check(!sharc::yaz0_decompress(truncated), "S1 truncated stream rejected");
    std::vector<uint8_t> before_start{'Y', 'a', 'z', '0', 0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0x00, 0x10, 0x00};
    check(!sharc::yaz0_decompress(before_start), "S1 back reference before the start rejected");
    check(!sharc::yaz0_decompress(z, 100), "S1 declared size above the cap rejected");
    auto bad = z;
    bad[0] = 'X';
    check(!sharc::yaz0_decompress(bad), "S1 bad magic rejected");
}

void S2_sarc() {
    const std::vector<uint8_t> a(40, 0xA1), b(7, 0xB2);
    for (const bool big : {true, false}) {
        const auto s = sharc_fx::sarc({{"dir/a.bin", a}, {"b.sharcfb", b}}, big);
        std::vector<sharc::Entry> e;
        check(sharc::sarc_entries(s, e) && e.size() == 2, "S2 two SARC entries (either byte order)");
        check(e[0].name == "dir/a.bin" && e[1].name == "b.sharcfb", "S2 entry names from SFNT");
        check(std::vector<uint8_t>(s.begin() + static_cast<long>(e[0].offset),
                                   s.begin() + static_cast<long>(e[0].offset + e[0].size)) == a &&
                  e[1].size == b.size(),
              "S2 entry ranges");
    }
    auto damaged = sharc_fx::sarc({{"a", a}, {"b", b}});
    // node 1 end beyond the file: skipped, node 0 kept
    sharc_fx::put_be(damaged, 0x14 + 12 + 16 + 12, 0x7FFFFFF0);
    std::vector<sharc::Entry> e;
    check(sharc::sarc_entries(damaged, e) && e.size() == 1 && e[0].name == "a", "S2 impossible node skipped");
    auto no_bom = sharc_fx::sarc({{"a", a}});
    no_bom[6] = 0;
    check(!sharc::sarc_entries(no_bom, e), "S2 missing byte order mark rejected");
    check(!sharc::sarc_entries(a, e), "S2 not a SARC");
}

void S3_sharcfb_descriptors() {
    const auto payload = sharc_fx::bahs({vs_stage(), ps_stage(), vs_stage(3)});
    const auto s = sharc::sharcfb_shaders(payload);
    check(s.size() == 3, "S3 three shaders found");
    check(!s[0].pixel && s[1].pixel && !s[2].pixel, "S3 stage kinds in program-offset order");
    check(s[0].words.size() == gfd::kVsPtrWord + 1 && s[0].words[0] == 0x108 && s[0].words[15] == 0x7F &&
              s[0].words[17] == 0x100 && s[0].words[gfd::kVsSizeWord] == fx::vertex_program(0).size() &&
              s[0].words[gfd::kVsPtrWord] == 0 && s[0].program == fx::vertex_program(0),
          "S3 VS words = little-endian descriptor words, size kept, pointer zeroed");
    check(s[1].words.size() == gfd::kPsPtrWord + 1 && s[1].words[2] == 0x14000002 &&
              s[1].words[gfd::kPsSizeWord] == fx::pixel_program().size() && s[1].program == fx::pixel_program() &&
              s[1].size_word == gfd::kPsSizeWord && s[1].ptr_word == gfd::kPsPtrWord,
          "S3 PS words and program");
    check(s[2].program == fx::vertex_program(3), "S3 second VS");
    // The same shaders as a GFD file give the same words: the runtime keys both identically.
    const auto g = gfd::find_shaders(gfd_fx::container({fx::vertex_program(0)}, {kVregs}, {fx::pixel_program()}, {kPregs}));
    check(g.size() == 2 && g[0].words == s[0].words && g[1].words == s[1].words && g[0].program == s[0].program &&
              g[1].program == s[1].program,
          "S3 SHARCFB and GFD readings of one shader agree word for word");
    // rejects
    auto bad_name = vs_stage();
    bad_name.names = {std::string("u\x01x")};
    check(sharc::sharcfb_shaders(sharc_fx::bahs({bad_name})).empty(), "S3 a non-printable reflection name rejects");
    auto wrong_kind = ps_stage();
    wrong_kind.program = fx::vertex_program(0);  // CALL_FS code in a pixel descriptor
    check(sharc::sharcfb_shaders(sharc_fx::bahs({wrong_kind})).empty(), "S3 microcode must match the stage");
    auto bad_mode = vs_stage();
    bad_mode.mode = 7;
    check(sharc::sharcfb_shaders(sharc_fx::bahs({bad_mode})).empty(), "S3 mode above 3 rejects");
    auto not_bahs = payload;
    not_bahs[0] = 'X';
    check(sharc::sharcfb_shaders(not_bahs).empty(), "S3 not a SHARCFB payload");
    const auto odd = sharc::sharcfb_shaders(sharc_fx::bahs({vs_stage()}, 6));
    check(odd.size() == 1 && odd[0].words[0] == 0x108, "S3 descriptors at any 4-aligned offset");
}

void S4_collect_nested() {
    const auto payload = sharc_fx::bahs({vs_stage(), ps_stage()});
    const auto inner = sharc_fx::sarc({{"shaders/model.sharcfb", payload}, {"readme.txt", std::vector<uint8_t>(9, 'x')}});
    const auto outer = sharc_fx::yaz0(sharc_fx::sarc({{"Pack/inner.szs", sharc_fx::yaz0(inner)}}));
    std::vector<gfd::Shader> out;
    sharc::Stats st;
    sharc::collect(outer, out, st);
    check(out.size() == 2 && !out[0].pixel && out[1].pixel && out[0].program == fx::vertex_program(0),
          "S4 shaders found through Yaz0(SARC(Yaz0(SARC(BAHS))))");
    check(st.yaz0 == 2 && st.sarc == 2 && st.sharcfb == 1 && st.errors == 0, "S4 container counts");
    auto broken = sharc_fx::yaz0(inner);
    broken.resize(broken.size() / 2);
    std::vector<gfd::Shader> out2;
    sharc::Stats st2;
    sharc::collect(sharc_fx::sarc({{"a.sharcfb", payload}, {"b.szs", broken}}), out2, st2);
    check(out2.size() == 2 && st2.errors == 1, "S4 a damaged member is counted, the others still read");
    // depth limit: nine nested SARCs
    std::vector<uint8_t> deep = payload;
    for (int i = 0; i < 9; ++i) deep = sharc_fx::sarc({{"n", deep}});
    std::vector<gfd::Shader> out3;
    sharc::Stats st3;
    sharc::collect(deep, out3, st3);
    check(out3.empty() && st3.errors == 1, "S4 nesting deeper than 8 levels stops");
}

// zlists: GFD streams (Gfx2) in non-SHARCFB payloads of Yaz0 / SARC (a BFRES's embedded .gsh files), only with
// Want::gfd; Want::sharcfb = false skips BAHS payloads; counts.
void S5_collect_gfd_payloads() {
    const auto vp = fx::vertex_program(3), pp = fx::sample_program(5u);
    const auto gsh = gfd_fx::container({vp}, {kVregs}, {pp}, {kPregs});
    std::vector<uint8_t> bfres(0x60, 0x46);  // a resource file with the GFD stream embedded after its header
    bfres.insert(bfres.end(), gsh.begin(), gsh.end());
    bfres.resize(bfres.size() + 0x20, 0);
    const auto payload = sharc_fx::bahs({vs_stage(), ps_stage()});
    const auto szs = sharc_fx::yaz0(sharc_fx::sarc({{"Misc.bfres", bfres}, {"m.sharcfb", payload}}));
    std::vector<gfd::Shader> plain;
    sharc::Stats st0;
    sharc::collect(szs, plain, st0);
    check(plain.size() == 2 && st0.gfd_payloads == 0 && st0.gfd_shaders == 0, "S5 default: SHARCFB only");
    std::vector<gfd::Shader> both;
    sharc::Stats st1;
    sharc::collect(szs, both, st1, 0, {.sharcfb = true, .gfd = true});
    const auto direct = gfd::find_shaders(gsh);
    check(both.size() == 4 && st1.gfd_payloads == 1 && st1.gfd_shaders == 2 && st1.sharcfb == 1 && st1.yaz0 == 1,
          "S5 GFD in Yaz0(SARC(bfres)) found next to the SHARCFB payload");
    check(direct.size() == 2 && both[0].words == direct[0].words && both[0].program == vp && both[1].program == pp &&
              both[1].words == direct[1].words,
          "S5 the nested GFD shaders carry the same struct words as the file read directly");
    std::vector<gfd::Shader> only;
    sharc::Stats st2;
    sharc::collect(szs, only, st2, 0, {.sharcfb = false, .gfd = true});
    check(only.size() == 2 && st2.sharcfb == 0 && st2.gfd_shaders == 2, "S5 sharcfb off: GFD shaders only");
    std::vector<gfd::Shader> top;
    sharc::Stats st3;
    sharc::collect(bfres, top, st3, 0, {.sharcfb = false, .gfd = true});
    check(top.size() == 2 && st3.gfd_payloads == 1, "S5 a top-level payload is searched too");
    std::vector<gfd::Shader> none;
    sharc::Stats st4;
    sharc::collect(sharc_fx::yaz0(std::vector<uint8_t>(500, 7)), none, st4, 0, {.sharcfb = true, .gfd = true});
    check(none.empty() && st4.errors == 0 && st4.gfd_payloads == 0, "S5 a payload without GFD streams adds nothing");
}

void S6_external_bfres() {
    auto payload = sharc_fx::bahs({vs_stage(), ps_stage()});
    sharc_fx::put_le(payload, 8, static_cast<uint32_t>(payload.size()));
    std::vector<uint8_t> fres{'F', 'R', 'E', 'S', 3, 0, 0, 1, 0xFE, 0xFF};
    fres.resize(0x200, 0);
    fres.insert(fres.end(), payload.begin(), payload.end());
    sharc_fx::put_be(fres, 12, static_cast<uint32_t>(fres.size()));
    sharc_fx::put_be(fres, 0x4C, 0x100 - 0x4C);
    fres[0x67] = 1;
    sharc_fx::put_be(fres, 0x100, 40);
    sharc_fx::put_be(fres, 0x104, 1);
    sharc_fx::put_be(fres, 0x124, 0x6Cu - 0x124u);  // backward descriptor pointer
    sharc_fx::put_be(fres, 0x6C, 0x200 - 0x6C);
    sharc_fx::put_be(fres, 0x70, static_cast<uint32_t>(payload.size()));
    auto scan = [](const std::vector<uint8_t>& file, bool enabled) {
        std::vector<gfd::Shader> out;
        sharc::Stats st;
        sharc::collect(sharc_fx::yaz0(sharc_fx::sarc({{"outer.bfres", file}})),
                       out, st, 0, {.sharcfb = enabled, .gfd = true});
        return out;
    };
    const auto both = scan(fres, true);
    check(both.size() == 2 && both[0].program == vs_stage().program &&
              both[1].program == ps_stage().program, "S6 embedded SHARCFB vertex and pixel programs");
    check(scan(fres, false).empty(), "S6 GFD-only scan excludes embedded SHARCFB");
    for (const auto field : {12u, 0x4Cu, 0x100u, 0x104u, 0x124u, 0x6Cu, 0x70u, 0x208u}) {
        auto corrupt = fres;
        sharc_fx::put_be(corrupt, field, 0x7FFFFFFF);
        check(scan(corrupt, true).empty(), "S6 invalid table or member bounds");
    }
    fres[0x67] = 0;
    check(scan(fres, true).empty(), "S6 ignores unreferenced BAHS bytes in model data");
}

}  // namespace

int main() {
    S1_yaz0();
    S2_sarc();
    S3_sharcfb_descriptors();
    S4_collect_nested();
    S5_collect_gfd_payloads();
    S6_external_bfres();
    std::printf("sharc_test: %d checks passed\n", g_checks);
    return 0;
}
