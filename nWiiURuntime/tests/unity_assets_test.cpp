// Unity serialized-file shader reader tests on synthetic files (support/unity_builder.h; no game data):
// nibble text (N), pipeline blobs (B), ShaderLab text (S), serialized files (F), refusals (R), damage and
// truncation sweeps (X).

#include "runtime/unity_assets.h"
#include "support/unity_builder.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

using namespace nwii::runtime;

int g_checks = 0;
void check(bool ok, const char* msg) {
    ++g_checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        std::exit(1);
    }
}

std::vector<uint8_t> prog(size_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>(seed + i * 7);
    return v;
}

std::vector<uint32_t> ps_regs(uint32_t inputs = 1) {
    std::vector<uint32_t> r(41, 0);
    r[0] = 1;
    r[1] = 2;
    r[2] = 0x14000001;
    r[4] = inputs;
    r[5] = 0x100;
    r[37] = 0xF;
    r[38] = 1;
    r[39] = 0x10;
    return r;
}

unity::Source source(const std::vector<uint8_t>& bytes) {
    unity::Source s;
    s.size = bytes.size();
    s.read = [&bytes](uint64_t off, std::span<uint8_t> out) {
        if (off > bytes.size() || out.size() > bytes.size() - off) return false;
        std::memcpy(out.data(), bytes.data() + off, out.size());
        return true;
    };
    return s;
}

void N1_nibbles() {
    const std::vector<uint8_t> b{0xCA, 0xFE, 0x00, 0xFF, 0x5F, 0x4D};
    check(unity_fx::nibbles(b, 0) == "mkpoaappfpen", "N1 builder letters, high nibble first");
    const auto d = unity::decode_nibbles(unity_fx::nibbles(b, 3) + "\r\n");
    check(d && *d == b, "N1 decode ignores newlines / carriage returns");
    check(unity::decode_nibbles("") && unity::decode_nibbles("")->empty(), "N1 empty text = no bytes");
    check(!unity::decode_nibbles("mkp"), "N1 odd nibble count refused");
    check(!unity::decode_nibbles("mkpq"), "N1 letter past 'p' refused");
    check(!unity::decode_nibbles("mk p"), "N1 space refused");
    check(!unity::decode_nibbles("MKPO"), "N1 upper case refused");
}

void B1_blob() {
    const auto vp = prog(0x190, 1), pp = prog(0x90, 9);
    auto vregs = unity_fx::vs_regs(2);
    const auto pregs = ps_regs();
    const auto b = unity_fx::blob(vregs, vp, pregs, pp);
    std::vector<gfd::Shader> out;
    check(unity::parse_blob(b, out) && out.size() == 2, "B1 one blob = one VS + one PS");
    const auto& v = out[0];
    const auto& p = out[1];
    check(!v.pixel && p.pixel, "B1 vertex first, then pixel");
    check(v.size_word == gfd::kVsSizeWord && v.ptr_word == gfd::kVsPtrWord && v.words.size() == 54,
          "B1 vertex struct shape = gfd's");
    check(p.size_word == gfd::kPsSizeWord && p.ptr_word == gfd::kPsPtrWord && p.words.size() == 43,
          "B1 pixel struct shape = gfd's");
    bool regs_ok = true;
    for (size_t i = 0; i < 52; ++i) regs_ok = regs_ok && v.words[i] == vregs[i];
    for (size_t i = 0; i < 41; ++i) regs_ok = regs_ok && p.words[i] == pregs[i];
    check(regs_ok, "B1 register words copied exactly");
    check(v.words[52] == 0x190 && p.words[41] == 0x90, "B1 size words kept");
    check(v.words[53] == 0 && p.words[42] == 0, "B1 pointer words zeroed (not part of the key)");
    check(v.program == vp && p.program == pp, "B1 programs are the bytes after both struct parts");
    // the same pair with other struct tails (names, arrays) parses to the same stages
    std::vector<gfd::Shader> out2;
    check(unity::parse_blob(unity_fx::blob(vregs, vp, pregs, pp, 0x200, 3), out2) && out2.size() == 2 &&
              out2[0].words == v.words && out2[1].words == p.words && out2[0].program == vp && out2[1].program == pp,
          "B1 struct tail length does not change the stages");
}

void B2_blob_damage() {
    const auto vp = prog(0x40, 1), pp = prog(0x20, 9);
    const auto good = unity_fx::blob(unity_fx::vs_regs(), vp, ps_regs(), pp);
    const auto refused = [&](std::vector<uint8_t> b, const char* msg) {
        std::vector<gfd::Shader> out(1);
        check(!unity::parse_blob(b, out) && out.size() == 1, msg);
    };
    auto b = good;
    b[0] ^= 1;
    refused(b, "B2 wrong magic");
    b = good;
    b.push_back(0);
    refused(b, "B2 trailing byte (sizes must add up exactly)");
    b = good;
    b.pop_back();
    refused(b, "B2 one byte short");
    refused(std::vector<uint8_t>(good.begin(), good.begin() + 11), "B2 shorter than the blob header");
    b = unity_fx::blob(unity_fx::vs_regs(), prog(0x44, 1), ps_regs(), pp);
    refused(b, "B2 program size not a multiple of 8");
    b = unity_fx::blob(unity_fx::vs_regs(), {}, ps_regs(), pp);
    refused(b, "B2 empty vertex program");
    auto vr = unity_fx::vs_regs();
    vr[3] = 11;
    refused(unity_fx::blob(vr, vp, ps_regs(), pp), "B2 num_spi_vs_out_id > 10");
    vr = unity_fx::vs_regs();
    vr[16] = 33;
    refused(unity_fx::blob(vr, vp, ps_regs(), pp), "B2 num_sq_vtx_semantic > 32");
    refused(unity_fx::blob(unity_fx::vs_regs(), vp, ps_regs(33), pp), "B2 num_spi_ps_input_cntl > 32");
    // vertex part too short to hold the size + pointer words, otherwise self-consistent: 0xD4 bytes of part,
    // whose would-be size word is read from the pixel part (any value keeps it refused)
    {
        std::vector<uint8_t> s;
        unity_fx::be32(s, 0xCAFEEFAC);
        unity_fx::be32(s, 0xD4);
        const auto p = unity_fx::part(ps_regs(), 41, 0x20, 0);
        unity_fx::be32(s, static_cast<uint32_t>(p.size()));
        for (int i = 0; i < 0xD4 / 4; ++i) unity_fx::be32(s, 0);
        s.insert(s.end(), p.begin(), p.end());
        const auto vprog = prog(0x40, 1), pprog = prog(0x20, 9);
        s.insert(s.end(), vprog.begin(), vprog.end());
        s.insert(s.end(), pprog.begin(), pprog.end());
        refused(s, "B2 vertex part shorter than 54 words");
    }
    // part sizes that overflow 32 bits when added
    b = good;
    b[4] = 0xFF, b[5] = 0xFF, b[6] = 0xFF, b[7] = 0xF0;
    b[8] = 0xFF, b[9] = 0xFF, b[10] = 0xFF, b[11] = 0xF0;
    refused(b, "B2 huge part sizes");
    // a program size word that points past the end
    b = good;
    const size_t size_at = 12 + 52 * 4;
    b[size_at] = 0, b[size_at + 1] = 0, b[size_at + 2] = 0x10, b[size_at + 3] = 0;  // 0x1000: in cap, 8-aligned
    refused(b, "B2 vertex size word past the end");
    std::vector<gfd::Shader> out;
    check(unity::parse_blob(good, out) && out.size() == 2, "B2 the undamaged blob still parses");
}

void S1_script() {
    const auto b1 = unity_fx::blob(unity_fx::vs_regs(), prog(0x40, 1), ps_regs(), prog(0x20, 2));
    const auto b2 = unity_fx::blob(unity_fx::vs_regs(3), prog(0x48, 3), ps_regs(2), prog(0x28, 4));
    std::vector<gfd::Shader> out;
    unity::Stats st;
    unity::scan_script(unity_fx::script({b1, b2}), out, st);
    check(out.size() == 4 && st.programs == 4 && st.empty_programs == 2 && st.blobs == 2 && st.bad_programs == 0,
          "S1 two passes: two blobs, two empty fragment placeholders");
    check(out[0].index == 0 && out[1].index == 0 && out[2].index == 1 && out[3].index == 1,
          "S1 stage index = pipeline number");
    // damaged strings are counted and skipped, later ones still read
    std::vector<gfd::Shader> out2;
    unity::Stats st2;
    auto bad_blob = b1;
    bad_blob[1] ^= 0x10;
    const std::string extra = "\"!!CAFE\nmkpz\"\n\"!!CAFE\n" + unity_fx::nibbles(bad_blob) + "\"\n";
    unity::scan_script(unity_fx::script({b1}, extra) + unity_fx::script({b2}), out2, st2);
    check(out2.size() == 4 && st2.blobs == 2 && st2.bad_programs == 2 && st2.programs == 6,
          "S1 bad letters + bad magic skipped, the next shader still read");
    check(out2[2].index == 1, "S1 numbering continues over skipped strings");
    std::vector<gfd::Shader> out3;
    unity::Stats st3;
    unity::scan_script("x \"!!CAFE\nmkpo", out3, st3);
    check(out3.empty() && st3.programs == 1 && st3.bad_programs == 1, "S1 unterminated string = damage, no read past");
    unity::Stats st4;
    unity::scan_script("Shader \"x\" { SubProgram \"d3d9 \" { \"vs_2_0\" } }", out3, st4);
    check(out3.empty() && st4.programs == 0, "S1 other platforms' programs ignored");
}

void F1_file() {
    const auto b1 = unity_fx::blob(unity_fx::vs_regs(), prog(0x40, 1), ps_regs(), prog(0x20, 2));
    const auto b2 = unity_fx::blob(unity_fx::vs_regs(2), prog(0x50, 5), ps_regs(), prog(0x18, 6));
    for (const bool big : {true, false}) {
        for (const bool ids : {false, true}) {
            for (const bool tree : {false, true}) {
                unity_fx::FileOptions fo;
                fo.big = big;
                fo.big_ids = ids;
                fo.type_tree = tree;
                const auto f = unity_fx::file({{21, std::vector<uint8_t>(36, 0x11)},
                                               {48, unity_fx::shader_object("A", unity_fx::script({b1}), big)},
                                               {28, std::vector<uint8_t>(100, 0x22)},
                                               {48, unity_fx::shader_object("Bee", unity_fx::script({b2, b1}), big)}},
                                              fo);
                const auto r = unity::scan(source(f));
                char msg[160];
                std::snprintf(msg, sizeof msg, "F1 big=%d big_ids=%d tree=%d: read, 2 shaders, 3 pipelines", big, ids,
                              tree);
                check(r.serialized && r.error.empty() && r.format == 9 && r.unity_version == "4.3.7f1" &&
                          r.stats.objects == 4 && r.stats.shaders == 2 && r.stats.blobs == 3 &&
                          r.stats.empty_programs == 3 && r.stats.bad_programs == 0 && r.stats.bad_objects == 0 &&
                          r.shaders.size() == 6,
                      msg);
                check(r.shaders[0].program == prog(0x40, 1) && r.shaders[1].program == prog(0x20, 2) &&
                          r.shaders[2].program == prog(0x50, 5) && r.shaders[4].program == prog(0x40, 1) &&
                          r.shaders[4].index == 2,
                      "F1 object order, file-wide pipeline numbers");
            }
        }
    }
    // a serialized file without shaders: read, nothing found, no error
    const auto plain = unity_fx::file({{1, std::vector<uint8_t>(20, 0)}, {4, std::vector<uint8_t>(40, 0)}});
    const auto r = unity::scan(source(plain));
    check(r.serialized && r.error.empty() && r.shaders.empty() && r.stats.objects == 2, "F1 shader-less file is fine");
}

void R1_refusals() {
    const auto b1 = unity_fx::blob(unity_fx::vs_regs(), prog(0x40, 1), ps_regs(), prog(0x20, 2));
    const std::vector<unity_fx::Object> objs{{48, unity_fx::shader_object("A", unity_fx::script({b1}))}};
    for (const uint32_t format : {8u, 14u, 15u, 17u}) {
        unity_fx::FileOptions fo;
        fo.format = format;
        const auto r = unity::scan(source(unity_fx::file(objs, fo)));
        check(r.serialized && r.format == format && r.shaders.empty() &&
                  r.error.find("unsupported Unity serialized format " + std::to_string(format)) == 0,
              "R1 other serialized formats refused by number");
    }
    for (const char* v : {"5.0.1f1", "3.5.7f6", "2017.4.1f1", "x"}) {
        unity_fx::FileOptions fo;
        fo.version = v;
        const auto r = unity::scan(source(unity_fx::file(objs, fo)));
        check(r.serialized && r.shaders.empty() && r.error.find("unsupported Unity version") == 0,
              "R1 format 9 from another Unity major refused");
    }
    // not serialized files: no error at all
    for (const auto& junk : {std::vector<uint8_t>{}, std::vector<uint8_t>(19, 0), std::vector<uint8_t>(4096, 0),
                             std::vector<uint8_t>{'M', 'Z', 0x90, 0, 3, 0, 0, 0, 4, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0xB8, 0,
                                                  0, 0, 0, 0, 0, 0}}) {
        const auto r = unity::scan(source(junk));
        check(!r.serialized && r.error.empty() && r.shaders.empty(), "R1 other files are not serialized files");
    }
    auto f = unity_fx::file(objs);
    f.push_back(0);  // declared size != real size
    check(!unity::scan(source(f)).serialized, "R1 declared size must equal the file size");
    f = unity_fx::file(objs);
    f[17] = 1;
    check(!unity::scan(source(f)).serialized, "R1 reserved header bytes must be zero");
    f = unity_fx::file(objs);
    f[16] = 2;
    check(!unity::scan(source(f)).serialized, "R1 endianness byte is 0 or 1");
    unity::Source none;
    none.size = 100;
    check(!unity::scan(none).serialized, "R1 a source without a reader is skipped");
}

void X1_damage() {
    const auto b1 = unity_fx::blob(unity_fx::vs_regs(), prog(0x40, 1), ps_regs(), prog(0x20, 2));
    const auto shader = unity_fx::shader_object("A", unity_fx::script({b1}));
    const auto f = unity_fx::file({{48, shader}, {48, shader}});
    // object offset past the file
    {
        auto g = f;
        const size_t entry = 20 + 8 + 4 + 4 + 4;  // header, "4.3.7f1\0", platform, types, big-id flag
        const size_t count_at = entry;
        const size_t off_at = count_at + 4 + 4;
        g[off_at] = 0x7F;
        const auto r = unity::scan(source(g));
        check(r.error.empty() && r.stats.shaders == 2 && r.stats.bad_objects == 1 && r.stats.blobs == 1,
              "X1 object outside the file skipped, the other read");
        auto h = f;
        h[count_at] = 0x10;  // object count far beyond the table
        check(unity::scan(source(h)).error.find("object table") != std::string::npos, "X1 object count bounded");
    }
    // script length larger than the object
    {
        auto obj = shader;
        const size_t script_len_at = 8;  // after "A" + padding
        obj[script_len_at] = 0x10;
        const auto r = unity::scan(source(unity_fx::file({{48, obj}})));
        check(r.error.empty() && r.stats.bad_objects == 1 && r.shaders.empty(), "X1 script length bounded by the object");
    }
    // metadata size past the file is not a serialized file
    {
        auto g = f;
        g[0] = 0x7F;
        check(!unity::scan(source(g)).serialized, "X1 metadata size past the file: not a serialized file");
    }
    // repeated / overlapping object entries are read once (a hostile table cannot multiply the work)
    {
        auto g = f;
        const size_t e0 = 44, e1 = e0 + 20;  // entries: path id, offset, size, type, class+destroyed
        for (int i = 0; i < 8; ++i) g[e1 + 4 + i] = g[e0 + 4 + i];  // entry 1 = entry 0's range
        const auto r = unity::scan(source(g));
        check(r.error.empty() && r.stats.shaders == 2 && r.stats.blobs == 1 && r.stats.bad_objects == 1,
              "X1 a repeated object range is damage, read once");
        auto h = f;
        h[e1 + 4] = 0, h[e1 + 5] = 0, h[e1 + 6] = 0, h[e1 + 7] = 4;  // entry 1 starts 4 bytes into entry 0 (at 0)
        const auto r2 = unity::scan(source(h));
        check(r2.stats.bad_objects >= 1 && r2.stats.blobs <= 1, "X1 overlapping object ranges are damage");
    }
    // a short type tree is damage
    {
        unity_fx::FileOptions fo;
        fo.type_tree = true;
        auto g = unity_fx::file({{48, shader}}, fo);
        // child count of the root node -> huge
        const size_t root_children = 20 + 8 + 4 + 4 + 4 + 7 + 5 + 20;
        g[root_children] = 0x7F;
        const auto r = unity::scan(source(g));
        check(r.serialized && r.error.find("object table") != std::string::npos && r.shaders.empty(),
              "X1 damaged type tree refused");
    }
}

uint32_t lcg(uint32_t& x) {
    x = x * 1664525u + 1013904223u;
    return x >> 8;
}

void X2_sweeps() {
    const auto b1 = unity_fx::blob(unity_fx::vs_regs(), prog(0x40, 1), ps_regs(), prog(0x20, 2));
    const auto b2 = unity_fx::blob(unity_fx::vs_regs(2), prog(0x30, 3), ps_regs(), prog(0x10, 4));
    for (const bool tree : {false, true}) {
        unity_fx::FileOptions fo;
        fo.type_tree = tree;
        const auto f = unity_fx::file({{48, unity_fx::shader_object("A", unity_fx::script({b1, b2}))},
                                       {21, std::vector<uint8_t>(16, 3)},
                                       {48, unity_fx::shader_object("B", unity_fx::script({b2}))}},
                                      fo);
        const auto full = unity::scan(source(f));
        check(full.error.empty() && full.stats.blobs == 3, "X2 baseline");
        // every truncation, with the declared size patched so the reader goes past the header
        size_t at_most = 0;
        for (size_t n = 0; n < f.size(); ++n) {
            std::vector<uint8_t> g(f.begin(), f.begin() + static_cast<std::ptrdiff_t>(n));
            if (g.size() >= 8) {
                for (int i = 0; i < 4; ++i) g[4 + i] = static_cast<uint8_t>(n >> (24 - 8 * i));
            }
            const auto r = unity::scan(source(g));
            at_most = std::max(at_most, r.stats.blobs);
            if (r.stats.blobs > 3) check(false, "X2 truncation never invents pipelines");
        }
        check(at_most <= 3, "X2 truncation sweep");
        // a truncation inside the last Shader object loses it: reported, never silent
        {
            const size_t n = f.size() - 3;
            std::vector<uint8_t> g(f.begin(), f.begin() + static_cast<std::ptrdiff_t>(n));
            for (int i = 0; i < 4; ++i) g[4 + i] = static_cast<uint8_t>(n >> (24 - 8 * i));
            const auto r = unity::scan(source(g));
            check(r.error.empty() && r.stats.bad_objects == 1 && r.stats.blobs == 2,
                  "X2 a cut Shader object is counted as damage, the others read");
        }
        // random byte flips across the whole file
        uint32_t seed = tree ? 77 : 12345;
        for (int it = 0; it < 20000; ++it) {
            auto g = f;
            const int flips = 1 + static_cast<int>(lcg(seed) % 4);
            for (int k = 0; k < flips; ++k) g[lcg(seed) % g.size()] = static_cast<uint8_t>(lcg(seed));
            const auto r = unity::scan(source(g));
            for (const auto& s : r.shaders) {
                if (s.program.empty() || s.program.size() > unity::kMaxProgram) check(false, "X2 flip: program bounded");
            }
        }
        check(true, "X2 flip sweep");
    }
    // blob sweeps: every truncation fails cleanly, random flips never yield out-of-range shapes
    for (size_t n = 0; n < b1.size(); ++n) {
        std::vector<gfd::Shader> out;
        if (unity::parse_blob(std::span<const uint8_t>(b1.data(), n), out)) check(false, "X2 truncated blob refused");
    }
    uint32_t seed = 99;
    for (int it = 0; it < 50000; ++it) {
        auto g = b1;
        g[lcg(seed) % g.size()] = static_cast<uint8_t>(lcg(seed));
        std::vector<gfd::Shader> out;
        if (unity::parse_blob(g, out)) {
            if (out.size() != 2 || out[0].words.size() != 54 || out[1].words.size() != 43 ||
                out[0].words[3] > 10 || out[0].words[16] > 32 || out[1].words[4] > 32 ||
                out[0].program.size() + out[1].program.size() + 12 > g.size()) {
                check(false, "X2 blob flip: accepted shapes stay in range");
            }
        }
    }
    check(true, "X2 blob sweeps");
    // nibble text with random letters: never crashes, decode length = letters / 2
    for (int it = 0; it < 2000; ++it) {
        std::string s;
        const size_t n = lcg(seed) % 64;
        for (size_t i = 0; i < n; ++i) s.push_back(static_cast<char>("abcdefghijklmnop\nq\""[lcg(seed) % 19]));
        std::vector<gfd::Shader> out;
        unity::Stats st;
        unity::scan_script("\"!!CAFE" + s + "\"", out, st);
        if (!out.empty() || st.programs != 1) check(false, "X2 random text never decodes into a pipeline");
    }
    check(true, "X2 text sweep");
}

}  // namespace

int main() {
    N1_nibbles();
    B1_blob();
    B2_blob_damage();
    S1_script();
    F1_file();
    R1_refusals();
    X1_damage();
    X2_sweeps();
    std::printf("unity_assets_test: %d checks passed\n", g_checks);
    return 0;
}
