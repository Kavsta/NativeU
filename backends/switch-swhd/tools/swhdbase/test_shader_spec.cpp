// SPDX-License-Identifier: MPL-2.0
// (swhd-base yexpshspec) Host unit tests of runtime/src/gfx/deko/shader_spec.h (YEXP_SHADER_SPEC), synthetic data.
#include "shader_spec.h"

#include <cstdio>

static int g_fail = 0, g_pass = 0;
#define REQ(c, ...)                             \
    do {                                        \
        if (c) {                                \
            g_pass++;                           \
        } else {                                \
            g_fail++;                           \
            printf("FAIL line %d: ", __LINE__); \
            printf(__VA_ARGS__);                \
            printf("\n");                       \
        }                                       \
    } while (0)

using namespace gfxdk::shspec;

static void t_match() {
    std::vector<Word> w;
    REQ(parse_match("1:680=40000000", &w) && w.size() == 1 && w[0].slot == 1 && w[0].offset == 680 &&
            w[0].value == 0x40000000u, "one word");
    REQ(parse_match("1:4=FFFFFFFF,3:1276=3f800000", &w) && w.size() == 2 && w[0].value == 0xFFFFFFFFu &&
            w[1].slot == 3 && w[1].offset == 1276, "two words, upper-case hex");
    REQ(parse_match("15:65532=0", &w) && w[0].slot == 15 && w[0].offset == 65532 && w[0].value == 0, "the limits");
    REQ(!parse_match("16:0=0", &w), "slot 16 refused");
    REQ(!parse_match("1:65536=0", &w), "offset past 64 KiB refused");
    REQ(!parse_match("1:6=0", &w), "unaligned offset refused");
    REQ(!parse_match("1:4=100000000", &w), "a value over 32 bits refused");
    REQ(!parse_match("1:4=3f80000g", &w), "bad hex refused");
    REQ(!parse_match("1:4=", &w), "empty value refused");
    REQ(!parse_match("", &w), "empty list refused");
    REQ(!parse_match("1:4=0,", &w), "trailing comma refused");
    REQ(!parse_match("1:4=0,1:4=1", &w), "the same word twice refused");
    REQ(!parse_match("1=4:0", &w), "= before : refused");
    REQ(!parse_match("x:4=0", &w), "non-decimal slot refused");
    REQ(!parse_match("-1:4=0", &w), "negative slot refused");
    REQ(!parse_match("1:2<=0", &w), "a non-digit in the offset refused (2*10 + '<'-'0' would read as 32)");
    REQ(parse_match("1:4=0,2:4=0", &w) && w.size() == 2, "same offset, other slot: two words");
}

static void t_table() {
    Table t;
    std::string err;
    const std::string text =
        "# shspec1 header\n"
        "\n"
        "8eb396ea38dd0924\t0123456789abcdef\t1:680=40000000,5:4=0\r\n"
        "8eb396ea38dd0924\tfedcba9876543210\t1:680=3f800000\n"
        "e5c184248c3374b1\t1111111111111111\t3:736=40800000";
    REQ(parse_table(text, &t, &err), "good table: %s", err.c_str());
    REQ(t.variants == 3 && t.byPs.size() == 2, "3 variants, 2 shaders");
    const auto& v = t.byPs[0x8eb396ea38dd0924ull];
    REQ(v.size() == 2 && v[0].hash == 0x0123456789abcdefull && v[1].hash == 0xfedcba9876543210ull, "file order kept");
    REQ(v[0].words.size() == 2 && v[0].words[1].slot == 5, "CRLF line parsed");
    REQ(!parse_table("8eb396ea38dd0924\t0123456789abcdef\n", &t, &err) && t.variants == 0 && t.byPs.empty(),
        "missing match column: whole table refused and emptied");
    REQ(err.find("line 1") != std::string::npos, "error names the line");
    REQ(!parse_table("8eb396ea38dd0924\t8eb396ea38dd0924\t1:4=0\n", &t, &err), "variant == stock hash refused");
    REQ(!parse_table("good\t0123456789abcdef\t1:4=0\n", &t, &err), "bad ps hash refused");
    REQ(!parse_table("8eb396ea38dd0924\t0123456789abcdef\t1:4=0\textra\n", &t, &err), "a fourth column refused");
    REQ(!parse_table("8eb396ea38dd0924\t0123456789abcdef0\t1:4=0\n", &t, &err), "17-digit hash refused");
    REQ(!parse_table("a\t1\t1:4=0\n8eb396ea38dd0924\t0123456789abcdef\t1:6=0\n", &t, &err) && t.variants == 0,
        "a bad later line empties the table");
    REQ(parse_table("", &t, &err) && t.variants == 0, "empty text: empty table");
}

static void t_select() {
    std::vector<Variant> vs(2);
    vs[0].hash = 1;
    vs[0].words = {{1, 680, 0x40000000u}, {5, 4, 0}};
    vs[1].hash = 2;
    vs[1].words = {{1, 680, 0x3f800000u}};
    uint32_t mem[2][1024] = {};
    auto rd = [&](uint8_t slot, uint32_t off, uint32_t* out) {
        if (slot != 1 && slot != 5) return false;
        *out = mem[slot == 5][off / 4];
        return true;
    };
    REQ(select(vs, rd) == -1, "no match: stock");
    mem[0][170] = 0x40000000u;
    REQ(select(vs, rd) == 0, "all words of the first equal");
    mem[1][1] = 1;
    REQ(select(vs, rd) == -1, "one word differs: not taken");
    mem[0][170] = 0x3f800000u;
    REQ(select(vs, rd) == 1, "second variant");
    auto none = [](uint8_t, uint32_t, uint32_t*) { return false; };
    REQ(select(vs, none) == -1, "unreadable word: stock");
    std::vector<Variant> both = {vs[1], vs[1]};
    both[1].hash = 3;
    REQ(select(both, rd) == 0, "first match wins");
    REQ(select(std::vector<Variant>{}, rd) == -1, "no variants");
}

static void t_word_at() {
    uint8_t data[8] = {0x00, 0x00, 0x80, 0x3f, 0x11, 0x22, 0x33, 0x44};
    uint32_t v = 7;
    REQ(word_at(data, 8, 256, 0, &v) && v == 0x3f800000u, "little-endian word");
    REQ(word_at(data, 8, 256, 4, &v) && v == 0x44332211u, "second word");
    REQ(word_at(data, 6, 256, 4, &v) && v == 0x00002211u, "bytes past the data read 0");
    REQ(word_at(data, 8, 256, 8, &v) && v == 0, "past the data, inside the bound: 0");
    REQ(word_at(nullptr, 0, 256, 252, &v) && v == 0, "no data: zeros");
    REQ(!word_at(data, 8, 256, 253, &v), "word crosses the bound: refused");
    REQ(!word_at(data, 8, 256, 256, &v), "past the bound: refused");
}

static void t_enabled() {
    REQ(!enabled(nullptr) && !enabled("") && !enabled("0"), "off forms");
    REQ(enabled("1"), "1 on");
    REQ(!enabled("10") && !enabled("yes") && !enabled("2"), "other values off");
}

int main() {
    t_match();
    t_table();
    t_select();
    t_word_at();
    t_enabled();
    printf("test_shader_spec: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
