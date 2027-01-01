// SPDX-License-Identifier: MPL-2.0
// (yexpshbench) Host unit tests of runtime/src/gfx/deko/shcap.h (YEXP_SHADER_CAPTURE format and words) and
// tools/swhdbase/shbench/shbench.h (the bench's pure parts). Synthetic data only.
#include "shbench/shbench.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const char* what) {
    g_checks++;
    if (!ok) {
        g_fail++;
        std::printf("FAIL: %s\n", what);
    }
}
#define CHECK(x) check((x), #x)

using namespace shcap;

static void test_xxh64() {
    // reference values of XXH64 (seed 0)
    CHECK(xxh64("", 0) == 0xEF46DB3751D8E999ull);
    CHECK(xxh64("a", 1) == 0xD24EC4F1A98C6E5Bull);
    const char* s = "Nobody inspects the spammish repetition";
    CHECK(xxh64(s, std::strlen(s)) == 0xFBCEA83C8A378BF1ull);
    CHECK(blob_hash(1, "x", 1) != blob_hash(2, "x", 1));
}

static void test_words() {
    Config c = parse(nullptr, nullptr, nullptr, nullptr, nullptr);
    CHECK(!c.on && c.error.empty());
    c = parse("0", nullptr, nullptr, nullptr, nullptr);
    CHECK(!c.on);
    c = parse("8eb396ea,ed590df5a1b2c3d4", "6", "100-400", "10", "64");
    CHECK(c.on && c.hashes.size() == 2 && c.n == 6 && c.first == 100 && c.last == 400 && c.every == 10 &&
          c.max_bytes == (64ull << 20));
    CHECK(wanted(c, 0x8eb396ea00000000ull) && wanted(c, 0x8eb396eaffffffffull) && !wanted(c, 0x8eb396eb00000000ull));
    CHECK(wanted(c, 0xed590df5a1b2c3d4ull) && !wanted(c, 0xed590df5a1b2c3d5ull));
    CHECK(capture_frame(c, 100) && capture_frame(c, 110) && !capture_frame(c, 105) && capture_frame(c, 400) &&
          !capture_frame(c, 410) && !capture_frame(c, 99) && !capture_frame(c, 90));
    c = parse("all", "0", "50-", "0", "x");
    CHECK(c.on && c.all && c.n == 4 && c.every == 30 && c.first == 50 && c.last == ~0ull && c.max_bytes == (512ull << 20));
    CHECK(wanted(c, 123) && capture_frame(c, 50) && capture_frame(c, 80) && !capture_frame(c, 81));
    c = parse("12", nullptr, "7", nullptr, nullptr);
    CHECK(c.on && c.first == 7 && c.last == 7 && capture_frame(c, 7) && !capture_frame(c, 8));
    // bad lists or windows: off, with a reason
    for (const char* bad : {"xyz", "12,,34", "0123456789abcdef0", ",", "8eb396ea,"}) {
        c = parse(bad, nullptr, nullptr, nullptr, nullptr);
        CHECK(!c.on && !c.error.empty());
    }
    for (const char* bad : {"5-3", "a-b", "-4", "3-4-5"}) {
        c = parse("8eb396ea", nullptr, bad, nullptr, nullptr);
        CHECK(!c.on && !c.error.empty());
    }
    Config off;
    CHECK(!wanted(off, 1) && !capture_frame(off, 0));
}

static void test_quota() {
    Quota q(2);
    const uint64_t a = Quota::key(1, 2), b = Quota::key(1, 3);
    CHECK(a != b && a == Quota::key(1, 2) && Quota::key(2, 1) != Quota::key(1, 2));
    CHECK(q.want(a) && q.take(a) && q.take(a) && !q.want(a) && !q.take(a) && q.take(b));
    q.give_back(a);
    CHECK(q.want(a) && q.take(a) && !q.take(a) && q.keys() == 2);
    q.give_back(12345);  // unknown: nothing
    CHECK(q.keys() == 2);
}

// (yshgather2) corpus-wide shape quota, the skip index text, the quiet gauge
static void test_shape() {
    uint32_t fa[8] = {7, 0, 0, 0, 0, 0, 0, 0}, fb[8] = {7, 0, 0, 0, 0, 0, 0, 0};
    const uint64_t k = shape_key(1, 2, 3, fa, 4, 5, 0);
    CHECK(k == shape_key(1, 2, 3, fb, 4, 5, 0));
    CHECK(k != shape_key(9, 2, 3, fa, 4, 5, 0) && k != shape_key(1, 9, 3, fa, 4, 5, 0) && k != shape_key(1, 2, 9, fa, 4, 5, 0));
    CHECK(k != shape_key(1, 2, 3, fa, 9, 5, 0) && k != shape_key(1, 2, 3, fa, 4, 9, 0) && k != shape_key(1, 2, 3, fa, 4, 5, 1));
    fb[7] = 1;
    CHECK(k != shape_key(1, 2, 3, fb, 4, 5, 0));
    CHECK(shape_key(1, 2, 3, fa, 4, 5, 0) != shape_key(2, 1, 3, fa, 4, 5, 0));
    // off: everything wanted, nothing counted
    ShapeQuota off;
    CHECK(!off.on() && off.want(k) && off.take(k) && off.take(k) && off.take(k) && off.want(k));
    off.give_back(k);
    // index text: counts add up, comments, blank lines, tabs, CRLF, a key without a count = 1
    char line[64];
    std::snprintf(line, sizeof line, "%016llx", (unsigned long long)k);
    const std::string txt = std::string("# corpus\n\n") + line + " 1\r\n" + "00000000000000AB\t3\n  00000000000000cd  # c\n" +
                            "00000000000000ab 1\n";
    ShapeQuota q;
    std::string err;
    CHECK(q.load(txt.data(), txt.size(), 2, err) && err.empty() && q.on() && q.n() == 2 && q.known() == 3);
    CHECK(q.want(k) && q.take(k) && !q.want(k) && !q.take(k));  // index 1 + 1 taken = 2
    q.give_back(k);
    CHECK(q.want(k) && q.take(k) && !q.want(k));
    CHECK(!q.want(0xABull) && !q.take(0xABull));  // 3 + 1 >= 2
    CHECK(q.want(0xCDull) && q.take(0xCDull) && !q.want(0xCDull));  // 1 (no count) + 1
    CHECK(q.want(0x12345ull) && q.take(0x12345ull) && q.take(0x12345ull) && !q.take(0x12345ull));  // new: N
    // N = 1: an indexed key is never taken
    ShapeQuota one;
    CHECK(one.load(txt.data(), txt.size(), 1, err) && !one.want(k) && !one.want(0xCDull) && one.want(0x77ull));
    // bad lines: the whole index refused (empty, so the caller turns the capture off)
    for (const char* bad : {"123\n", "00000000000000ag 1\n", "000000000000000ab 1\n", "00000000000000ab x\n",
                            "00000000000000ab 1 2\n", "00000000000000ab-1\n", "00000000000000ab 99999999\n"}) {
        ShapeQuota b;
        std::string e;
        CHECK(!b.load(bad, std::strlen(bad), 2, e) && !e.empty() && b.known() == 0);
    }
    {
        ShapeQuota b;
        std::string e;
        const char* t = "00000000000000ab 1\nzz\n";
        CHECK(!b.load(t, std::strlen(t), 1, e) && e.find("line 2") != std::string::npos && b.want(0xABull) && b.known() == 0);
    }
    ShapeQuota empty;
    CHECK(empty.load("", 0, 2, err) && empty.on() && empty.known() == 0 && empty.take(1) && empty.take(1) && !empty.take(1));
    ShapeQuota en;
    en.enable(1);
    CHECK(en.on() && en.take(5) && !en.take(5));
    // quiet: frames since the last frame that added a record
    Quiet z;
    CHECK(z.frames == 0 && z.total == 0);
    z.frame_done(0);
    z.frame_done(0);
    CHECK(z.frames == 2 && z.total == 0);
    z.frame_done(3);
    CHECK(z.frames == 0 && z.total == 3);
    z.frame_done(0);
    CHECK(z.frames == 1 && z.total == 3);
}

static Record sample_record(uint64_t ps) {
    Record r;
    r.head.ps = ps;
    r.head.vs = 0x1111;
    r.head.frame = 900;
    r.head.ncolors = 2;
    r.head.color_fmt[0] = 7;
    r.head.uf_slots = 3u << 8;
    UboRef u;
    u.stage = 1;
    u.slot = 2;
    u.size = 256;
    u.blob = 77;
    r.ubo = {u, u};
    r.ubo[1].slot = 5;
    VtxRef v;
    v.slot = 1;
    v.size = 48;
    v.blob = 88;
    r.vtx = {v};
    TexRef t;
    t.stage = 1;
    t.slot = 4;
    t.image = 9;
    t.tic = 10;
    t.tsc = 11;
    r.tex = {t, t, t};
    r.tex[2].null_image = 1;
    return r;
}

static void test_record() {
    const Record r = sample_record(0xABCDull);
    const std::vector<uint8_t> b = encode_record(r);
    CHECK(b.size() == sizeof(RecHead) + 2 * sizeof(UboRef) + sizeof(VtxRef) + 3 * sizeof(TexRef));
    Record d;
    CHECK(decode_record(b.data(), b.size(), d));
    CHECK(d.head.ps == 0xABCD && d.head.n_ubo == 2 && d.head.n_vtx == 1 && d.head.n_tex == 3 && d.ubo[1].slot == 5 &&
          d.vtx[0].size == 48 && d.tex[2].null_image == 1 && d.tex[0].tsc == 11 && d.head.uf_slots == (3u << 8));
    CHECK(!decode_record(b.data(), b.size() - 1, d));
    std::vector<uint8_t> bad = b;
    bad[0] ^= 1;  // magic
    CHECK(!decode_record(bad.data(), bad.size(), d));
    bad = b;
    RecHead h;
    std::memcpy(&h, bad.data(), sizeof h);
    h.ncolors = 9;
    std::memcpy(bad.data(), &h, sizeof h);
    CHECK(!decode_record(bad.data(), bad.size(), d));
}

static void test_tic() {
    uint8_t tic[32];
    for (int i = 0; i < 32; i++) tic[i] = uint8_t(i * 7 + 1);
    const uint8_t before[32] = {};
    (void)before;
    uint8_t keep[32];
    std::memcpy(keep, tic, 32);
    tic_set_address(tic, 0x0000123456789ABCull);
    CHECK(tic_address(tic) == 0x0000123456789ABCull);
    // only words 1 and the low half of word 2 change
    CHECK(!std::memcmp(tic, keep, 4) && !std::memcmp(tic + 10, keep + 10, 22));
    tic_set_address(tic, 0xFFFF00000000ull);
    CHECK(tic_address(tic) == 0xFFFF00000000ull);
}

static std::vector<uint8_t> chunk_bytes(const ChunkBuilder& c) {
    std::vector<uint8_t> out(sizeof(ChunkHead));
    const ChunkHead h = chunk_head(c.bytes());
    std::memcpy(out.data(), &h, sizeof h);
    out.insert(out.end(), c.bytes().begin(), c.bytes().end());
    return out;
}

static void test_file() {
    std::vector<uint8_t> f(sizeof(FileHead));
    const FileHead fh = file_head();
    std::memcpy(f.data(), &fh, sizeof fh);
    ChunkBuilder c1;
    c1.note("words: test");
    const uint8_t blob3[3] = {1, 2, 3};
    const uint64_t h3 = blob_hash(kUbo, blob3, 3);
    c1.blob(kUbo, h3, blob3, 3);
    c1.record(encode_record(sample_record(1)));
    std::vector<uint8_t> c = chunk_bytes(c1);
    f.insert(f.end(), c.begin(), c.end());
    ChunkBuilder c2;
    const uint8_t blob5[5] = {9, 8, 7, 6, 5};
    c2.blob(kImage, blob_hash(kImage, blob5, 5), blob5, 5);
    c2.record(encode_record(sample_record(2)));
    c = chunk_bytes(c2);
    f.insert(f.end(), c.begin(), c.end());
    {
        Reader r;
        std::vector<uint8_t> copy = f;
        CHECK(r.load(std::move(copy)));
        CHECK(!r.torn && r.chunks == 2 && r.records.size() == 2 && r.notes.size() == 1 && r.notes[0] == "words: test");
        uint32_t len = 0;
        const uint8_t* p = r.blob(h3, kUbo, &len);
        CHECK(p && len == 3 && p[2] == 3);
        CHECK(!r.blob(h3, kImage, &len));  // the kind must match
        CHECK(r.records[1].head.ps == 2);
    }
    {  // torn last chunk: the first one survives
        Reader r;
        std::vector<uint8_t> cut(f.begin(), f.end() - 3);
        CHECK(r.load(std::move(cut)) && r.torn && r.chunks == 1 && r.records.size() == 1);
    }
    {  // a flipped byte in the second chunk's payload: the hash refuses it
        Reader r;
        std::vector<uint8_t> flip = f;
        flip[flip.size() - 2] ^= 0x40;
        CHECK(r.load(std::move(flip)) && r.torn && r.chunks == 1);
    }
    {  // a few bytes after the last whole chunk: torn, the chunks before stay
        Reader r;
        std::vector<uint8_t> tail = f;
        tail.insert(tail.end(), 5, 0xAB);
        CHECK(r.load(std::move(tail)) && r.torn && r.chunks == 2 && r.records.size() == 2);
    }
    {
        Reader r;
        std::vector<uint8_t> junk(64, 0);
        CHECK(!r.load(std::move(junk)));
    }
}

static void test_stats() {
    Stats s;
    s.records = 3;
    s.full = true;
    const std::string l = stats_line(s, 2);
    CHECK(l.find("records=3") != std::string::npos && l.find("keys=2") != std::string::npos && l.find("FULL") != std::string::npos);
}

// ------------------------------------------------------------------ shbench.h
static void put_record(std::vector<uint8_t>& f, uint8_t stage, uint64_t hash, uint8_t bindTag, const std::vector<uint8_t>& dksh) {
    f.push_back(stage);
    const uint8_t* h = reinterpret_cast<const uint8_t*>(&hash);
    f.insert(f.end(), h, h + 8);
    for (size_t i = 0; i < 2 * shbench::kMaxVkBinding + 4; i++) f.push_back(uint8_t(bindTag + i));
    const uint32_t n = uint32_t(dksh.size());
    const uint8_t* s = reinterpret_cast<const uint8_t*>(&n);
    f.insert(f.end(), s, s + 4);
    f.insert(f.end(), dksh.begin(), dksh.end());
}

static void test_pack() {
    std::vector<uint8_t> f = {'W', 'D', 'K', '1', 1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8};
    put_record(f, 0, 0x10, 1, {1, 2, 3});
    put_record(f, 4, 0x20, 2, {4, 5});
    put_record(f, 4, 0x30, 3, {});
    put_record(f, 4, 0x20, 9, {6});  // a later record of the same key: the first one counts
    std::vector<uint8_t> trailer(128, 0xEE);
    std::memcpy(trailer.data(), "YXPS", 4);
    f.insert(f.end(), trailer.begin(), trailer.end());
    shbench::Pack p;
    std::string err;
    CHECK(shbench::read_pack(f, p, &err));
    CHECK(p.records == 4 && p.trailer && p.uam_id == 0x0807060504030201ull && p.shaders.size() == 3);
    CHECK(p.shaders.at({4, 0x20}).dksh == std::vector<uint8_t>({4, 5}) && p.shaders.at({4, 0x20}).bindings[0] == 2);
    CHECK(p.shaders.at({0, 0x10}).dksh.size() == 3 && p.shaders.at({4, 0x30}).dksh.empty());
    // rewrite: 0x20 (every fragment record of it) gets new bytes; the vertex 0x10, the failed 0x30 and the trailer stay
    std::map<uint64_t, std::vector<uint8_t>> rep = {{0x20, {7, 7, 7, 7}}, {0x10, {0}}, {0x30, {1}}};
    size_t n = 0;
    const std::vector<uint8_t> out = shbench::rewrite_pack(f, rep, &n);
    CHECK(n == 2);
    shbench::Pack q;
    CHECK(shbench::read_pack(out, q, &err) && q.records == 4 && q.trailer);
    CHECK(q.shaders.at({4, 0x20}).dksh == std::vector<uint8_t>({7, 7, 7, 7}) && q.shaders.at({4, 0x20}).bindings == p.shaders.at({4, 0x20}).bindings);
    CHECK(q.shaders.at({0, 0x10}).dksh.size() == 3 && q.shaders.at({4, 0x30}).dksh.empty());
    CHECK(std::equal(out.end() - 128, out.end(), trailer.begin()));
    CHECK(out.size() == f.size() + 2 * 4 - 2 - 1);
    size_t m = 0;
    CHECK(shbench::rewrite_pack(f, {}, &m) == f && m == 0);
    const std::vector<uint8_t> tiny = {'W', 'D', 'K'};
    m = 9;
    CHECK(shbench::rewrite_pack(tiny, rep, &m) == tiny && m == 0);
    std::vector<uint8_t> bad = f;
    bad[0] = 'X';
    CHECK(!shbench::read_pack(bad, q, &err) && !err.empty());
}

static void test_matches() {
    std::vector<shbench::Match> ms;
    std::string err;
    CHECK(shbench::parse_matches("", ms, &err) && ms.empty());
    CHECK(shbench::parse_matches("-", ms, &err) && ms.empty());
    CHECK(shbench::parse_matches("ps:0:16=3f800000,vs:2:4=0", ms, &err) && ms.size() == 2 && ms[0].stage == 1 &&
          ms[0].slot == 0 && ms[0].offset == 16 && ms[0].value == 0x3f800000 && ms[1].stage == 0 && ms[1].slot == 2);
    for (const char* bad : {"ps:0:3=1", "gs:0:0=1", "ps:16:0=1", "ps:0:0", "ps:0:0=1x", "ps:0:0=1,", "ps0:0=1"}) {
        err.clear();
        CHECK(!shbench::parse_matches(bad, ms, &err) && !err.empty());
    }
    uint8_t ubo[40] = {};  // the buffer is 32 bytes; 32..35 lie past its end and hold 0x3f800000 too
    const uint32_t one = 0x3f800000;
    std::memcpy(ubo + 16, &one, 4);
    std::memcpy(ubo + 32, &one, 4);
    auto get = [&](uint8_t stage, uint8_t slot, uint32_t* len) -> const uint8_t* {
        if (stage != 1 || slot != 0) return nullptr;
        *len = 32;
        return ubo;
    };
    CHECK(shbench::parse_matches("ps:0:16=3f800000", ms, &err) && shbench::matches(ms, get));
    CHECK(shbench::parse_matches("ps:0:16=3f800001", ms, &err) && !shbench::matches(ms, get));
    CHECK(shbench::parse_matches("ps:0:28=0", ms, &err) && shbench::matches(ms, get));
    CHECK(shbench::parse_matches("ps:0:32=3f800000", ms, &err) && !shbench::matches(ms, get));  // past the end
    CHECK(shbench::parse_matches("ps:1:0=0", ms, &err) && !shbench::matches(ms, get));   // no such buffer
    CHECK(shbench::parse_matches("", ms, &err) && shbench::matches(ms, get));
}

static void test_variants() {
    std::vector<shbench::Variant> v;
    std::string err;
    CHECK(shbench::parse_variants("# c\n8eb396ea00112233\tspecA\tsdmc:/a.dksh\n\n8eb396ea00112233\tspecB\tb.dksh\tps:0:0=1\r\n", v, &err));
    CHECK(v.size() == 2 && v[0].ps == 0x8eb396ea00112233ull && v[0].tag == "specA" && v[0].match.empty() &&
          v[1].file == "b.dksh" && v[1].match.size() == 1);
    for (const char* bad : {"8eb396ea\tx\ty\n", "8eb396ea00112233\tstock\tf\n", "8eb396ea00112233\t\tf\n",
                            "8eb396ea00112233\ta b\tf\n", "8eb396ea00112233\tx\n", "8eb396ea00112233\tx\tf\tps:0:1=0\n",
                            "8eb396ea00112233\tx\tf\t-\textra\n"}) {
        v.clear();
        err.clear();
        CHECK(!shbench::parse_variants(bad, v, &err) && !err.empty());
    }
}

static void test_config() {
    shbench::Config c;
    std::string err;
    CHECK(shbench::parse_config("CAP=a.yshcap,b.yshcap\nSTOCK=s\nCAND=c\nOUT=o\nONLY=8eb396ea,ed59\nPER=3\nLIMIT_S=60\n", c, &err));
    CHECK(c.caps.size() == 2 && c.stock == "s" && c.cand == "c" && c.out == "o" && c.only.size() == 2 && c.per == 3 &&
          c.limit_s == 60);
    shbench::Config d;
    CHECK(shbench::parse_config("CAP=a\nOUT=o\nVARIANTS=v\nPER=0\n", d, &err) && d.per == 1 && d.cand.empty());
    for (const char* bad : {"CAP=a\nOUT=o\n", "OUT=o\nCAND=c\n", "CAP=a\nCAND=c\n", "CAP=a\nOUT=o\nCAND=c\nX=1\n",
                            "CAP=a\nOUT=o\nCAND=c\nnoequals\n", "CAP=a\nOUT=o\nCAND=c\nONLY=zz\n"}) {
        shbench::Config e;
        err.clear();
        CHECK(!shbench::parse_config(bad, e, &err) && !err.empty());
    }
    // SKIP + harness words (agent arm)
    shbench::Config w;
    CHECK(shbench::parse_config("CAP=a\nOUT=o\nCAND=c\nSKIP=a0617191\nYEXP_REMOTE_FRESH=1\nYEXP_ROUTE=r\nWWHD_X=1\n", w, &err, true));
    CHECK(w.remote_fresh && w.skip.size() == 1 && w.ignored.size() == 2);
    shbench::Config w2;
    CHECK(shbench::parse_config("CAP=a\nOUT=o\nCAND=c\nNWIIU_NX_REMOTE_FRESH=1\n", w2, &err, true) && w2.remote_fresh);
    shbench::Config w3;
    CHECK(shbench::parse_config("CAP=a\nOUT=o\nCAND=c\nYEXP_REMOTE_FRESH=0\n", w3, &err, true) && !w3.remote_fresh);
    for (const char* bad : {"CAP=a\nOUT=o\nCAND=c\nYEXP_ROUTE=r\n", "CAP=a\nOUT=o\nCAND=c\nSKIP=zz\n"}) {
        shbench::Config e;
        err.clear();
        CHECK(!shbench::parse_config(bad, e, &err) && !err.empty());  // harness words only in words mode
    }
    shbench::Config e2;
    CHECK(!shbench::parse_config("CAP=a\nOUT=o\nCAND=c\nFOO=1\n", e2, &err, true));  // not a harness word
    CHECK(shbench::wanted_ps(w, 0x8eb396ea00000000ull) && !shbench::wanted_ps(w, 0xa061719100000000ull));
    shbench::Config o;
    o.only = {"8eb396ea", "a0617191"};
    o.skip = {"a0617191"};
    CHECK(shbench::wanted_ps(o, 0x8eb396ea00000000ull) && !shbench::wanted_ps(o, 0xa061719100000000ull) &&
          !shbench::wanted_ps(o, 0x1234000000000000ull));
    CHECK(shbench::prefix_match("8eb396ea", 0x8eb396ea12345678ull) && !shbench::prefix_match("8eb396eb", 0x8eb396ea12345678ull) &&
          !shbench::prefix_match("", 1) && !shbench::prefix_match("zz", 1));
}

static void test_launch() {
    using V = std::vector<std::string>;
    shbench::Launch a = shbench::launch_of(V{"sdmc:/switch/nxremote/builds/ab.nro", "--overlay=sdmc:/switch/nxremote/arms/bench/",
                                             "--remote-home=sdmc:/switch/nxremote/nxremote.nro", "--remote-id=95ee"});
    CHECK(a.remote && a.cfg == "sdmc:/switch/nxremote/arms/bench/env.txt" && a.home == "sdmc:/switch/nxremote/nxremote.nro");
    shbench::Launch b = shbench::launch_of(V{"x.nro", "--overlay=sdmc:/a/b.txt"});
    CHECK(b.remote && b.cfg == "sdmc:/a/b.txt" && b.home.empty());
    shbench::Launch c = shbench::launch_of(V{"sdmc:/switch/yexpshbench/yexpshbench.nro"});
    CHECK(!c.remote && c.cfg == "sdmc:/switch/yexpshbench/bench.txt");
    shbench::Launch d = shbench::launch_of(V{"sdmc:/x/y.nro", "sdmc:/cfg.txt"});
    CHECK(!d.remote && d.cfg == "sdmc:/cfg.txt");
    shbench::Launch e = shbench::launch_of(V{"sdmc:/x/y.nro", "--remote-id=1"});  // an option, no overlay: beside the NRO
    CHECK(!e.remote && e.cfg == "sdmc:/x/bench.txt");
    CHECK(shbench::launch_of(V{}).cfg.empty());
    CHECK(shbench::arg_of(V{"n", "--overlay=", "--x=1"}, "--overlay").empty() && shbench::arg_of(V{"n", "--x=1"}, "--x") == "1" &&
          shbench::arg_of(V{"--x=1"}, "--x").empty());
    CHECK(shbench::run_name_of("sdmc:/nxport/runs/yshb-1") == "yshb-1" && shbench::run_name_of("sdmc:/nxport/runs/yshb-1/") == "yshb-1");
    CHECK(shbench::run_name_of("sdmc:/nxport/runs/") .empty() && shbench::run_name_of("sdmc:/nxport/runs/a/b").empty() &&
          shbench::run_name_of("sdmc:/switch/yexpshbench/out").empty() && shbench::run_name_of("sdmc:/nxport/runs/a.b").empty() &&
          shbench::run_name_of("sdmc:/nxport/runs/" + std::string(49, 'a')).empty() &&
          shbench::run_name_of("sdmc:/nxport/runs/" + std::string(48, 'a')).size() == 48);
    CHECK(shbench::summary_text(true, 5, 3, 2, 1) == "bench=yexpshbench\ncomplete=1\nrows=5\nexact=3\nnot_exact=2\nhang=1\n");
    CHECK(shbench::summary_text(false, 0, 0, 0, 0).find("complete=0\n") != std::string::npos);
}

static void test_rows() {
    const uint8_t a[6] = {1, 2, 3, 4, 5, 6}, b[6] = {1, 9, 3, 4, 0, 6};
    const shbench::Diff d = shbench::compare(a, b, 6);
    CHECK(d.bytes == 2 && d.first == 1);
    CHECK(shbench::compare(a, a, 6).bytes == 0 && shbench::compare(a, a, 6).first == -1);
    CHECK(shbench::status_of(1, 1, 1) == "EXACT" && shbench::status_of(0, 1, 1) == "STORED" &&
          shbench::status_of(1, 0, 1) == "DIFF" && shbench::status_of(1, 1, 0) == "DIFF" && shbench::status_of(-1, 1, 1) == "SKIP");
    shbench::Row r;
    r.file = "shcap.yshcap";
    r.rec = 12;
    r.ps = 0x8eb396ea00000001ull;
    r.tag = "pack";
    r.status = "EXACT";
    r.f = r.r = r.s = 1;
    r.stock_match = 1;
    r.bind = 1;
    const std::string line = shbench::format_row(r);
    CHECK(line == "shcap.yshcap\t12\t8eb396ea00000001\tpack\t-\t1\t1\tEXACT\t1\t1\t1\t0\t0\t0\t-");
    std::string results = std::string(shbench::kHeaderRow) + "\n" + line + "\n";
    shbench::Row s = r;
    s.tag = "stock";
    shbench::Row t = r;
    t.rec = 13;
    results += shbench::format_row(s) + "\n" + shbench::format_row(t);  // a whole last row without its newline: torn
    const std::set<std::string> done = shbench::done_keys(results);
    CHECK(done.size() == 2 && done.count(shbench::row_key("shcap.yshcap", 12, "pack")) &&
          done.count(shbench::row_key("shcap.yshcap", 12, "stock")) && !done.count(shbench::row_key("shcap.yshcap", 13, "pack")));
    CHECK(shbench::hung_key("", done).empty());
    CHECK(shbench::hung_key(shbench::row_key("shcap.yshcap", 12, "pack") + "\n", done).empty());
    CHECK(shbench::hung_key(shbench::row_key("shcap.yshcap", 13, "pack") + "\n", done) == shbench::row_key("shcap.yshcap", 13, "pack"));
    const std::string prog = shbench::row_key("shcap.yshcap", 13, "pack") + "\n8eb396ea00000001\n";
    CHECK(shbench::hung_key(prog, done) == shbench::row_key("shcap.yshcap", 13, "pack"));
    CHECK(shbench::progress_ps(prog) == 0x8eb396ea00000001ull && shbench::progress_ps("k\n") == 0 &&
          shbench::progress_ps("k\nzz") == 0 && shbench::progress_ps("k\n12") == 0 && shbench::progress_ps("") == 0);
    // a row with a missing column is not done; stock HANG / SKIP rows are bad, stock EXACT and candidate rows not
    std::string fourteen = shbench::format_row(r);
    fourteen = fourteen.substr(0, fourteen.rfind('\t'));
    CHECK(shbench::done_keys(fourteen + "\n").empty());
    shbench::Row h = s;
    h.rec = 20;
    h.status = "HANG";
    shbench::Row k = s;
    k.rec = 21;
    k.status = "SKIP";
    shbench::Row c = r;
    c.rec = 22;
    c.status = "SKIP";
    const std::set<std::string> bad = shbench::bad_stock_keys(results + "\n" + shbench::format_row(h) + "\n" +
                                                              shbench::format_row(k) + "\n" + shbench::format_row(c) + "\n");
    CHECK(bad.size() == 2 && bad.count(shbench::row_key("shcap.yshcap", 20, "stock")) &&
          bad.count(shbench::row_key("shcap.yshcap", 21, "stock")));
}

int main() {
    test_xxh64();
    test_words();
    test_quota();
    test_shape();
    test_record();
    test_tic();
    test_file();
    test_stats();
    test_pack();
    test_matches();
    test_variants();
    test_config();
    test_launch();
    test_rows();
    std::printf("test_shcap: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
