// nxlive: nx/live_read.h (NWIIU_NX_LIVE_READ) on synthetic guest memory + a synthetic capture arena.
#undef NDEBUG
#include "nx/live_read.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace nwii::nx::live;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

// Minimal model of the capture path: ranges either copied into an arena (kept) or skipped (read live later).
struct Range {
    uint32_t kind, address, size;
    bool copied;
    size_t offset;
};
struct Command {
    std::vector<Range> ranges;
    CaptureTag at;
};

struct Rig {
    std::vector<uint8_t> guest = std::vector<uint8_t>(1 << 16);
    std::vector<uint8_t> arena;
    FrameClock clock;
    Mode mode = Mode::verify;
    uint32_t kinds = kDefaultOnKinds;
    uint64_t skipped = 0;
    bool dd_blocker = false;

    Command capture(std::initializer_list<std::array<uint32_t, 3>> rs) {
        Command c;
        dd_blocker = false;
        c.at = clock.tag_draw();
        for (const auto& r : rs) {
            if (skip_copy(mode, kinds, r[0])) {
                c.ranges.push_back({r[0], r[1], r[2], false, 0});
                ++skipped;
                dd_blocker = true;
                continue;
            }
            const size_t off = arena.size();
            arena.insert(arena.end(), guest.begin() + r[1], guest.begin() + r[1] + r[2]);
            c.ranges.push_back({r[0], r[1], r[2], true, off});
        }
        return c;
    }
    void check(const Command& c, Stats& st) {
        st.command();
        for (const auto& r : c.ranges) {
            if (!r.copied) continue;
            st.note(r.kind, r.address, r.size, compare(arena.data() + r.offset, guest.data() + r.address, r.size), c.at,
                    clock.dd, clock.swap);
        }
    }
    // What the renderer reads for a range: the copy when there is one, else live guest memory.
    std::vector<uint8_t> read(const Command& c, size_t i) const {
        const auto& r = c.ranges[i];
        const uint8_t* p = r.copied ? arena.data() + r.offset : guest.data() + r.address;
        return {p, p + r.size};
    }
};

static void test_words() {
    require(parse_mode(nullptr) == Mode::off && parse_mode("") == Mode::off && parse_mode("off") == Mode::off,
            "mode off");
    require(parse_mode("verify") == Mode::verify && parse_mode("on") == Mode::on && parse_mode("1") == Mode::on,
            "mode values");
    require(parse_mode("bogus") == Mode::off, "unknown mode = off");
    require(parse_kinds(nullptr) == kDefaultOnKinds && parse_kinds("") == kDefaultOnKinds, "kinds default");
    require(parse_kinds("ublock") == bit(kUblock), "kinds one");
    require(parse_kinds("vertex,index") == (bit(kVertex) | bit(kIndex)), "kinds two");
    require(parse_kinds("all") == (bit(kTex) | bit(kSampler) | bit(kUblock) | bit(kIndex) | bit(kVertex)), "kinds all");
    require((parse_kinds("all,target") & bit(kTarget)) == 0, "targets never skipped");
    require(parse_kinds("none") == 0 && parse_kinds("x,y") == 0, "kinds none / unknown");
    require(!skip_copy(Mode::verify, kDefaultOnKinds, kUblock), "verify never skips");
    require(!skip_copy(Mode::off, kDefaultOnKinds, kUblock), "off never skips");
    require(skip_copy(Mode::on, kDefaultOnKinds, kUblock) && !skip_copy(Mode::on, kDefaultOnKinds, kTex), "on skips set");
    require(!skip_copy(Mode::on, 0xFFFFFFFFu, kUnknown), "unknown kind never skipped");
}

static void test_compare() {
    uint8_t a[32], b[32];
    for (int i = 0; i < 32; ++i) a[i] = b[i] = static_cast<uint8_t>(i);
    Diff d = compare(a, b, 32);
    require(d.same, "same");
    b[5] ^= 1;
    b[20] ^= 0xFF;
    d = compare(a, b, 32);
    require(!d.same && d.first == 5 && d.last == 20 && d.bytes == 2, "first/last/bytes");
    b[5] = a[5];
    b[20] = a[20];
    b[31] = 99;
    d = compare(a, b, 32);
    require(!d.same && d.first == 31 && d.last == 31 && d.bytes == 1, "last byte");
    require(compare(a, b, 0).same, "empty");
}

static void test_accounting() {
    Rig rig;
    Stats st;
    for (size_t i = 0; i < rig.guest.size(); ++i) rig.guest[i] = static_cast<uint8_t>(i * 7);
    // draw 0: ublock + vertex + tex, nothing written before render -> all same
    Command c0 = rig.capture({{{kUblock, 0x100, 64}}, {{kVertex, 0x1000, 256}}, {{kTex, 0x40, 0x9C}}});
    // draw 1: ublock rewritten by the guest in the same DrawDone interval (before render)
    Command c1 = rig.capture({{{kUblock, 0x200, 64}}});
    rig.guest[0x210] ^= 0x55;
    rig.check(c1, st);  // the render thread reaches draw 1 before the guest's DrawDone
    // GX2DrawDone, then the guest rewrites draw 0's vertices (second invalidate of the frame)
    rig.clock.on_drawdone();
    rig.guest[0x1004] ^= 1;
    rig.guest[0x1008] ^= 1;
    rig.check(c0, st);
    require(st.get(kUblock).same == 1 && st.get(kUblock).differ == 1, "ublock same/differ");
    require(st.get(kUblock).differ_none == 1 && st.get(kUblock).differ_dd == 0, "ublock rewrite inside the interval");
    require(st.get(kVertex).differ == 1 && st.get(kVertex).differ_dd == 1 && st.get(kVertex).diff_bytes == 2,
            "vertex rewritten after DrawDone");
    require(st.get(kTex).same == 1 && st.get(kTex).same_bytes == 0x9C, "tex same bytes");
    require(st.phase(0) == 2, "both differing captured in phase dd0");
    require(st.samples() == 2 && st.sample(1).kind == kVertex && st.sample(1).first == 4 && st.sample(1).last == 8 &&
                st.sample(1).dd_delta == 1,
            "sample of the vertex diff");
    require(st.sample(0).kind == kUblock && st.sample(0).first == 0x10 && st.sample(0).draw == 1, "ublock sample");
    // frame end: a capture before the swap rendered after it counts as swap
    Command c2 = rig.capture({{{kIndex, 0x3000, 32}}});
    rig.clock.on_swap();
    rig.guest[0x3000] ^= 1;
    rig.check(c2, st);
    require(st.get(kIndex).differ_swap == 1, "index rewritten after the swap");
    require(rig.clock.tag().draw == 0 && rig.clock.tag().phase == 0, "swap resets frame position");
    rig.clock.on_drawdone();
    rig.clock.on_drawdone();
    rig.clock.on_drawdone();
    rig.clock.on_drawdone();
    require(rig.clock.tag().phase == 3, "phase saturates at 3");
    // unknown kinds go to "other"
    st.note(kUnknown, 0, 4, Diff{}, CaptureTag{}, 0, 0);
    require(st.get(kUnknown).same == 1 && st.get(200).same == 1, "other class");
    st.unreadable(kVertex);
    require(st.get(kVertex).unreadable == 1, "unreadable");
    char line[2048];
    std::array<uint64_t, kKinds> sk{}, skb{};
    sk[kUblock] = 300;
    skb[kUblock] = 300 * 64;
    const int n = st.line(line, sizeof line, 300, 300, Mode::verify, kDefaultOnKinds, sk, skb);
    require(n > 0 && std::strstr(line, "nxlive: swap=300 mode=verify") != nullptr, "line head");
    require(std::strstr(line, "| vertex same/f=") != nullptr && std::strstr(line, "| other") != nullptr, "line classes");
    require(std::strstr(line, "live/f=1.0 (0.1 KB)") != nullptr, "line skipped");
    require(std::strstr(line, "differ_phase dd0=") != nullptr, "line phases");
    st.sample_line(line, sizeof line, 1);
    require(std::strstr(line, "nxlive-diff: kind=vertex addr=00001000 size=256 first=4 last=8") != nullptr,
            "sample line");
    char tiny[24];
    st.line(tiny, sizeof tiny, 1, 1, Mode::on, 0, sk, skb);  // truncation stays in bounds
    require(std::strlen(tiny) < sizeof tiny, "truncated line bounded");
    st.reset();
    require(st.get(kVertex).differ == 0 && st.samples() == 0, "reset");
}

static void test_on_path() {
    // on: ublock/index/vertex read live (DrawDone blocker), tex/sampler keep their copy.
    Rig rig;
    rig.mode = Mode::on;
    for (size_t i = 0; i < rig.guest.size(); ++i) rig.guest[i] = static_cast<uint8_t>(i);
    Command c = rig.capture({{{kUblock, 0x100, 16}}, {{kTex, 0x40, 0x9C}}, {{kVertex, 0x800, 64}}});
    require(rig.dd_blocker && rig.skipped == 2, "skipped ranges make the command a DrawDone blocker");
    require(!c.ranges[0].copied && c.ranges[1].copied && !c.ranges[2].copied, "copied only the kept classes");
    require(rig.arena.size() == 0x9C, "arena holds only the tex descriptor");
    // the guest changes a live class and a copied class before render: live read sees the new ublock bytes,
    // the tex descriptor still comes from its copy (fallback = today's behaviour for that class)
    rig.guest[0x100] = 0xAA;
    rig.guest[0x40] = 0xBB;
    require(rig.read(c, 0)[0] == 0xAA, "live class reads guest memory");
    require(rig.read(c, 1)[0] == 0x40, "kept class reads its copy");
    // kinds=none: on behaves exactly as off (everything copied, no blocker)
    Rig off;
    off.mode = Mode::on;
    off.kinds = parse_kinds("none");
    Command c2 = off.capture({{{kUblock, 0x100, 16}}, {{kVertex, 0x800, 64}}});
    require(!off.dd_blocker && c2.ranges[0].copied && c2.ranges[1].copied, "kinds none = copies kept");
}

// nxlive2 gen: a tiny write-generation map (per 4 KiB page, one clock) like write_gen.h Map.
struct GenMap {
    uint32_t clock = 0;
    std::vector<uint32_t> pages = std::vector<uint32_t>(64);
    void bump(uint32_t address, uint32_t size) {
        ++clock;
        for (uint32_t p = address >> 12; p <= (address + size - 1) >> 12; ++p) pages[p] = clock;
    }
    uint32_t range_gen(uint32_t address, uint32_t size) const {
        uint32_t g = 0;
        for (uint32_t p = address >> 12; p <= (address + size - 1) >> 12; ++p) g = pages[p] > g ? pages[p] : g;
        return g;
    }
};

static void test_gen_words() {
    require(parse_mode("gen") == Mode::gen && parse_mode("g") == Mode::gen, "gen word");
    require(std::strcmp(mode_name(Mode::gen), "gen") == 0, "gen name");
    require(parse_kinds(nullptr, kDefaultGenKinds) == kDefaultGenKinds, "gen default kinds");
    require((kDefaultGenKinds & bit(kIndex)) == 0, "index stays on the store by default");
    require(parse_kinds("tex", kDefaultGenKinds) == bit(kTex), "explicit kinds override the gen default");
    require(gen_candidate(Mode::gen, kDefaultGenKinds, kUblock) && !gen_candidate(Mode::gen, kDefaultGenKinds, kIndex),
            "gen candidates");
    require(!gen_candidate(Mode::on, kDefaultGenKinds, kUblock) && !skip_copy(Mode::gen, kDefaultOnKinds, kUblock),
            "gen and on never mix");
}

static void test_gen_gate() {
    GenMap m;
    GenGate g;
    // before the first DrawDone nothing is read live
    m.bump(0x1000, 64);
    require(g.decide(0x1000, 64, m.range_gen(0x1000, 64)) == GenGate::kNoDrawDone, "no DrawDone yet = copy");
    g.on_drawdone(m.clock);
    // written before the DrawDone, not since: live
    require(g.decide(0x1000, 64, m.range_gen(0x1000, 64)) == GenGate::kSkip, "unchanged since DrawDone = live");
    // written after the DrawDone (same interval): copy
    m.bump(0x2000, 64);
    require(g.decide(0x2000, 64, m.range_gen(0x2000, 64)) == GenGate::kChanged, "written since DrawDone = copy");
    // a page never bumped (gen 0) is unchanged
    require(g.decide(0x5000, 16, m.range_gen(0x5000, 16)) == GenGate::kSkip, "never written = live");
    // too wide: copy
    require(g.decide(0, uint64_t{GenGate::kMaxPages + 1} << 12, 0) == GenGate::kWide, "wide range = copy");
    // an invalidate-all style bump (every page newer) makes everything copy until the next DrawDone
    // (0x7000: not captured earlier in this interval, so no ring learning)
    for (auto& p : m.pages) p = ++m.clock;
    require(g.decide(0x7000, 64, m.range_gen(0x7000, 64)) == GenGate::kChanged, "bump-all = copy");
    // 0x1000 was captured earlier in this interval and is newer now: rewritten after a capture -> hot
    require(g.decide(0x1000, 64, m.range_gen(0x1000, 64)) == GenGate::kHot, "rewrite after capture = hot");
    g.on_drawdone(m.clock);
    require(g.decide(0x7000, 64, m.range_gen(0x7000, 64)) == GenGate::kSkip, "next interval = live again");
}

static void test_gen_ring() {
    // a ring reused inside one DrawDone interval: captured, rewritten, captured again -> hot -> always copied
    GenMap m;
    GenGate g;
    const uint32_t ring = 0x3B00;  // like 24A54B00, 3264 B
    m.bump(ring, 3264);
    g.on_drawdone(m.clock);
    require(g.decide(ring, 3264, m.range_gen(ring, 3264)) == GenGate::kSkip, "first capture: unchanged = live");
    m.bump(ring, 3264);  // rewritten inside the interval after that capture
    require(g.decide(ring, 3264, m.range_gen(ring, 3264)) == GenGate::kHot, "second capture with newer gen = hot");
    require(g.marks() >= 1, "hot mark counted");
    g.on_drawdone(m.clock);  // next interval: unchanged since DrawDone, but hot pages keep their copy
    require(g.decide(ring, 3264, m.range_gen(ring, 3264)) == GenGate::kHot, "hot page stays copied");
    // a neighbour page is unaffected
    require(g.decide(0x8000, 64, m.range_gen(0x8000, 64)) == GenGate::kSkip, "other pages unaffected");
    // same address captured twice with the SAME generation inside the interval: not a ring
    GenGate g2;
    g2.on_drawdone(m.clock);
    require(g2.decide(0x9000, 64, m.range_gen(0x9000, 64)) == GenGate::kSkip, "capture 1");
    require(g2.decide(0x9000, 64, m.range_gen(0x9000, 64)) == GenGate::kSkip, "capture 2 same gen stays live");
    require(g2.marks() == 0, "no hot mark without a rewrite");
}

static void test_gen_late() {
    // render side: a skipped range whose generation moved before execute is a late write; its pages go hot
    GenMap m;
    GenGate g;
    CopyCost cost;
    g.on_drawdone(m.clock);
    const SkipRange r{0x6000, 128, m.range_gen(0x6000, 128), kUblock};
    require(!GenGate::late(r, m.range_gen(0x6000, 128)), "unchanged at execute = not late");
    m.bump(0x6010, 4);
    require(GenGate::late(r, m.range_gen(0x6000, 128)), "bumped before execute = late");
    g.mark_range_bytes(r.address, r.size);
    cost.note_late(r.kind);
    g.on_drawdone(m.clock);
    require(g.decide(0x6000, 128, m.range_gen(0x6000, 128)) == GenGate::kHot, "late page keeps its copy after");
    char line[1536];
    cost.line(line, sizeof line, 300, 300, Mode::gen, g.marks());
    require(std::strstr(line, "ublock copy=0.0/f 0.0KB/f late=1") != nullptr, "late counted in the line");
    cost.line(line, sizeof line, 600, 300, Mode::gen, g.marks());
    require(std::strstr(line, "late=") == nullptr, "late resets per line");
}

static void test_cost_line() {
    CopyCost c;
    c.captures = 600;
    c.capture_ns = 3'000'000;
    c.flush_ns = 600'000;
    c.flushes = 300;
    for (int i = 0; i < 300; ++i) c.note_copy(kUblock, 64), c.note_copy(kTex, 0x9C);
    for (int i = 0; i < 600; ++i) c.note_why(kUblock, GenGate::kSkip, 32);
    for (int i = 0; i < 300; ++i) c.note_why(kUblock, GenGate::kChanged, 32);
    char line[1536];
    const int n = c.line(line, sizeof line, 300, 300, Mode::gen, 7);
    require(n > 0 && static_cast<size_t>(n) < sizeof line, "cost line fits");
    require(std::strstr(line, "nxcopy: swap=300 mode=gen captures/f=2.0 capture_us/f=10.0 copy_us/f=2.0") != nullptr,
            "cost head");
    require(std::strstr(line, "hot_marks=7") != nullptr, "hot marks");
    require(std::strstr(line, "ublock copy=1.0/f 0.1KB/f gen(live=2.0 changed=1.0 hot=0.0 wide=0.0 nodd=0.0) "
                              "live_KB/f=0.1") != nullptr,
            "ublock gen split");
    require(std::strstr(line, "tex copy=1.0/f 0.2KB/f") != nullptr, "tex copies");
    require(c.captures == 0 && c.ranges[kUblock] == 0 && c.why[kUblock][0] == 0, "line resets guest counters");
    char tiny[40];
    c.note_copy(kVertex, 10);
    c.line(tiny, sizeof tiny, 1, 1, Mode::off, 0);
    require(std::strlen(tiny) < sizeof tiny, "truncated cost line bounded");
}

static void test_gen_path() {
    // model of the gen capture path: live only for unchanged ranges, and what the render reads equals the
    // copy path whenever no late write happened.
    GenMap m;
    GenGate g;
    std::vector<uint8_t> guest(1 << 15);
    for (size_t i = 0; i < guest.size(); ++i) guest[i] = static_cast<uint8_t>(i * 7);
    m.bump(0x1000, 256);
    m.bump(0x2000, 256);
    g.on_drawdone(m.clock);
    guest[0x2000] = 0x55;
    m.bump(0x2000, 256);  // written + flushed after the DrawDone
    struct R { uint32_t a, n; bool live; std::vector<uint8_t> copy; uint32_t gen; };
    std::vector<R> rs;
    for (uint32_t a : {0x1000u, 0x2000u}) {
        const uint32_t gen = m.range_gen(a, 256);
        const bool live = g.decide(a, 256, gen) == GenGate::kSkip;
        rs.push_back({a, 256, live, live ? std::vector<uint8_t>{} : std::vector<uint8_t>(guest.begin() + a,
                                                                                         guest.begin() + a + 256),
                      gen});
    }
    require(rs[0].live && !rs[1].live, "unchanged live, changed copied");
    // the guest rewrites the copied range again before render: the copy keeps the capture-time bytes
    guest[0x2000] = 0x66;
    m.bump(0x2000, 256);
    require(rs[1].copy[0] == 0x55, "changed range served from its copy");
    require(!GenGate::late({rs[0].a, rs[0].n, rs[0].gen, kUblock}, m.range_gen(rs[0].a, rs[0].n)),
            "live range had no late write");
    require(guest[0x1000] == static_cast<uint8_t>(0x1000 * 7), "live read = capture-time bytes");
}

int main() {
    test_words();
    test_compare();
    test_accounting();
    test_on_path();
    test_gen_words();
    test_gen_gate();
    test_gen_ring();
    test_gen_late();
    test_cost_line();
    test_gen_path();
    std::printf("nx_live_read_test: OK\n");
    return 0;
}
