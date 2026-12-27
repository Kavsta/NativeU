// GFAC / GFCP reader tests on synthetic archives (support/gfac_builder.h; no game data).

#include "runtime/gfac.h"
#include "support/gfac_builder.h"

#include <cstdio>
#include <cstdlib>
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

std::vector<uint8_t> text(const std::string& s) { return {s.begin(), s.end()}; }

std::vector<uint8_t> pattern(size_t n, uint32_t seed) {
    std::vector<uint8_t> v(n);
    uint32_t x = seed;
    for (size_t i = 0; i < n; ++i) {
        x = x * 1103515245u + 12345u;
        // few distinct values + runs: lots of repeated pairs, so nested pair codes appear
        v[i] = static_cast<uint8_t>((i % 7 < 4) ? 'a' + (i % 3) : (x >> 16) % 5);
    }
    return v;
}

void B1_literal_and_pair_blocks() {
    // hand-written block: code 0x80 = ('A','B'), code 0x81 = (0x80, 0x80); everything else literal
    std::vector<uint8_t> s{0xFF, 'A', 'B', 0x00, 0x80, 0x80, 0xFD, 0x00, 0x04, 0x80, 'C', 0x81, 'D'};
    // 0xFF: skip 128 literals, entry for 0x80; 0x00: entry for 0x81; 0xFD: skip 126 -> 256
    const auto out = gfac::bpe_decompress(s, 8);
    check(out && std::string(out->begin(), out->end()) == "ABCABABD", "B1 pair and nested pair expand");
    check(!gfac::bpe_decompress(s, 9), "B1 stream shorter than the declared size is damage");
    check(!gfac::bpe_decompress(s, 7), "B1 stream longer than the declared size is damage");
    const auto raw = text("hello hello hello world, hello hello");
    const auto enc = gfac_fx::bpe(raw, 6);
    check(enc.size() < raw.size() + 8, "B1 builder encodes with pairs");
    const auto dec = gfac::bpe_decompress(enc, raw.size());
    check(dec && *dec == raw, "B1 builder stream round-trips");
}

void B2_many_blocks_and_nesting() {
    const auto raw = pattern(20000, 7);
    const auto enc = gfac_fx::bpe(raw, 40, 3000);  // 7 blocks, deep pair chains
    const auto dec = gfac::bpe_decompress(enc, raw.size());
    check(dec && *dec == raw, "B2 multi-block stream with nested pairs round-trips");
    check(enc.size() < raw.size(), "B2 compressed");
}

void B3_damage() {
    // cyclic table: 0x80 -> (0x81, x), 0x81 -> (0x80, x): expansion never ends
    std::vector<uint8_t> cyc{0xFF, 0x81, 'x', 0x00, 0x80, 'x', 0xFD, 0x00, 0x01, 0x80};
    check(!gfac::bpe_decompress(cyc, 1000), "B3 cyclic pair table rejected");
    const auto raw = pattern(5000, 3);
    auto enc = gfac_fx::bpe(raw, 20, 1000);
    for (size_t cut : {size_t{0}, size_t{1}, enc.size() / 2, enc.size() - 1}) {
        check(!gfac::bpe_decompress(std::span<const uint8_t>(enc.data(), cut), raw.size()),
              "B3 truncated stream rejected");
    }
    std::vector<uint8_t> over{0xFF, 0x80, 0xFF};  // skips past 256 codes
    check(!gfac::bpe_decompress(over, 1), "B3 table running past 256 codes rejected");
    check(gfac::bpe_decompress({}, 0).has_value(), "B3 empty output needs no input");
}

void A1_archives() {
    const std::vector<gfac_fx::Member> members{{"one.bin", text("first member payload, first member")},
                                               {"two.bfres", pattern(3000, 9)},
                                               {"", text("unnamed")}};
    for (bool compressed : {true, false}) {
        const auto file = gfac_fx::archive(members, compressed);
        check(gfac::is_gfac(file), "A1 magic");
        const auto r = gfac::parse(file);
        check(r.archive.has_value(), "A1 parses");
        const auto& a = *r.archive;
        check(a.compressed == compressed && a.method == (compressed ? 1u : 0u) && a.data_offset == 0x2000,
              "A1 header fields");
        check(a.members.size() == 3 && a.members[0].name == "one.bin" && a.members[1].name == "two.bfres" &&
                  a.members[2].name.empty() && a.members[1].name_hash == 0x1235,
              "A1 member table and names (the last entry carries the end bit)");
        for (size_t i = 0; i < members.size(); ++i) {
            const auto b = gfac::member_bytes(a, a.members[i]);
            check(std::vector<uint8_t>(b.begin(), b.end()) == members[i].bytes, "A1 member bytes");
        }
        gfac::Member bad = a.members[0];
        bad.offset = 0x10;
        check(gfac::member_bytes(a, bad).empty(), "A1 member before the data offset is empty");
        bad.offset = a.data_offset + static_cast<uint32_t>(a.data.size());
        bad.size = 1;
        check(gfac::member_bytes(a, bad).empty(), "A1 member past the image is empty");
    }
    const auto big = gfac_fx::archive(members, true, 0x8000);
    const auto rb = gfac::parse(big);
    check(rb.archive && rb.archive->data_offset == 0x8000 &&
              gfac::member_bytes(*rb.archive, rb.archive->members[0]).size() == members[0].bytes.size(),
          "A1 larger data offset");
}

void A2_bad_archives() {
    const std::vector<gfac_fx::Member> members{{"m", pattern(500, 1)}};
    const auto good = gfac_fx::archive(members);
    check(!gfac::parse(std::span<const uint8_t>(good.data(), 0x20)).archive, "A2 short header");
    auto f = good;
    f[0] = 'X';
    check(!gfac::parse(f).archive && !gfac::is_gfac(f), "A2 bad magic");
    f = good;
    f[5] = 2;  // version 0x0201
    check(!gfac::parse(f).archive, "A2 unknown version");
    f = good;
    gfac_fx::le32(f, 0x2C, 100000);
    check(!gfac::parse(f).archive, "A2 file table count past the data offset");
    f = good;
    gfac_fx::le32(f, 0x2000 + 8, 2);  // GFCP method 2
    const auto r = gfac::parse(f);
    check(!r.archive && r.error.find("method") != std::string::npos, "A2 unknown GFCP method reported");
    f = good;
    gfac_fx::le32(f, 0x2000 + 0x0C, 600);  // declared size larger than the stream yields
    check(!gfac::parse(f).archive, "A2 declared size mismatch is damage");
    f = good;
    f.resize(f.size() - 10);
    check(!gfac::parse(f).archive, "A2 truncated file");
    check(!gfac::parse(good, 100).archive, "A2 output cap");
    f = good;
    gfac_fx::le32(f, 0x08, 7);
    check(!gfac::parse(f).archive, "A2 unknown compression flag");
}

}  // namespace

int main() {
    B1_literal_and_pair_blocks();
    B2_many_blocks_and_nesting();
    B3_damage();
    A1_archives();
    A2_bad_archives();
    std::printf("gfac_test: %d checks passed\n", g_checks);
    return 0;
}
