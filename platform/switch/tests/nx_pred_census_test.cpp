// nxpredgate: uniform-predicate census (nx/pred_census.h), synthetic table + uniform bytes.
#include "nx/pred_census.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static void require(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); }
}

static void put_i(std::vector<uint8_t>& b, uint32_t off, int32_t v) { std::memcpy(b.data() + off, &v, 4); }
static void put_f(std::vector<uint8_t>& b, uint32_t off, float v) { std::memcpy(b.data() + off, &v, 4); }

int main() {
    using namespace nwii::nx::predcensus;
    require(enabled_from_env("1") && !enabled_from_env("0") && !enabled_from_env(nullptr) && !enabled_from_env("2"), "word");

    // b[] starts at 4096 (vec4 c[256] first): b[4].z = 4096 + 4*16 + 8 = 4168, b[13].x = 4304, b[40].z = 4744
    const std::string text =
        "# nxpred v1\n"
        "e208a5368ca53247\t0\t4168\ti\tge\t00000002\tpred13_0\n"
        "e208a5368ca53247\t1\t4168\ti\tge\t00000003\tpred19_0\n"
        "e208a5368ca53247\t2\t4304\ti\teq\t00000000\tpred83_0\n"
        "e208a5368ca53247\t3\t4744\tf\tne\t00000000\tpred90_0\n"
        "e208a5368ca53247\t4\t4304\tu\tgt\t00000001\tpred91_0\n"
        "\n"
        "00000000000000aa\t0\t16\tf\teq\t3f800000\tpred1_0\n"
        "00000000000000aa\t2\t16\tf\teq\t3f800000\tpred2_0\n"   // index gap: the whole hash is bad
        "zz\t0\t16\tf\teq\t3f800000\tp\n"                        // bad hash
        "00000000000000bb\t0\t18\ti\teq\t00000000\tp\n"          // unaligned offset: bad
        "00000000000000bb\t0\t16\tx\teq\t00000000\tp\n";         // bad kind
    const Table t = parse(text);
    require(t.lines == 10 && t.bad == 5, "parse counts");
    const auto* e = t.find(0xe208a5368ca53247ull);
    require(e && e->size() == 5 && (*e)[2].off == 4304 && (*e)[3].kind == Kind::f32 && (*e)[4].op == Op::gt, "parse e208");
    require(!t.find(0xaa) && !t.find(0xbb) && !t.find(0x1234), "parse others");
    {   // lines sorted as text (the pack merge): index 10 before 2; order restored by index
        std::string sorted;
        for (unsigned i : {0u, 1u, 10u, 11u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u})
            sorted += format_line("00000000000000cc", i, Pred{4096 + 4 * i, Kind::i32, Op::eq, i}, "p");
        const Table s = parse(sorted);
        require(s.bad == 0 && s.find(0xcc) && s.find(0xcc)->size() == 12 && (*s.find(0xcc))[10].k == 10 &&
                    (*s.find(0xcc))[2].off == 4104,
                "index order");
        const Table dup = parse(sorted + format_line("00000000000000cc", 3, Pred{}, "p"));
        require(dup.bad == 1 && dup.find(0xcc)->size() == 12, "duplicate index counted");
    }

    // the format the tool writes parses back to the same predicate
    {
        const Pred p{4168, Kind::i32, Op::ge, 2};
        const Table r = parse(format_line("e208a5368ca53247", 0, p, "pred13_0"));
        require(r.bad == 0 && r.find(0xe208a5368ca53247ull) && (*r.find(0xe208a5368ca53247ull))[0].k == 2 &&
                    (*r.find(0xe208a5368ca53247ull))[0].op == Op::ge,
                "format round trip");
        require(mirrored(Op::lt) == Op::gt && mirrored(Op::ge) == Op::le && mirrored(Op::ne) == Op::ne, "mirror");
    }

    // evaluation on uniform bytes
    std::vector<uint8_t> u(4096 + 46 * 16, 0);
    put_i(u, 4168, 3);       // b[4].z = 3 (as int bits)
    put_i(u, 4304, 0);       // b[13].x = 0
    put_f(u, 4744, 0.5f);    // b[40].z = 0.5
    const uint32_t len = uint32_t(u.size());
    require(eval((*e)[0], u.data(), len) && eval((*e)[1], u.data(), len) && eval((*e)[2], u.data(), len), "eval true");
    require(eval((*e)[3], u.data(), len) && !eval((*e)[4], u.data(), len), "eval f / u");
    require(vector_of(*e, u.data(), len) == 0b01111, "vector");
    put_i(u, 4304, -1);      // 0xffffffff: int -1 (== 0 false), uint 4294967295 (> 1 true)
    require(vector_of(*e, u.data(), len) == 0b11011, "signed vs unsigned");
    {
        float nan;
        const uint32_t qnan = 0x7fc00000u;
        std::memcpy(&nan, &qnan, 4);
        put_f(u, 4744, nan);
        require(eval((*e)[3], u.data(), len), "NaN != 0 is true");
        const Pred eqnan{4744, Kind::f32, Op::eq, 0x7fc00000u};
        require(!eval(eqnan, u.data(), len), "NaN == NaN is false");
    }
    // past the bound size reads 0: b[4].z >= 2 false, b[13].x == 0 true
    require(!eval((*e)[0], u.data(), 4100) && eval((*e)[2], u.data(), 4100) && eval((*e)[2], nullptr, 0), "past end = 0");

    // census: counts per (shader, vector), report top vectors with bits in table order
    {
        Census c;
        require(c.empty(), "empty");
        for (int i = 0; i < 70; ++i) c.note(0xe208a5368ca53247ull, 5, 0b01111);
        for (int i = 0; i < 20; ++i) c.note(0xe208a5368ca53247ull, 5, 0b00001);
        for (int i = 0; i < 5; ++i) c.note(0xe208a5368ca53247ull, 5, 0b00000);
        for (int i = 0; i < 3; ++i) c.note(0xe208a5368ca53247ull, 5, 0b11111);
        for (int i = 0; i < 2; ++i) c.note(0xe208a5368ca53247ull, 5, 0b10000);
        c.note(0xaa, 1, 1);
        c.note_no_ubo(0xaa);
        c.note_untabled();
        c.note_untabled();
        require(c.draws() == 102, "draws");
        const auto r = c.report(8, 4);
        require(r.size() == 3, "report lines");
        require(r[0] == "shaders=2 draws=102 untabled=2 no_ubo=1", "summary line");
        require(r[1] == "fs=e208a5368ca53247 n=5 draws=100 vecs=5 cover4=98.0% top=11110:70,10000:20,00000:5,11111:3",
                "shader line");
        require(r[2].find("fs=00000000000000aa n=1 draws=1 vecs=1 cover4=100.0% no_ubo=1 top=1:1") == 0, "small line");
        require(c.report(1, 2).size() == 2 && c.report(1, 2)[1].find("top=11110:70,10000:20") != std::string::npos,
                "top limits");
        c.reset();
        require(c.empty() && c.report(8, 4).size() == 1, "reset");
    }
    // variants: list parse, window from plain / sparse pushes, vector equal to the direct evaluation
    {
        const VariantList vl = parse_variants("e208a5368ca53247\t11110\n"
                                              "e208a5368ca53247\t00000\n"
                                              "e208a5368ca53247\t11110\n"   // duplicate: bad
                                              "e208a5368ca53247\t11x10\n"   // bad bits
                                              "short\t1\n");
        require(vl.lines == 5 && vl.bad == 3 && vl.find(0xe208a5368ca53247ull) &&
                    vl.find(0xe208a5368ca53247ull)->size() == 2 && (*vl.find(0xe208a5368ca53247ull))[0].vec == 0b01111,
                "variant list");
        Window w;
        require(w.set_range(t) && w.lo == 4168 && w.hi == 4748, "window range = table offsets");
        std::vector<uint8_t> v(5000, 0);
        put_i(v, 4168, 5);
        put_i(v, 4304, 0);
        put_f(v, 4744, 2.0f);
        w.from_plain(v.data(), uint32_t(v.size()));
        require(w.valid && w.vector(*e) == vector_of(*e, v.data(), uint32_t(v.size())), "plain window = direct");
        w.from_plain(v.data(), 4200);  // trimmed: b[13].x / b[40].z past the end read 0
        require(w.vector(*e) == vector_of(*e, v.data(), 4200), "trimmed window");
        // sparse: head 0..4300, hole 4300..4700 (zeroed), tail 4700..4800
        w.from_sparse(v.data(), 4300, true, 4800, v.data() + 4700, 4700, 100);
        std::vector<uint8_t> z = v;
        std::fill(z.begin() + 4300, z.begin() + 4700, 0);
        require(w.valid && w.vector(*e) == vector_of(*e, z.data(), 4800), "sparse zero hole");
        w.from_sparse(v.data(), 4300, false, 4800, v.data() + 4700, 4700, 100);
        require(!w.valid, "sparse stale hole in the window: unknown");
        w.from_sparse(v.data(), 4800, false, 4800, nullptr, 0, 0);  // no hole inside the window
        require(w.valid && w.vector(*e) == vector_of(*e, v.data(), 4800), "sparse head only");
        Table big;
        big.by_hash[1] = {Pred{0, Kind::i32, Op::eq, 0}, Pred{8000, Kind::i32, Op::eq, 0}};
        Window w2;
        require(!w2.set_range(big), "window too wide refused");
    }
    // setup: the table is parsed for the census, the variants, and both (best35: census+variants lost the table)
    {
        const std::string vtext = "e208a5368ca53247\t11110\n";
        for (int c = 0; c < 2; ++c) {
            for (int v = 0; v < 2; ++v) {
                const Setup st = setup(c != 0, v != 0, text, vtext);
                require(st.census == (c != 0), "setup census flag");
                require(st.table.by_hash.empty() == (c == 0 && v == 0), "setup table parsed when either word is on");
                require(st.variants_on == (v != 0), "setup variants on with census on or off");
                if (v) require(st.range_ok && st.lo == 4168 && st.hi > st.lo && st.variants.by_hash.size() == 1,
                               "setup window + list");
            }
        }
        require(!setup(false, true, "", vtext).variants_on, "setup: no table, no variants");
        require(!setup(true, true, text, "").variants_on, "setup: no list, no variants");
    }
    std::printf("nx_pred_census_test: ok\n");
    return 0;
}
