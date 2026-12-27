// nxlive49: live word registry + frame-boundary apply, command parser, shader override table + inject validation,
// SHOT encoders (PNG stored-deflate round trip, PPM, box downscale), rate limit. Pure headers, synthetic data.
#undef NDEBUG
#include "nx/live_cmd.h"
#include "nx/shader_ovr.h"
#include "nx/shot.h"
#include "runtime/live_words.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

static int g_checks = 0;
static void require(bool c, const char* m) {
    ++g_checks;
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

namespace lw = nwii::runtime::livew;
namespace lc = nwii::nx::livecmd;
namespace so = nwii::nx::shovr;
namespace sh = nwii::nx::shot;

static void registry_basic() {
    lw::Registry& r = lw::registry();
    r.reset_for_test();
    ::unsetenv("NWIIU_NX_BIND_SHADOW");
    ::setenv("NWIIU_NX_STATE_REUSE", "1", 1);
    require(lw::find("NWIIU_NX_BIND_SHADOW") >= 0 && lw::find("NWIIU_NX_UNIFORM_TRIM") < 0, "find live / boot-only");
    require(r.value("NWIIU_NX_STATE_REUSE") == "1", "boot value from env");
    require(r.value("NWIIU_NX_BIND_SHADOW").empty(), "unset = empty");
    std::string why;
    const int i = lw::find("NWIIU_NX_BIND_SHADOW");
    require(r.set(i, "2", &why) == 0 && why.find("0|1") != std::string::npos, "value outside the list refused");
    require(r.set(i, "1 x", &why) == 0, "space refused");
    require(r.set(-1, "1", &why) == 0 && why.find("boot only") != std::string::npos, "unknown word refused");
    require(r.gen() == 0, "refusals do not move the generation");
    const uint32_t g = r.set(i, "1", &why);
    require(g == 1 && r.gen() == 1 && r.overridden(i) && r.value(i) == "1", "set");
    require(r.set(lw::find("NWIIU_NX_DRAW_CULL"), "verify", &why) == 2, "cull verify accepted");
    require(r.set(lw::find("NWIIU_NX_DRAW_CULL"), "on", &why) == 0, "cull 'on' not in the list");
    require(r.set(lw::find("NWIIU_NX_CORE3"), "audio,helper", &why) != 0, "platform word: owner validates");
    require(lw::value_allowed(lw::kSpecs[lw::find("NWIIU_NX_UNIFORM_REUSE")], "verify"), "reuse verify");
    require(r.applied(lw::Dom::gpu) == 0, "nothing applied yet");
}

// A fake gpu domain: per-"buffer" snapshot taken at acquire, exactly like the shim.
struct FakeShim {
    bool bind_shadow = false;
    int applies = 0;
    lw::Watch w;
    struct Buf { bool bind_shadow; };
    Buf acquire() {
        w.poll(lw::Dom::gpu, [&] {
            bind_shadow = lw::registry().value("NWIIU_NX_BIND_SHADOW") == "1";
            ++applies;
        });
        return {bind_shadow};
    }
};

static void frame_boundary() {
    lw::Registry& r = lw::registry();
    r.reset_for_test();
    ::unsetenv("NWIIU_NX_BIND_SHADOW");
    FakeShim s;
    FakeShim::Buf b0 = s.acquire();
    require(!b0.bind_shadow && s.applies == 0, "no SET: no apply (gen 0 == seen 0)");
    for (int k = 0; k < 100; ++k) s.acquire();
    require(s.applies == 0, "100 frames, still no apply");
    const uint32_t g = r.set(lw::find("NWIIU_NX_BIND_SHADOW"), "1", nullptr);
    require(!b0.bind_shadow, "a buffer in flight keeps its value");
    require(r.applied(lw::Dom::gpu) < g, "not applied before the boundary");
    FakeShim::Buf b1 = s.acquire();
    require(b1.bind_shadow && s.applies == 1 && r.applied(lw::Dom::gpu) == g, "applied + acked at the next acquire");
    s.acquire();
    require(s.applies == 1, "applied once");
    r.set(lw::find("NWIIU_NX_BIND_SHADOW"), "0", nullptr);
    r.set(lw::find("NWIIU_NX_BIND_SHADOW"), "1", nullptr);
    r.set(lw::find("NWIIU_NX_BIND_SHADOW"), "0", nullptr);
    require(!s.acquire().bind_shadow && s.applies == 2, "three SETs between frames = one apply, last value wins");
    // concurrent setter + consumer: never a torn value, final value seen
    std::thread t([&] {
        for (int k = 0; k < 2000; ++k) r.set(lw::find("NWIIU_NX_BIND_SHADOW"), (k & 1) ? "1" : "0", nullptr);
    });
    for (int k = 0; k < 20000; ++k) s.acquire();
    t.join();
    require(s.acquire().bind_shadow, "final value seen after the setter stops (last SET k=1999 -> 1)");
}

static void parser() {
    lc::Cmd c = lc::parse("SET NWIIU_NX_BIND_SHADOW=1");
    require(c.op == lc::Op::set && c.word == "NWIIU_NX_BIND_SHADOW" && c.value == "1", "SET w=v");
    c = lc::parse("SET NWIIU_NX_DRAW_CULL verify\r\n");
    require(c.op == lc::Op::set && c.value == "verify", "SET w v");
    require(lc::parse("SET =1").op == lc::Op::bad, "SET =1");
    require(lc::parse("SET A").op == lc::Op::bad, "SET without value");
    require(lc::parse("get NWIIU_NX_X").op == lc::Op::get, "GET case-insensitive");
    c = lc::parse("LIST boot");
    require(c.op == lc::Op::list && c.list_what == 1, "LIST boot");
    require(lc::parse("LIST").list_what == 0, "LIST default live");
    require(lc::parse("LIST x").op == lc::Op::bad, "LIST bad");
    c = lc::parse("SHOT");
    require(c.op == lc::Op::shot && c.factor == 2 && !c.ppm, "SHOT default");
    c = lc::parse("SHOT 4 ppm");
    require(c.factor == 4 && c.ppm, "SHOT 4 ppm");
    require(lc::parse("SHOT 3").op == lc::Op::bad, "SHOT 3 refused");
    c = lc::parse("SHADER override eb4a6829ae62ea15.frag base");
    require(c.op == lc::Op::sh_override && c.mode == so::Mode::base && c.key.stage == 1 && c.key.bits == 64 &&
                c.key.hash == 0xeb4a6829ae62ea15ull, "SHADER override full key");
    c = lc::parse("SHADER override eb4a6829 off");
    require(c.op == lc::Op::sh_override && c.key.bits == 32 && c.key.stage == 2 && c.key.hash == 0xeb4a682900000000ull,
            "prefix key");
    require(lc::parse("SHADER override eb4a682 off").op == lc::Op::bad, "7 digits refused");
    require(lc::parse("SHADER override eb4a6829 inject").op == lc::Op::bad, "inject not via override");
    require(lc::parse("SHADER override eb4a6829zz000000 off").op == lc::Op::bad, "non-hex");
    c = lc::parse("SHADER inject eb4a6829ae62ea15.frag 27136");
    require(c.op == lc::Op::sh_inject && c.bytes == 27136, "inject");
    require(lc::parse("SHADER inject eb4a6829ae62ea15 27136").op == lc::Op::bad, "inject needs a stage");
    require(lc::parse("SHADER inject eb4a6829.frag 27136").op == lc::Op::bad, "inject needs a full key");
    require(lc::parse("SHADER inject eb4a6829ae62ea15.frag 9999999").op == lc::Op::bad, "inject > 1 MiB");
    require(lc::parse("SHADER inject eb4a6829ae62ea15.frag 12").op == lc::Op::bad, "inject < header");
    require(lc::parse("SHADER revert eb4a6829ae62ea15").op == lc::Op::sh_revert, "revert");
    require(lc::parse("SHADER clear").op == lc::Op::sh_clear && lc::parse("SHADER list").op == lc::Op::sh_list, "clear/list");
    require(lc::parse("DRAWS dump").op == lc::Op::draws && lc::parse("DRAWS").op == lc::Op::bad, "DRAWS");
    require(lc::parse("PEEK 1000 4").op == lc::Op::none && lc::parse("HELLO").op == lc::Op::none, "others pass through");
    require(lc::parse("SET A\x01 1").op == lc::Op::none, "control chars ignored");
}

static void table() {
    so::Table t;
    require(t.empty() && t.find(1, 1) == so::Mode::none, "empty");
    so::Key k;
    require(so::parse_key("00000000000000AB.frag", k) && t.set(k, so::Mode::off), "exact frag");
    require(t.find(0xAB, 1) == so::Mode::off && t.find(0xAB, 0) == so::Mode::none, "stage matters");
    require(so::parse_key("1234567800000000", k) && t.set(k, so::Mode::plain), "exact any-stage");
    require(t.find(0x1234567800000000ull, 0) == so::Mode::plain && t.find(0x1234567800000000ull, 1) == so::Mode::plain, "any");
    require(so::parse_key("deadbeef.vert", k) && t.set(k, so::Mode::base), "prefix vert");
    require(t.find(0xdeadbeef01234567ull, 0) == so::Mode::base && t.find(0xdeadbeef01234567ull, 1) == so::Mode::none &&
                t.find(0xdeadbeee01234567ull, 0) == so::Mode::none, "prefix match");
    require(!t.set(k, so::Mode::inject), "inject needs a full key + payload");
    so::Key ki;
    so::parse_key("00000000000000CD.vert", ki);
    auto pay = std::make_shared<const std::vector<uint8_t>>(std::vector<uint8_t>(40, 7));
    require(t.set(ki, so::Mode::inject, pay, 9), "inject set");
    const std::vector<uint8_t>* got = nullptr;
    uint32_t ser = 0;
    require(t.find(0xCD, 0, &got, &ser) == so::Mode::inject && got == pay.get() && ser == 9, "payload + serial");
    require(t.size() == 4, "size");
    require(so::parse_key("00000000000000AB.frag", k) && t.set(k, so::Mode::none) && t.find(0xAB, 1) == so::Mode::none, "default removes");
    // store snapshots
    so::Store st;
    require(st.snapshot() == nullptr && st.gen() == 0, "empty store = null snapshot");
    so::parse_key("00000000000000AB.frag", k);
    require(st.set(k, so::Mode::off) && st.gen() == 1, "store set");
    auto s1 = st.snapshot();
    require(s1 && s1->find(0xAB, 1) == so::Mode::off && st.snapshot() == s1, "snapshot shared until a change");
    st.set(k, so::Mode::plain);
    auto s2 = st.snapshot();
    require(s2 != s1 && s1->find(0xAB, 1) == so::Mode::off && s2->find(0xAB, 1) == so::Mode::plain, "old snapshot immutable");
    st.clear();
    require(st.snapshot() == nullptr && st.gen() == 3, "clear");
    // capacity
    so::Table big;
    bool all = true;
    for (uint64_t h = 1; h <= so::Table::kMax; ++h) all = all && big.set({h, 64, 1}, so::Mode::off);
    require(all && !big.set({so::Table::kMax + 1, 64, 1}, so::Mode::off), "cap 8192");
    so::DrawRec r;
    r.fs = 0xeb4a6829ae62ea15ull;
    r.fsv = 3;
    require(so::format_draw(5, r).find("fs=eb4a6829ae62ea15 fsv=base") != std::string::npos, "draw line");
}

static std::vector<uint8_t> fake_dksh(uint32_t type, uint32_t code = 64) {
    const uint32_t hdr = 24, prog_off = 32, control = 32 + 64;
    std::vector<uint8_t> f(control + code, 0);
    const uint32_t h[6] = {so::kDkshMagic, hdr, control, code, prog_off, 1};
    std::memcpy(f.data(), h, sizeof h);
    std::memcpy(f.data() + prog_off, &type, 4);
    return f;
}

static void dksh() {
    std::string why;
    auto f = fake_dksh(1);
    require(so::dksh_ok(f.data(), f.size(), 1, &why), "valid fragment");
    require(!so::dksh_ok(f.data(), f.size(), 0, &why) && why.find("stage") != std::string::npos, "stage mismatch");
    require(so::dksh_ok(fake_dksh(0).data(), fake_dksh(0).size(), 0, &why), "valid vertex");
    auto c = fake_dksh(5);
    require(!so::dksh_ok(c.data(), c.size(), -1, &why), "compute refused");
    auto m = f;
    m[0] = 'X';
    require(!so::dksh_ok(m.data(), m.size(), 1, &why) && why.find("magic") != std::string::npos, "magic");
    auto s = f;
    s.resize(s.size() - 1);
    require(!so::dksh_ok(s.data(), s.size(), 1, &why), "code past the end");
    auto p = f;
    uint32_t two = 2;
    std::memcpy(p.data() + 20, &two, 4);
    require(!so::dksh_ok(p.data(), p.size(), 1, &why), "two programs refused");
    require(!so::dksh_ok(f.data(), 10, 1, &why), "short");
}

// minimal PNG reader for our own output: chunk CRCs, stored blocks, adler; returns the RGB
static bool png_decode(const std::vector<uint8_t>& p, uint32_t& w, uint32_t& h, std::vector<uint8_t>& rgb) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (p.size() < 8 || std::memcmp(p.data(), sig, 8) != 0) return false;
    auto be = [&](size_t o) { return (uint32_t(p[o]) << 24) | (uint32_t(p[o + 1]) << 16) | (uint32_t(p[o + 2]) << 8) | p[o + 3]; };
    std::vector<uint8_t> z;
    size_t o = 8;
    bool end = false;
    while (o + 12 <= p.size()) {
        const uint32_t n = be(o);
        if (o + 12 + n > p.size()) return false;
        if (sh::crc32(p.data() + o + 4, n + 4) != be(o + 8 + n)) return false;
        const std::string type(reinterpret_cast<const char*>(p.data() + o + 4), 4);
        if (type == "IHDR") { w = be(o + 8); h = be(o + 12); if (p[o + 16] != 8 || p[o + 17] != 2) return false; }
        if (type == "IDAT") z.insert(z.end(), p.begin() + long(o + 8), p.begin() + long(o + 8 + n));
        if (type == "IEND") end = true;
        o += 12 + n;
    }
    if (!end || z.size() < 6 || z[0] != 0x78) return false;
    std::vector<uint8_t> raw;
    size_t i = 2;
    for (;;) {
        const bool last = z[i] & 1;
        const uint32_t len = z[i + 1] | (z[i + 2] << 8), nlen = z[i + 3] | (z[i + 4] << 8);
        if ((len ^ 0xFFFF) != nlen) return false;
        raw.insert(raw.end(), z.begin() + long(i + 5), z.begin() + long(i + 5 + len));
        i += 5 + len;
        if (last) break;
    }
    const uint32_t ad = (uint32_t(z[i]) << 24) | (uint32_t(z[i + 1]) << 16) | (uint32_t(z[i + 2]) << 8) | z[i + 3];
    if (ad != sh::adler32(raw.data(), raw.size())) return false;
    if (raw.size() != size_t{h} * (size_t{w} * 3 + 1)) return false;
    rgb.clear();
    for (uint32_t y = 0; y < h; ++y) {
        if (raw[size_t{y} * (w * 3 + 1)] != 0) return false;
        rgb.insert(rgb.end(), raw.begin() + long(size_t{y} * (w * 3 + 1) + 1), raw.begin() + long(size_t{y + 1} * (w * 3 + 1)));
    }
    return true;
}

static void encoders() {
    require(sh::crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u, "crc32 check value");
    require(sh::adler32(reinterpret_cast<const uint8_t*>("Wikipedia"), 9) == 0x11E60398u, "adler32 check value");
    // 4x2 RGBA -> /2 = 2x1
    const uint8_t px[4 * 2 * 4] = {10, 20, 30, 255, 30, 40, 50, 255, 0, 0, 0, 255, 255, 255, 255, 255,
                                   50, 60, 70, 255, 70, 80, 90, 255, 0, 0, 0, 255, 255, 255, 255, 255};
    uint32_t ow, oh;
    auto rgb = sh::downscale_rgb(px, 4, 2, 2, ow, oh);
    require(ow == 2 && oh == 1 && rgb.size() == 6, "downscale size");
    require(rgb[0] == 40 && rgb[1] == 50 && rgb[2] == 60 && rgb[3] == 128 && rgb[5] == 128, "box average (rounded)");
    auto one = sh::downscale_rgb(px, 4, 2, 1, ow, oh);
    require(ow == 4 && oh == 2 && one[3] == 30 && one[11] == 255, "factor 1 = RGB copy");
    auto ppm = sh::ppm(rgb, 2, 1);
    require(std::string(ppm.begin(), ppm.begin() + 11) == "P6\n2 1\n255\n" && ppm.size() == 17, "ppm");
    // PNG round trip, small + one spanning several stored blocks (640x360 = 691,560 B raw)
    uint32_t w, h;
    std::vector<uint8_t> back;
    auto p1 = sh::png(rgb, 2, 1);
    require(png_decode(p1, w, h, back) && w == 2 && h == 1 && back == rgb, "png small round trip");
    std::vector<uint8_t> big(size_t{640} * 360 * 3);
    for (size_t i = 0; i < big.size(); ++i) big[i] = uint8_t(i * 2654435761u >> 13);
    auto p2 = sh::png(big, 640, 360);
    require(png_decode(p2, w, h, back) && w == 640 && h == 360 && back == big, "png multi-block round trip");
    require(p2.size() < big.size() + 360 + 1000 + 11 * 5 + 64, "png overhead small");
    require(sh::shot_allowed(0, 5) && !sh::shot_allowed(1000, 1999) && sh::shot_allowed(1000, 2000), "rate limit 1/s");
}

int main() {
    registry_basic();
    frame_boundary();
    parser();
    table();
    dksh();
    encoders();
    std::printf("nx_live49_test: OK (%d checks)\n", g_checks);
    return 0;
}
