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

}  // namespace

int main() {
    S1_yaz0();
    S2_sarc();
    S3_sharcfb_descriptors();
    S4_collect_nested();
    std::printf("sharc_test: %d checks passed\n", g_checks);
    return 0;
}
