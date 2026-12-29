// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base, base/cpuprof; licence TBD by USER) yexp_prof_text.h: the sampler's binary file as text.
// Run by tools/swhdbase/test_prof_text.sh; with a directory argument it also leaves sample.bin / sample.txt there for
// the Python side's round trip.
#include "yexp/yexp_prof_text.h"

#include <string>
#include <vector>

static int g_failures = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

namespace t = yexp_prof_text;

static std::string record(uint32_t thread, const std::vector<uint64_t>& frames) {
    std::string s;
    const uint32_t n = uint32_t(frames.size());
    s.append(reinterpret_cast<const char*>(&thread), 4);
    s.append(reinterpret_cast<const char*>(&n), 4);
    s.append(reinterpret_cast<const char*>(frames.data()), 8 * frames.size());
    return s;
}
// bytes -> text through real FILE handles (the console path); ok and the record count come back too
static std::string convert(const std::string& bin, bool* ok, uint64_t* records) {
    FILE* in = tmpfile();
    FILE* out = tmpfile();
    fwrite(bin.data(), 1, bin.size(), in);
    rewind(in);
    *ok = t::to_text(in, out, records);
    std::string text;
    rewind(out);
    char buf[4096];
    for (size_t n; (n = fread(buf, 1, sizeof buf, out)) > 0;) text.append(buf, n);
    fclose(in);
    fclose(out);
    return text;
}

int main(int argc, char** argv) {
    const uint64_t base = 0x8500000ull;
    bool ok = false;
    uint64_t n = 0;
    {  // frame forms
        char b[32];
        t::frame_text(b, sizeof b, base + 0xAF3C50, base);
        CHECK(std::string(b) == "af3c50");
        t::frame_text(b, sizeof b, base, base);
        CHECK(std::string(b) == "0");
        t::frame_text(b, sizeof b, base + 0xFFFFFFFFull, base);
        CHECK(std::string(b) == "ffffffff");
        t::frame_text(b, sizeof b, base + 0x100000000ull, base);  // past the window: whole
        CHECK(std::string(b) == "x108500000");
        t::frame_text(b, sizeof b, base - 1, base);  // below the base: whole
        CHECK(std::string(b) == "x84fffff");
        t::frame_text(b, sizeof b, t::kGuestTag | 0x02C0EEC4ull, base);
        CHECK(std::string(b) == "g2c0eec4");
        t::frame_text(b, sizeof b, 0xFFFFFFFFFFFFFFFFull & ~t::kGuestTag, base);
        CHECK(std::string(b) == "x7fffffffffffffff");
    }
    std::string bin = "WWHDSAMP1 3\ngame\nrender\n{SYS Thread Def\nbase 8500000\n";
    bin += record(0, {base + 0x1234, base + 0x40, t::kGuestTag | 0x02BF3B64ull});
    bin += record(2, {});
    bin += record(1, {0x7100001000ull, base + 0xAB54A0});
    bin += record(0xFFFFFFFEu, {1, 2, 3, 4});  // a hitch marker record
    const std::string want = "YEXPPROFT1 3\ngame\nrender\n{SYS Thread Def\nbase 8500000\n"
                             "0 1234 40 g2bf3b64\n2\n1 x7100001000 ab54a0\n4294967294 x1 x2 x3 x4\n";
    const std::string text = convert(bin, &ok, &n);
    CHECK(ok);
    CHECK(n == 4);
    CHECK(text == want);
    {  // a record cut off at the end (the sampler still writing): dropped, the rest kept
        const std::string cut = bin + record(1, {base + 8, base + 16}).substr(0, 12);
        CHECK(convert(cut, &ok, &n) == want);
        CHECK(ok);
        CHECK(n == 4);
        const std::string head = bin + std::string("\x01\x00", 2);
        CHECK(convert(head, &ok, &n) == want);
        CHECK(ok);
    }
    {  // the longest record goes through; one frame more is a damaged file
        std::vector<uint64_t> f(t::kMaxFrames, base + 4);
        convert("WWHDSAMP1 0\nbase 8500000\n" + record(0, f), &ok, &n);
        CHECK(ok);
        CHECK(n == 1);
        f.push_back(base + 4);
        convert("WWHDSAMP1 0\nbase 8500000\n" + record(0, f), &ok, &n);
        CHECK(!ok);
        CHECK(n == 0);
    }
    {  // headers that are not the sampler's
        convert("WWHDSAMP2 1\ngame\nbase 0\n", &ok, &n);
        CHECK(!ok);
        convert("WWHDSAMP1 2\ngame\nbase 8500000\n", &ok, &n);  // one tag short: "base" read as a tag, then no base
        CHECK(!ok);
        convert("WWHDSAMP1 1\ngame\nbass 8500000\n", &ok, &n);
        CHECK(!ok);
        convert("", &ok, &n);
        CHECK(!ok);
        convert("WWHDSAMP1 -1\nbase 0\n", &ok, &n);
        CHECK(!ok);
        convert("WWHDSAMP1 0\nbase 8500000\n", &ok, &n);  // no samples yet: a valid empty file
        CHECK(ok);
        CHECK(n == 0);
    }
    {  // (base/p7) the hitch writer's form: the header once (header_to_text), then whole-record chunks (chunk_to_text)
        FILE* in = tmpfile();
        FILE* out = tmpfile();
        const std::string head = "WWHDSAMP1 3\ngame\nrender\n{SYS Thread Def\nbase 8500000\n";
        fwrite(head.data(), 1, head.size(), in);
        rewind(in);
        uint64_t b = 0, recs = 7;
        CHECK(t::header_to_text(in, out, &b));
        CHECK(b == base);
        const std::string body = bin.substr(head.size());
        // in two chunks split at a record boundary (the first record is 8 + 3 * 8 bytes)
        CHECK(t::chunk_to_text(reinterpret_cast<const uint8_t*>(body.data()), 32, out, b, &recs));
        CHECK(recs == 8);  // (added to)
        CHECK(t::chunk_to_text(reinterpret_cast<const uint8_t*>(body.data()) + 32, body.size() - 32, out, b, &recs));
        CHECK(recs == 11);
        CHECK(t::chunk_to_text(nullptr, 0, out, b, &recs));  // an empty chunk: nothing
        CHECK(recs == 11);
        std::string got;
        rewind(out);
        char buf[4096];
        for (size_t k; (k = fread(buf, 1, sizeof buf, out)) > 0;) got.append(buf, k);
        CHECK(got == want);
        // damaged chunks: a cut record, a cut head, a count over the cap
        const std::string r1 = record(1, {base + 8, base + 16});
        CHECK(!t::chunk_to_text(reinterpret_cast<const uint8_t*>(r1.data()), r1.size() - 1, out, b, nullptr));
        CHECK(!t::chunk_to_text(reinterpret_cast<const uint8_t*>(r1.data()), 7, out, b, nullptr));
        std::vector<uint64_t> f(t::kMaxFrames, base + 4);
        const std::string full = record(0, f);
        CHECK(t::chunk_to_text(reinterpret_cast<const uint8_t*>(full.data()), full.size(), out, b, nullptr));
        f.push_back(base + 4);
        const std::string over = record(0, f);
        CHECK(!t::chunk_to_text(reinterpret_cast<const uint8_t*>(over.data()), over.size(), out, b, nullptr));
        fclose(in);
        fclose(out);
        FILE* bad = tmpfile();
        FILE* o2 = tmpfile();
        fputs("WWHDSAMP1 1\ngame\nbass 1\n", bad);
        rewind(bad);
        CHECK(!t::header_to_text(bad, o2, &b));
        fclose(bad);
        fclose(o2);
    }
    if (argc > 1) {
        const std::string dir = argv[1];
        FILE* f = fopen((dir + "/sample.bin").c_str(), "wb");
        fwrite(bin.data(), 1, bin.size(), f);
        fclose(f);
        f = fopen((dir + "/sample.txt").c_str(), "w");
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
    }
    std::printf("test_prof_text: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
