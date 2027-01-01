// yoshi3p-ui: the third controller-screen panel (runtime/extra_panel.h) on a synthetic guest heap.
#include "runtime/extra_panel.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
namespace xp = nwii::runtime::xpanel;
using nwii::runtime::GuestMemory;

constexpr const char* kSpec =
    "root=10000010,screen=Screen,panel=Panel,ctor=02000100,expect=3884AA44,expect_at=3C,ctx_fn=02000200,"
    "ctx_obj=10000020,ctx_arg=7,prio=91,index=1,claim_fn=02000300,press_fn=02000400,press_arg=1,press_mask=20,"
    "tint=W_blue+W_label,title=T_title,x2a=-296,x2b=296,x3a=-416,x3b=0,x3c=416,scale=70";

// + the cursor stops (panes I_a, I_b, I_c in the order of the panel's button list)
const std::string kSpecStops = std::string(kSpec) + ",items=I_a+I_b+I_c";
// The stops' offsets from the root pane in the rig's pane tree (sum of the translations on the path).
constexpr float kLx[3] = {-208.0f, 0.0f, 100.0f}, kLy[3] = {-186.0f, -282.0f, 55.0f};

constexpr uint32_t kThree = 0b11;  // KPAD 0 + KPAD 1 connected (with the main pad: three controllers)
constexpr uint32_t kTwo = 0b01;    // only KPAD 0
constexpr uint32_t kDtor = 0x02000500;

uint32_t bits(float v) {
    uint32_t w;
    std::memcpy(&w, &v, sizeof w);
    return w;
}

// Heap: [10000010] -> manager 10001000, its record 10002000; task records 0x28 apart from 10002028; the screen
// object 10010000; panels 0x2000 apart from 10020000, each with a layout (+0x400), accessor (+0x500), layout
// object (+0x540), group (+0x600) and panes 0x200 apart from +0x700: RootPane > N_base > { W_blue (window, two
// frames), W_label (window, no frame), T_title (text "Player 2"), W_blue_s (a decoy the search meets first) }.
struct Rig {
    GuestMemory mem;
    uint32_t records = 0, panels = 0;
    static constexpr uint32_t kScreen = 0x10010000;
    uint32_t next_panel() const { return 0x10020000 + panels * 0x2000; }
    Rig() {
        mem.map(0x02000000, 0x1000, {true, true, true});
        mem.map(0x10000000, 0x100000, {true, true, false});
        mem.write32(0x02000100 + 0x3C, 0x3884AA44, 0);
        mem.write32(0x10000010, 0x10001000, 0);
        mem.write32(0x10001000, 0x10002000, 0);
        mem.write32(0x10000020, 0xC0DE0000, 0);       // the ctx object
        mem.write32(0x10005000 + 0xC, kDtor, 0);      // the panels' vtable: destructor
    }
    uint32_t add_task(const char* name, uint32_t owner) {
        const uint32_t rec = 0x10002028 + records++ * 0x28;
        for (size_t i = 0; i <= std::strlen(name); ++i) mem.write8(rec + static_cast<uint32_t>(i), static_cast<uint8_t>(name[i]), 0);
        mem.write32(rec + 0x24, owner, 0);
        mem.write32(rec + 0x1C, 0, 0);
        uint32_t at = 0x10002000 + 0x20;  // the root's first-child word, then next-sibling words
        while (mem.read32(at, 0) != 0) at = mem.read32(at, 0) + 0x1C;
        mem.write32(at, rec, 0);
        mem.write32(owner, rec, 0);
        return rec;
    }
    void remove_task(uint32_t owner) {
        uint32_t at = 0x10002000 + 0x20;
        while (mem.read32(at, 0) != 0) {
            const uint32_t rec = mem.read32(at, 0);
            if (mem.read32(rec + 0x24, 0) == owner) {
                mem.write32(at, mem.read32(rec + 0x1C, 0), 0);
                return;
            }
            at = rec + 0x1C;
        }
    }
    uint32_t pane(uint32_t at, const char* name, uint32_t parent, float tx = 0.0f, float ty = 0.0f) {
        mem.write32(at + 0x1C, bits(tx), 0);
        mem.write32(at + 0x20, bits(ty), 0);
        for (size_t i = 0; i <= std::strlen(name); ++i) mem.write8(at + 0x80 + static_cast<uint32_t>(i), static_cast<uint8_t>(name[i]), 0);
        mem.write32(at + 0x14, at + 0x14, 0);  // empty children ring
        mem.write32(at + 0x34, bits(1.0f), 0);
        mem.write32(at + 0x38, bits(1.0f), 0);
        if (parent != 0) {  // append to the parent's ring (a child's first word is its link)
            uint32_t last = parent + 0x14;
            while (mem.read32(last, 0) != parent + 0x14) last = mem.read32(last, 0);
            mem.write32(last, at, 0);
            mem.write32(at, parent + 0x14, 0);
        }
        return at;
    }
    // What the game's panel constructor builds. `task`: also a task of the manager.
    uint32_t make_panel(bool task = true) {
        const uint32_t p = next_panel();
        ++panels;
        if (task) add_task("Panel", p);
        mem.write32(p + 0x20, 0x10005000, 0);
        mem.write32(p + 0x24, 3, 0);  // shown
        mem.write32(p + 0x2C, 5, 0);  // step, delay, timer of an earlier phase
        mem.write32(p + 0x30, 6, 0);
        mem.write32(p + 0x34, 7, 0);
        mem.write32(p + 0x70, p + 0x400, 0);
        mem.write32(p + 0x400 + 0x38, bits(123.0f), 0);
        mem.write32(p + 0x400 + 0x3C, bits(panels <= 2 ? -5.0f : 0.0f), 0);  // the game places its two; a new one is at 0
        mem.write32(p + 0x400 + 0x40, bits(panels <= 2 ? 2.0f : 0.0f), 0);
        mem.write32(p + 0x400 + 0x58, p + 0x500, 0);
        mem.write32(p + 0x500 + 4, p + 0x540, 0);
        mem.write32(p + 0x540 + 0x7C, p + 0x600, 0);
        mem.write32(p + 0x600 + 0xC, p + 0x700, 0);
        const uint32_t root = pane(p + 0x700, "RootPane", 0, 999.0f, 999.0f);  // its own translation never counts
        const uint32_t base = pane(p + 0x900, "N_base", root, 0.0f, 5.0f);
        const uint32_t info = pane(p + 0x1C00, "N_info", base, -12.0f, -7.0f);
        pane(p + 0x1D00, "I_a", info, -196.0f, -184.0f);
        pane(p + 0x1E00, "I_b", info, 12.0f, -280.0f);
        pane(p + 0x1F00, "I_c", base, 100.0f, 50.0f);
        // button list (three stops, not laid out yet) and the cursor with its ring size (current, target)
        mem.write32(p + 0x78, p + 0x1400, 0);
        mem.write32(p + 0x1400 + 0x5C, p + 0x1440, 0);
        mem.write32(p + 0x1400 + 0x60, p + 0x1440 + 12, 0);
        for (uint32_t i = 0; i < 3; ++i) mem.write32(p + 0x1440 + i * 4, p + 0x1500 + i * 0x100, 0);
        mem.write32(p + 0x7C, p + 0x1800, 0);
        ring_size(p, 0.5f, 0.25f);
        const uint32_t blue = pane(p + 0xD00, "W_blue", base);
        const uint32_t label = pane(p + 0xF00, "W_label", base);
        const uint32_t title = pane(p + 0x1100, "T_title", base);
        pane(p + 0xB00, "W_blue_s", base);  // a longer name with the same start, met first: not a match
        // window W_blue: content material + two frame materials, each -> texmap -> texture
        mem.write8(blue + 0xCD, 2, 0);
        mem.write32(blue + 0xD0, blue + 0x100, 0);
        for (uint32_t i = 0; i < 3; ++i) {
            const uint32_t material = blue + 0x120 + i * 0x10, map = blue + 0x150 + i * 0x20, tex = p + 0x200 + i * 0x90;
            if (i == 0) mem.write32(blue + 0xD4, material, 0);
            else mem.write32(blue + 0x100 + (i - 1) * 8 + 4, material, 0);
            mem.write32(material + 0xC, map, 0);
            mem.write32(map + 0x18, tex, 0);
            mem.write32(tex + 0x84, 0x00010203, 0);
        }
        mem.write8(label + 0xCD, 0, 0);
        mem.write32(label + 0xD4, label + 0x120, 0);
        mem.write32(label + 0x120 + 0xC, label + 0x150, 0);
        mem.write32(label + 0x150 + 0x18, p + 0x200 + 3 * 0x90, 0);
        mem.write32(p + 0x200 + 3 * 0x90 + 0x84, 0x00010203, 0);
        mem.write32(title + 0xA4, title + 0x100, 0);
        mem.write8(title + 0xD0, 0x1A, 0);
        const char* text = "Player 2";
        for (uint32_t i = 0; i <= 8; ++i) mem.write16(title + 0x100 + i * 2, static_cast<uint16_t>(text[i]), 0);
        return p;
    }
    // The screen with its two panels, in the co-op mode, active.
    void open_screen(uint32_t state = 2, uint32_t mode = 2) {
        add_task("Screen", kScreen);
        mem.write32(kScreen + 0x24, state, 0);
        mem.write32(kScreen + 0x38, mode, 0);
        const uint32_t p0 = make_panel(), p1 = make_panel();
        mem.write32(kScreen + 0x70, p0, 0);
        mem.write32(kScreen + 0x74, p1, 0);
    }
    uint32_t p0() { return mem.read32(kScreen + 0x70, 0); }
    uint32_t p1() { return mem.read32(kScreen + 0x74, 0); }
    void claim(uint32_t panel, uint32_t device, uint32_t state = 1) {
        mem.write32(panel + 0x38, state, 0);
        mem.write8(panel + 0x50, static_cast<uint8_t>(device), 0);
    }
    float x(uint32_t panel) {
        float v;
        const uint32_t w = mem.read32(panel + 0x400 + 0x38, 0);
        std::memcpy(&v, &w, sizeof v);
        return v;
    }
    // What the game does when a panel is claimed: the stops at origin + scale * offset, the cursor on stop `on`
    // (dy = the game's own offset for some stops).
    void ring_size(uint32_t panel, float w, float h) {  // the game's setSize: both vectors, z 1
        for (uint32_t at : {0x104u, 0x110u}) {
            mem.write32(panel + 0x1800 + at, bits(w), 0);
            mem.write32(panel + 0x1800 + at + 4, bits(h), 0);
            mem.write32(panel + 0x1800 + at + 8, bits(1.0f), 0);
        }
    }
    void stops_only(uint32_t panel, float ox, float oy, float scale) {
        for (uint32_t i = 0; i < 3; ++i) {
            mem.write32(panel + 0x1500 + i * 0x100 + 0x38, bits(ox + scale * kLx[i]), 0);
            mem.write32(panel + 0x1500 + i * 0x100 + 0x3C, bits(oy + scale * kLy[i]), 0);
        }
    }
    bool ring_is(uint32_t panel, uint32_t at, float w, float h, float z) {
        const float a = f(panel + 0x1800 + at) - w, b = f(panel + 0x1800 + at + 4) - h, c = f(panel + 0x1800 + at + 8) - z;
        return a < 0.0001f && a > -0.0001f && b < 0.0001f && b > -0.0001f && c < 0.0001f && c > -0.0001f;
    }
    void lay_out(uint32_t panel, float ox, float oy, float scale, uint32_t on, float dy = 0.0f) {
        ring_size(panel, 0.5f, 0.25f);
        for (uint32_t i = 0; i < 3; ++i) {
            mem.write32(panel + 0x1500 + i * 0x100 + 0x38, bits(ox + scale * kLx[i]), 0);
            mem.write32(panel + 0x1500 + i * 0x100 + 0x3C, bits(oy + scale * kLy[i]), 0);
        }
        for (uint32_t at : {0x38u, 0xF0u}) {
            mem.write32(panel + 0x1800 + at, bits(ox + scale * kLx[on]), 0);
            mem.write32(panel + 0x1800 + at + 4, bits(oy + scale * kLy[on] + dy), 0);
        }
    }
    float f(uint32_t at) {
        float v;
        const uint32_t w = mem.read32(at, 0);
        std::memcpy(&v, &w, sizeof v);
        return v;
    }
    bool stop_at(uint32_t panel, uint32_t i, float x, float y) {
        const float dx = f(panel + 0x1500 + i * 0x100 + 0x38) - x, dy = f(panel + 0x1500 + i * 0x100 + 0x3C) - y;
        return dx < 0.01f && dx > -0.01f && dy < 0.01f && dy > -0.01f;
    }
    bool cursor_at(uint32_t panel, uint32_t at, float x, float y) {
        const float dx = f(panel + 0x1800 + at) - x, dy = f(panel + 0x1800 + at + 4) - y;
        return dx < 0.01f && dx > -0.01f && dy < 0.01f && dy > -0.01f;
    }
    uint32_t scale_bits(uint32_t panel, uint32_t axis = 0) { return mem.read32(panel + 0x700 + 0x34 + axis * 4, 0); }
    uint32_t sel(uint32_t panel, uint32_t i) { return mem.read32(panel + 0x200 + i * 0x90 + 0x84, 0); }
    uint16_t title_char(uint32_t panel, uint32_t i) { return mem.read16(panel + 0x1100 + 0x100 + i * 2, 0); }
};

// Plays the guest for the two creation calls; returns the third panel.
uint32_t create_third(Rig& r, xp::Panel& s, uint32_t connected = kThree) {
    auto f = s.on_frame(r.mem, connected);
    test::require(f.fn == 0x02000200 && f.a0 == 0xC0DE0000 && f.a1 == 7 && std::strcmp(f.what, "ctx") == 0,
                  "first the constructor's context");
    s.after_call(r.mem, 0x10007000);
    f = s.on_frame(r.mem, connected);
    test::require(f.fn == 0x02000100 && f.a0 == 0 && f.a1 == 0x10007000 && f.a2 == 0x91 && f.a3 == 1 &&
                      std::strcmp(f.what, "create") == 0,
                  "then the game's constructor (it allocates: this = 0)");
    const uint32_t third = r.make_panel();
    s.after_call(r.mem, third);
    return third;
}

void test_parse() {
    const xp::Spec s = xp::parse_spec(kSpec);
    test::require(s.root == 0x10000010 && s.ctor == 0x02000100 && s.ctx_fn == 0x02000200 && s.ctx_obj == 0x10000020 &&
                      s.claim_fn == 0x02000300 && s.press_fn == 0x02000400,
                  "addresses");
    test::require(s.screen == "Screen" && s.panel == "Panel" && s.title == "T_title", "names");
    test::require(s.tint.size() == 2 && s.tint[0] == "W_blue" && s.tint[1] == "W_label", "tint list");
    test::require(s.x2a == -296 && s.x2b == 296 && s.x3a == -416 && s.x3b == 0 && s.x3c == 416 && s.scale == 70,
                  "positions are decimal and signed");
    test::require(s.has_expect && s.expect == 0x3884AA44 && s.expect_at == 0x3C, "expect");
    test::require(s.state == 0x24 && s.hold == 0x34 && s.panels == 0x70 && s.p_claim == 0x38 && s.p_dev == 0x50 &&
                      s.sel == 0x00020103 && s.close_frames == 0,
                  "layout defaults");
    const std::string base = "root=1,screen=S,panel=P,ctor=2,ctx_fn=3,ctx_obj=4,claim_fn=5,press_fn=6";
    test::require(xp::parse_spec(base + ",p_claim=40, hold=30 ,").p_claim == 0x40, "offsets are keys; spaces, trailing comma");
    test::require(xp::parse_spec(base).tint.empty() && xp::parse_spec(base).title.empty() && !xp::parse_spec(base).has_expect &&
                      xp::parse_spec(base).items.empty(),
                  "tint, title, items and expect are optional");
    const xp::Spec st = xp::parse_spec(kSpecStops);
    test::require(st.items.size() == 3 && st.items[0] == "I_a" && st.items[2] == "I_c" && st.tint.size() == 2,
                  "items list (tint list untouched)");
    test::require(st.p_group == 0x78 && st.g_items == 0x5C && st.i_pos == 0x38 && st.p_cursor == 0x7C && st.c_target == 0xF0,
                  "stop layout defaults");
    test::require_throws([&] { xp::parse_spec(base + ",items=I_a"); }, "items needs", "one stop cannot give a scale");
    test::require_throws([&] { xp::parse_spec(base + ",items=a+b+c+d+e+f+g+h+i+j+k+l+m+n+o+p+q"); }, "items needs", "17 stops");
    test::require_throws([] { xp::parse_spec("root=1,screen=S,panel=P,ctor=2,ctx_fn=3,ctx_obj=4,claim_fn=5"); },
                         "needs root", "press_fn missing");
    test::require_throws([] { xp::parse_spec("root=1,panel=P,ctor=2,ctx_fn=3,ctx_obj=4,claim_fn=5,press_fn=6"); },
                         "needs root", "screen missing");
    test::require_throws([&] { xp::parse_spec(base + ",foo=1"); }, "unknown key", "unknown key");
    test::require_throws([&] { xp::parse_spec(base + ",ctor=XYZ"); }, "bad value", "bad hex");
    test::require_throws([&] { xp::parse_spec(base + ",ctor"); }, "no '='", "no equals");
    test::require_throws([&] { xp::parse_spec(base + ",scale=5"); }, "scale", "scale range low");
    test::require_throws([&] { xp::parse_spec(base + ",scale=100"); }, "scale", "scale range high");
    test::require_throws([&] { xp::parse_spec(base + ",hold=-4"); }, "bad value", "negative offset");
    test::require_throws([&] { xp::parse_spec(base + ",close_frames=601"); }, "close_frames", "close bound");
    test::require_throws([&] { xp::parse_spec(base + ",screen=ABCDEFGHIJKLMNOPQRST"); }, "19 characters", "long name");
    test::require_throws([] { xp::parse_spec("root=0,screen=S,panel=P,ctor=2,ctx_fn=3,ctx_obj=4,claim_fn=5,press_fn=6"); },
                         "must be addresses", "null root");
}

void test_enabled() {
    test::require(xp::enabled_in(nullptr) && xp::enabled_in("") && xp::enabled_in("1"), "on unless switched off");
    test::require(!xp::enabled_in("0"), "0 = off");
}

void test_version() {
    Rig r;
    xp::Panel s(xp::parse_spec(kSpec));
    test::require(s.check_version(r.mem), "expected word");
    r.mem.write32(0x02000100 + 0x3C, 0x60000000, 0);
    test::require(!s.check_version(r.mem), "other word = other version");
    xp::Panel unmapped(xp::parse_spec("root=1,screen=S,panel=P,ctor=30000000,ctx_fn=3,ctx_obj=4,claim_fn=5,press_fn=6,expect=1"));
    test::require(!unmapped.check_version(r.mem), "unmapped = no");
    xp::Panel none(xp::parse_spec("root=1,screen=S,panel=P,ctor=30000000,ctx_fn=3,ctx_obj=4,claim_fn=5,press_fn=6"));
    test::require(none.check_version(r.mem), "no expect = yes");
}

// No screen, an empty manager, an unmapped root: nothing happens.
void test_idle() {
    Rig r;
    xp::Panel s(xp::parse_spec(kSpec));
    for (int i = 0; i < 5; ++i) test::require(s.on_frame(r.mem, kThree).fn == 0, "no screen: no call");
    r.add_task("Other", 0x10040000);
    test::require(s.on_frame(r.mem, kThree).fn == 0 && s.on_frame(r.mem, kThree).screen == 0, "another task only");
    r.mem.write32(0x10000010, 0, 0);
    test::require(s.on_frame(r.mem, kThree).fn == 0, "no manager");
    r.mem.write32(0x10000010, 0x70000000, 0);
    test::require(s.on_frame(r.mem, kThree).fn == 0, "unmapped manager: no fault");
}

// Two controllers (main pad + one): the game's screen is left exactly as it is.
void test_two_controllers_untouched() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    for (int i = 0; i < 10; ++i) {
        const auto f = s.on_frame(r.mem, kTwo);
        test::require(f.fn == 0 && f.screen == Rig::kScreen && f.third == 0, "no third panel");
    }
    test::require(s.on_frame(r.mem, 0).fn == 0 && s.on_frame(r.mem, 0b100).fn == 0, "none / one other channel");
    test::require(r.x(r.p0()) == 123.0f && r.x(r.p1()) == 123.0f && r.scale_bits(r.p0()) == bits(1.0f), "panels untouched");
    test::require(s.creates() == 0 && s.decision() == xp::Decision::unknown, "nothing created");
}

// Three controllers: the two panels shrink and move, the third is created by the game's constructor, placed,
// opened, tinted and retitled.
void test_three_controllers() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s);
    test::require(r.x(r.p0()) == -416.0f && r.x(r.p1()) == 0.0f, "the game's panels moved before the third exists");
    test::require(r.scale_bits(r.p0()) == bits(0.7f) && r.scale_bits(r.p0(), 1) == bits(0.7f) &&
                      r.scale_bits(r.p1()) == bits(0.7f),
                  "70 % on both axes");
    test::require(r.mem.read32(r.p0() + 0x400 + 0x3C, 0) == bits(-5.0f), "y untouched");
    test::require(s.creates() == 1 && s.third() == third, "created");
    test::require(r.x(third) == 416.0f && r.scale_bits(third) == bits(0.7f) && r.scale_bits(third, 1) == bits(0.7f),
                  "placed in the callback already (before its first update)");
    test::require(r.mem.read32(third + 0x24, 0) == 1 && r.mem.read32(third + 0x28, 0) == 3 &&
                      r.mem.read32(third + 0x2C, 0) == 0 && r.mem.read32(third + 0x30, 0) == 0 &&
                      r.mem.read32(third + 0x34, 0) == 0,
                  "opened the way the game's open() does");
    test::require(r.sel(third, 0) == 0x00010203 && r.title_char(third, 7) == '2', "not dressed yet");
    const auto f = s.on_frame(r.mem, kThree);
    test::require(f.fn == 0 && f.third == third, "found by the task walk, nothing to call (panels unclaimed)");
    test::require(r.sel(third, 0) == 0x00020103 && r.sel(third, 1) == 0x00020103 && r.sel(third, 2) == 0x00020103,
                  "window content + both frames: green and blue swapped");
    test::require(r.sel(third, 3) == 0x00020103, "the frameless label window too");
    test::require(s.tints() == 4, "four textures");
    test::require(r.title_char(third, 7) == '3' && r.title_char(third, 0) == 'P' && r.title_char(third, 8) == 0,
                  "Player 2 -> Player 3");
    test::require(r.mem.read8(third + 0x1100 + 0xD0, 0) == 0x3A && r.mem.read8(r.p1() + 0x1100 + 0xD0, 0) == 0x1A,
                  "the text box's changed bit, on the third panel only");
    test::require(r.mem.read32(third + 0x400 + 0x3C, 0) == bits(-5.0f) && r.mem.read32(third + 0x400 + 0x40, 0) == bits(2.0f),
                  "y and z like the first panel");
    test::require(r.sel(r.p0(), 0) == 0x00010203 && r.sel(r.p1(), 0) == 0x00010203 && r.title_char(r.p1(), 7) == '2',
                  "the game's panels keep colour and title");
    // the game's own setPosition (or an animation) moves the panels: put back every frame
    r.mem.write32(third + 0x400 + 0x38, bits(296.0f), 0);
    r.mem.write32(r.p1() + 0x700 + 0x34, bits(1.0f), 0);
    s.on_frame(r.mem, kThree);
    test::require(r.x(third) == 416.0f && r.scale_bits(r.p1()) == bits(0.7f), "kept in place");
    // steady: no more calls, no more writes
    for (int i = 0; i < 20; ++i) test::require(s.on_frame(r.mem, kThree).fn == 0, "steady");
    test::require(s.tints() == 4 && s.creates() == 1, "dressed once");
}

// The screen opening (state 1) counts; loading (no panels yet) and other modes do not.
void test_states_and_modes() {
    {
        Rig r;
        r.open_screen(1);
        xp::Panel s(xp::parse_spec(kSpec));
        test::require(s.on_frame(r.mem, kThree).fn == 0x02000200, "opening: create");
    }
    {
        Rig r;
        r.open_screen(2, 0);
        xp::Panel s(xp::parse_spec(kSpec));
        for (int i = 0; i < 3; ++i) test::require(s.on_frame(r.mem, kThree).fn == 0, "settings mode: the game's screen");
        test::require(r.x(r.p0()) == 123.0f, "untouched");
    }
    {
        Rig r;
        r.open_screen();
        r.mem.write32(Rig::kScreen + 0x74, 0, 0);
        xp::Panel s(xp::parse_spec(kSpec));
        const auto f = s.on_frame(r.mem, kThree);
        test::require(f.fn == 0 && f.screen == Rig::kScreen && f.third == 0, "a panel missing: still loading");
        test::require(r.x(r.p0()) == 123.0f, "nothing moved while loading");
        r.mem.write32(Rig::kScreen + 0x70, 0, 0);
        test::require(s.on_frame(r.mem, kThree).fn == 0, "both missing");
    }
}

// A failed constructor (0) is tried again from the context call.
void test_create_failed() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    test::require(s.on_frame(r.mem, kThree).fn == 0x02000200, "ctx");
    s.after_call(r.mem, 0x10007000);
    test::require(s.on_frame(r.mem, kThree).fn == 0x02000100, "create");
    s.after_call(r.mem, 0);
    test::require(s.creates() == 0 && s.third() == 0, "nothing");
    test::require(s.on_frame(r.mem, kThree).fn == 0x02000200, "ctx again");
    s.call_failed();
    test::require(s.on_frame(r.mem, kThree).fn == 0x02000200, "a call that could not be made: again");
    s.after_call(r.mem, 0x10007000);
    test::require(s.on_frame(r.mem, kThree).fn == 0x02000100, "create");
    s.call_failed();
    test::require(s.on_frame(r.mem, kThree).fn == 0x02000200, "a constructor that could not be called: context again");
}

// Claim: the game's own two panels first; then a press on a free connected controller claims the third.
void test_claim() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s);
    for (int i = 0; i < 3; ++i) test::require(s.on_frame(r.mem, kThree).fn == 0, "both game panels free: no press read");
    r.claim(r.p0(), 0);
    test::require(s.on_frame(r.mem, kThree).fn == 0, "player 2's panel still free: the game's rule comes first");
    r.claim(r.p1(), 2);  // the controller on KPAD 1 took player 2's panel
    auto f = s.on_frame(r.mem, kThree);
    test::require(f.fn == 0x02000400 && f.a0 == 1 && f.a1 == 1 && std::strcmp(f.what, "press") == 0,
                  "the free controller is id 1 (KPAD 0)");
    s.after_call(r.mem, 0x10);  // other buttons
    f = s.on_frame(r.mem, kThree);
    test::require(f.fn == 0x02000400 && f.a0 == 1, "not pressed: asked again");
    s.after_call(r.mem, 0x30);
    f = s.on_frame(r.mem, kThree);
    test::require(f.fn == 0x02000300 && f.a0 == third && f.a1 == 1 && std::strcmp(f.what, "claim") == 0,
                  "pressed: the game's claim(panel, controller)");
    r.claim(third, 1);
    s.after_call(r.mem, 0);
    test::require(s.claims() == 1, "claimed");
    for (int i = 0; i < 5; ++i) test::require(s.on_frame(r.mem, kThree).fn == 0, "claimed: no more press reads");
}

// The press read never asks a controller that owns a panel, an unplugged one, or the main pad; with two free
// controllers they take turns.
void test_claim_candidates() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    create_third(r, s, 0b111);
    r.claim(r.p0(), 0);
    r.claim(r.p1(), 1);
    uint32_t asked[4] = {};
    for (int i = 0; i < 4; ++i) {
        const auto f = s.on_frame(r.mem, 0b111);
        test::require(f.fn == 0x02000400, "press read");
        asked[i] = f.a0;
        s.after_call(r.mem, 0);
    }
    test::require(asked[0] != asked[1] && asked[0] == asked[2] && asked[1] == asked[3], "turns");
    test::require((asked[0] == 2 || asked[0] == 3) && (asked[1] == 2 || asked[1] == 3), "ids 2 and 3 only");
    // a press, then that controller is unplugged before the claim: no claim
    auto f = s.on_frame(r.mem, 0b111);
    const uint32_t dev = f.a0;
    s.after_call(r.mem, 0x20);
    const uint32_t without = 0b111 & ~(1u << (dev - 1));
    f = s.on_frame(r.mem, without);
    test::require(f.fn == 0x02000400 && f.a0 != dev, "the unplugged controller does not claim; the other is asked");
    s.after_call(r.mem, 0);
    // a press, then the game gives that controller player 2's panel in the same frame: no double claim
    f = s.on_frame(r.mem, 0b111);
    const uint32_t dev2 = f.a0;
    s.after_call(r.mem, 0x20);
    r.claim(r.p1(), dev2);
    f = s.on_frame(r.mem, 0b111);
    test::require(f.fn == 0x02000400 && f.a0 != dev2 && f.a0 != 0, "no claim by a controller that owns a panel");
}

// While the third panel is claimed and not confirmed, the screen's all-confirmed timer is held at 0.
void test_hold() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s);
    r.claim(r.p0(), 0, 2);
    r.claim(r.p1(), 2, 2);
    r.mem.write32(Rig::kScreen + 0x34, 9, 0);
    auto f = s.on_frame(r.mem, kThree);
    test::require(r.mem.read32(Rig::kScreen + 0x34, 0) == 9, "third panel free: the game goes on without player 3");
    s.after_call(r.mem, 0);
    r.claim(third, 1);
    s.on_frame(r.mem, kThree);
    test::require(r.mem.read32(Rig::kScreen + 0x34, 0) == 0, "claimed, not confirmed: held");
    r.mem.write32(Rig::kScreen + 0x34, 1, 0);
    s.on_frame(r.mem, kThree);
    test::require(r.mem.read32(Rig::kScreen + 0x34, 0) == 0, "every frame");
    r.claim(third, 1, 2);
    r.mem.write32(Rig::kScreen + 0x34, 5, 0);
    f = s.on_frame(r.mem, kThree);
    test::require(r.mem.read32(Rig::kScreen + 0x34, 0) == 5 && f.fn == 0, "confirmed: released");
}

// Closing: the decision is taken, the panel closes and is destroyed through its own destructor.
void test_close_joined() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s);
    s.on_frame(r.mem, kThree);
    r.claim(third, 1, 2);
    r.mem.write32(third + 0x24, 3, 0);
    r.mem.write32(Rig::kScreen + 0x24, 3, 0);
    const auto f = s.on_frame(r.mem, kThree);
    test::require(s.decision() == xp::Decision::joined, "confirmed = joined");
    test::require(f.fn == kDtor && f.a0 == third && f.a1 == 3 && std::strcmp(f.what, "destroy") == 0,
                  "destructor(panel, 3) at once (close_frames 0)");
    test::require(r.mem.read32(third + 0x24, 0) == 2 && r.mem.read32(third + 0x28, 0) == 3, "close phase stored");
    r.remove_task(third);
    s.after_call(r.mem, 0);
    test::require(s.destroys() == 1 && s.third() == 0, "gone");
    for (int i = 0; i < 5; ++i) test::require(s.on_frame(r.mem, kThree).fn == 0, "closing: no new panel");
    test::require(s.decision() == xp::Decision::joined, "the decision stays while the screen closes");
    r.remove_task(Rig::kScreen);
    test::require(s.on_frame(r.mem, kThree).fn == 0 && s.decision() == xp::Decision::joined, "and after it");
}

void test_close_declined_and_unknown() {
    {
        Rig r;
        r.open_screen();
        xp::Panel s(xp::parse_spec(std::string(kSpec) + ",close_frames=2"));
        const uint32_t third = create_third(r, s);
        r.claim(third, 1, 1);  // claimed but never confirmed
        r.mem.write32(Rig::kScreen + 0x24, 3, 0);
        test::require(s.on_frame(r.mem, kThree).fn == 0 && s.decision() == xp::Decision::declined, "declined; closing");
        r.mem.write32(third + 0x24, 7, 0);  // the panel's own close animation moves on
        test::require(s.on_frame(r.mem, kThree).fn == 0, "close frame 2");
        test::require(r.mem.read32(third + 0x24, 0) == 7, "the close phase is stored once");
        test::require(s.on_frame(r.mem, kThree).fn == kDtor, "then destroyed");
    }
    {
        Rig r;
        r.open_screen();
        xp::Panel s(xp::parse_spec(kSpec));
        const uint32_t third = create_third(r, s);
        r.mem.write32(Rig::kScreen + 0x24, 3, 0);
        const auto f = s.on_frame(r.mem, kThree);
        test::require(f.fn == kDtor && s.decision() == xp::Decision::declined, "shown and left free = declined");
        r.remove_task(third);
        s.after_call(r.mem, 0);
        // the next screen without a third controller: not asked, so a later hot-plug may join
        r.mem.write32(Rig::kScreen + 0x24, 2, 0);
        s.on_frame(r.mem, kTwo);
        r.mem.write32(Rig::kScreen + 0x24, 3, 0);
        s.on_frame(r.mem, kTwo);
        test::require(s.decision() == xp::Decision::unknown, "not on offer = unknown");
    }
}

// Hot-plug while the screen is open, and the controller leaving again: the panel goes and the game's two return
// to their own places.
void test_hot_plug() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    for (int i = 0; i < 5; ++i) test::require(s.on_frame(r.mem, kTwo).fn == 0, "two controllers");
    const uint32_t third = create_third(r, s);  // the third controller arrives
    s.on_frame(r.mem, kThree);
    test::require(r.x(r.p0()) == -416.0f && r.x(third) == 416.0f, "three panels");
    auto f = s.on_frame(r.mem, kTwo);
    test::require(f.fn == kDtor && f.a0 == third, "unplugged: the third panel is destroyed");
    test::require(s.decision() == xp::Decision::unknown, "no decision by unplugging");
    r.remove_task(third);
    s.after_call(r.mem, 0);
    f = s.on_frame(r.mem, kTwo);
    test::require(f.fn == 0 && r.x(r.p0()) == -296.0f && r.x(r.p1()) == 296.0f, "the game's places");
    test::require(r.scale_bits(r.p0()) == bits(1.0f) && r.scale_bits(r.p0(), 1) == bits(1.0f) &&
                      r.scale_bits(r.p1()) == bits(1.0f),
                  "full size");
    r.mem.write32(r.p0() + 0x400 + 0x38, bits(-300.0f), 0);  // the game moves a full-size panel: not ours to undo
    s.on_frame(r.mem, kTwo);
    test::require(r.x(r.p0()) == -300.0f, "only panels this code scaled are put back");
    // and back in
    const uint32_t again = create_third(r, s);
    test::require(s.creates() == 2 && again != third, "created again");
    // a context from before the unplug is not reused
    f = s.on_frame(r.mem, kTwo);
    r.remove_task(again);
    s.after_call(r.mem, 0);
    test::require(s.on_frame(r.mem, kThree).fn == 0x02000200, "ctx first");
    s.after_call(r.mem, 0x10007000);
    s.on_frame(r.mem, kTwo);
    test::require(s.on_frame(r.mem, kThree).fn == 0x02000200, "ctx again after an unplug in between");
}

// The screen vanished with our panel still alive (an abort): destroyed, then nothing.
void test_orphan() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s);
    r.remove_task(Rig::kScreen);
    auto f = s.on_frame(r.mem, kThree);
    test::require(f.fn == kDtor && f.a0 == third && f.a1 == 3, "orphan destroyed");
    r.remove_task(third);
    s.after_call(r.mem, 0);
    test::require(s.on_frame(r.mem, kThree).fn == 0 && s.destroys() == 1, "once");
    // a remembered panel whose memory is no panel any more: forgotten, no call
    Rig q;
    q.open_screen();
    xp::Panel t(xp::parse_spec(kSpec));
    const uint32_t gone = create_third(q, t);
    q.remove_task(Rig::kScreen);
    q.mem.write32(gone + 0x20, 0, 0);
    test::require(t.on_frame(q.mem, kThree).fn == 0 && t.third() == 0, "no vtable: forgotten");
    // a destroy call that could not be made is not repeated
    Rig u;
    u.open_screen();
    xp::Panel v(xp::parse_spec(kSpec));
    create_third(u, v);
    u.remove_task(Rig::kScreen);
    test::require(v.on_frame(u.mem, kThree).fn == kDtor, "destroy");
    v.call_failed();
    test::require(v.third() == 0, "given up");
}

// After a savestate load (reset) a third panel in the loaded world is found by the task walk: not created twice.
void test_adopt_after_load() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s);
    s.on_frame(r.mem, kThree);
    s.reset();
    test::require(s.third() == 0 && s.creates() == 1 && s.tints() == 4 && s.decision() == xp::Decision::unknown,
                  "reset keeps the counters only");
    const auto f = s.on_frame(r.mem, kThree);
    test::require(f.fn == 0 && f.third == third && s.third() == third && s.creates() == 1, "adopted");
    // a loaded world with a third panel but two controllers now: destroyed
    s.reset();
    test::require(s.on_frame(r.mem, kTwo).fn == kDtor, "adopted and destroyed");
}

// The pane search is bounded and exact; a missing pane means "not dressed yet" (retried), never a fault.
void test_dress_retry() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = r.next_panel();
    create_third(r, s);
    r.mem.write32(third + 0x1100 + 0xA4, 0, 0);  // the title has no text buffer yet
    s.on_frame(r.mem, kThree);
    test::require(r.sel(third, 0) == 0x00020103 && r.title_char(third, 7) == '2', "tinted, title waits");
    r.mem.write32(third + 0x1100 + 0xA4, third + 0x1100 + 0x100, 0);
    s.on_frame(r.mem, kThree);
    test::require(r.title_char(third, 7) == '3', "retried");
    test::require(s.tints() == 4, "no double tint count");
    // a layout that is not there yet: no fault
    Rig q;
    q.open_screen();
    xp::Panel t(xp::parse_spec(kSpec));
    const uint32_t p = create_third(q, t);
    q.mem.write32(p + 0x70, 0, 0);
    test::require(t.on_frame(q.mem, kThree).fn == 0, "no layout: nothing");
    q.mem.write32(p + 0x70, p + 0x400, 0);
    q.mem.write32(p + 0x500 + 4, 0, 0);
    test::require(t.on_frame(q.mem, kThree).fn == 0 && q.sel(p, 0) == 0x00010203, "no layout object: nothing");
    // only the first matching character changes
    Rig w;
    w.open_screen();
    xp::Panel v(xp::parse_spec(kSpec));
    const uint32_t p3 = w.next_panel();
    create_third(w, v);
    w.mem.write16(p3 + 0x1100 + 0x100 + 2, '2', 0);  // "P2ayer 2"
    v.on_frame(w.mem, kThree);
    test::require(w.title_char(p3, 1) == '3' && w.title_char(p3, 7) == '2', "the first only");
}

// The cursor stops and the cursor move with their panel (USER picture u1: the P1 cursor ring stayed at the old
// OK button, full size).
void test_stops_follow() {
    Rig r;
    r.open_screen();
    r.claim(r.p0(), 0);
    r.lay_out(r.p0(), -296.0f, -5.0f, 1.0f, 1);  // the game laid panel 1 out at its own place, cursor on stop 1
    xp::Panel s(xp::parse_spec(kSpecStops));
    const uint32_t third = create_third(r, s);
    const uint32_t p0 = r.p0();
    for (uint32_t i = 0; i < 3; ++i)
        test::require(r.stop_at(p0, i, -416.0f + 0.7f * kLx[i], -5.0f + 0.7f * kLy[i]), "stop = new place + 70 % of its offset");
    test::require(r.cursor_at(p0, 0x38, -416.0f, -5.0f + 0.7f * -282.0f) && r.cursor_at(p0, 0xF0, -416.0f, -5.0f + 0.7f * -282.0f),
                  "the cursor and its target went with stop 1");
    test::require(r.ring_is(p0, 0x104, 0.35f, 0.175f, 0.7f) && r.ring_is(p0, 0x110, 0.35f, 0.175f, 0.7f),
                  "the cursor ring (current and target size) at 70 %, z = the mark");
    test::require(s.fits() == 1, "one fit");
    test::require(r.f(r.p1() + 0x1500 + 0x38) == 0.0f && r.ring_is(r.p1(), 0x104, 0.5f, 0.25f, 1.0f) &&
                      r.f(third + 0x1500 + 0x38) == 0.0f,
                  "stops that are not laid out yet stay 0");
    for (int i = 0; i < 5; ++i) s.on_frame(r.mem, kThree);
    test::require(s.fits() == 1 && r.stop_at(p0, 0, -416.0f + 0.7f * kLx[0], -5.0f + 0.7f * kLy[0]) &&
                      r.ring_is(p0, 0x104, 0.35f, 0.175f, 0.7f),
                  "in place: no more writes, the ring is scaled once");
    // the game rewrites the stops alone (seen in run u3: unscaled at the panel's FIRST place), the cursor stays
    r.stops_only(p0, -296.0f, -5.0f, 1.0f);
    s.on_frame(r.mem, kThree);
    test::require(s.fits() == 2 && r.stop_at(p0, 1, -416.0f, -5.0f + 0.7f * -282.0f), "stops fitted again");
    test::require(r.cursor_at(p0, 0x38, -416.0f, -5.0f + 0.7f * -282.0f) && r.cursor_at(p0, 0xF0, -416.0f, -5.0f + 0.7f * -282.0f),
                  "a cursor that is not on one of the rewritten stops is not moved twice");
    // the game sets a new ring size for the next stop (current animates, target new): scaled again by the mark
    r.mem.write32(p0 + 0x1800 + 0x110, bits(0.8f), 0);
    r.mem.write32(p0 + 0x1800 + 0x114, bits(0.4f), 0);
    r.mem.write32(p0 + 0x1800 + 0x118, bits(1.0f), 0);
    s.on_frame(r.mem, kThree);
    test::require(r.ring_is(p0, 0x110, 0.56f, 0.28f, 0.7f) && r.ring_is(p0, 0x104, 0.35f, 0.175f, 0.7f), "new target size scaled, current kept");
    // the game lays the panel out again (a device change): unscaled at the panel's current origin, the cursor
    // moving to stop 0 with the game's own -10 offset
    r.lay_out(p0, -416.0f, -5.0f, 1.0f, 0, -10.0f);
    r.mem.write32(p0 + 0x1800 + 0x38, bits(-416.0f + 50.0f), 0);  // the cursor is still on its way
    r.mem.write32(p0 + 0x1800 + 0x3C, bits(-5.0f - 100.0f), 0);
    s.on_frame(r.mem, kThree);
    test::require(s.fits() == 3 && r.stop_at(p0, 2, -416.0f + 0.7f * kLx[2], -5.0f + 0.7f * kLy[2]), "fitted again");
    test::require(r.cursor_at(p0, 0xF0, -416.0f + 0.7f * kLx[0], -5.0f + 0.7f * (kLy[0] - 10.0f)), "target: the offset scales too");
    test::require(r.cursor_at(p0, 0x38, -416.0f + 0.7f * 50.0f, -5.0f + 0.7f * -100.0f), "a moving cursor keeps its relative place");
    // the third panel is claimed: the game lays it out at its own origin (the third panel's place)
    r.claim(r.p1(), 1);
    r.lay_out(third, 416.0f, -5.0f, 1.0f, 1);
    s.on_frame(r.mem, kThree);
    test::require(r.stop_at(third, 1, 416.0f, -5.0f + 0.7f * -282.0f) && r.ring_is(third, 0x110, 0.35f, 0.175f, 0.7f) &&
                      r.cursor_at(third, 0xF0, 416.0f, -5.0f + 0.7f * -282.0f) && s.fits() == 4,
                  "the third panel's stops, cursor and ring too");
    // the controller leaves: everything back at full size and at the game's places
    auto f = s.on_frame(r.mem, kTwo);
    test::require(f.fn == kDtor, "destroy");
    r.remove_task(third);
    s.after_call(r.mem, 0);
    s.on_frame(r.mem, kTwo);
    for (uint32_t i = 0; i < 3; ++i) test::require(r.stop_at(p0, i, -296.0f + kLx[i], -5.0f + kLy[i]), "the game's own stop");
    test::require(r.cursor_at(p0, 0xF0, -296.0f + kLx[0], -5.0f + kLy[0] - 10.0f) && r.ring_is(p0, 0x104, 0.5f, 0.25f, 1.0f) &&
                      r.ring_is(p0, 0x110, 0.5f, 0.25f, 1.0f),
                  "the cursor and its ring too");
}

// Stops that cannot be read as "origin + scale * offset" are left alone.
void test_stops_guards() {
    auto ready = [](Rig& r) {
        r.open_screen();
        r.claim(r.p0(), 0);
        r.lay_out(r.p0(), -296.0f, -5.0f, 1.0f, 1);
    };
    {
        Rig r;
        ready(r);
        xp::Panel s(xp::parse_spec(kSpec));  // no items in the spec
        create_third(r, s);
        test::require(r.stop_at(r.p0(), 1, -296.0f, -287.0f) && s.fits() == 0 && r.ring_is(r.p0(), 0x104, 0.5f, 0.25f, 1.0f),
                      "no items: untouched");
    }
    {
        Rig r;
        ready(r);
        r.mem.write8(r.p0() + 0x1E00 + 0x80, 'X', 0);  // pane I_b renamed: one stop pane missing
        xp::Panel s(xp::parse_spec(kSpecStops));
        create_third(r, s);
        test::require(r.stop_at(r.p0(), 0, -296.0f + kLx[0], -5.0f + kLy[0]) && s.fits() == 0, "a pane missing: untouched");
    }
    {
        Rig r;
        ready(r);
        r.mem.write32(r.p0() + 0x1400 + 0x60, r.p0() + 0x1440 + 8, 0);  // the game's list has two stops only
        xp::Panel s(xp::parse_spec(kSpecStops));
        create_third(r, s);
        test::require(r.stop_at(r.p0(), 0, -296.0f + kLx[0], -5.0f + kLy[0]) && s.fits() == 0, "a shorter list: untouched");
    }
    {
        Rig r;
        ready(r);
        r.mem.write32(r.p0() + 0x1500 + 0x38, 0x7FC00000, 0);  // not a number
        xp::Panel s(xp::parse_spec(kSpecStops));
        create_third(r, s);
        test::require(r.mem.read32(r.p0() + 0x1500 + 0x38, 0) == 0x7FC00000 && s.fits() == 0, "not a number: untouched");
    }
    {
        Rig r;
        ready(r);
        r.mem.write32(r.p0() + 0x78, 0, 0);  // no button list
        xp::Panel s(xp::parse_spec(kSpecStops));
        create_third(r, s);
        test::require(s.fits() == 0 && r.x(r.p0()) == -416.0f, "no list: the panel still moves");
        r.mem.write32(r.p0() + 0x78, r.p0() + 0x1400, 0);
        r.mem.write32(r.p0() + 0x7C, 0, 0);  // no cursor object: the stops alone
        s.on_frame(r.mem, kThree);
        test::require(s.fits() == 1 && r.stop_at(r.p0(), 1, -416.0f, -5.0f + 0.7f * -282.0f), "stops without a cursor");
    }
    {
        // stops the game computed from scaled global positions (already in place): nothing to do, but the cursor
        // layout still gets the scale
        Rig r;
        r.open_screen();
        r.claim(r.p0(), 0);
        r.lay_out(r.p0(), -416.0f, -5.0f, 0.7f, 1);
        xp::Panel s(xp::parse_spec(kSpecStops));
        create_third(r, s);
        test::require(s.fits() == 0 && r.ring_is(r.p0(), 0x104, 0.35f, 0.175f, 0.7f), "already fitted: the ring only");
        // a ring size that is no size (z 0 or not a number) is left alone; a target just outside the drop is no match
        r.mem.write32(r.p0() + 0x1800 + 0x118, 0, 0);
        r.mem.write32(r.p0() + 0x1800 + 0x110, bits(0.5f), 0);
        r.lay_out(r.p1(), 0.0f, -5.0f, 1.0f, 0, -13.0f);
        r.mem.write32(r.p1() + 0x1800 + 0x10C, 0x7FC00000, 0);
        r.claim(r.p1(), 1);
        s.on_frame(r.mem, kThree);
        test::require(r.f(r.p0() + 0x1800 + 0x110) == 0.5f && r.f(r.p1() + 0x1800 + 0x104) == 0.5f, "no mark: untouched");
        test::require(s.fits() == 1 && r.cursor_at(r.p1(), 0xF0, kLx[0], -5.0f + kLy[0] - 13.0f), "13 below a stop: not that stop's cursor");
    }
    {
        // the right scale at another origin (x only differs): moved
        Rig r;
        r.open_screen();
        r.claim(r.p0(), 0);
        r.lay_out(r.p0(), -296.0f, -5.0f, 0.7f, 1);
        xp::Panel s(xp::parse_spec(kSpecStops));
        create_third(r, s);
        test::require(s.fits() == 1 && r.stop_at(r.p0(), 0, -416.0f + 0.7f * kLx[0], -5.0f + 0.7f * kLy[0]), "origin x");
        const uint64_t fits = s.fits();
        s.reset();
        test::require(s.fits() == fits, "the fit count survives a reset");
    }
}

// Review fixes 12-31.
void test_joined_device() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s, 0b111);
    r.claim(r.p0(), 0, 2);
    r.claim(r.p1(), 1, 2);
    r.claim(third, 3, 2);  // the third controller of three extra ones confirmed
    s.on_frame(r.mem, 0b111);
    test::require(s.joined_device() == 0 && !s.joined_gamepad(), "nothing while the screen is open");
    r.mem.write32(Rig::kScreen + 0x24, 3, 0);
    s.on_frame(r.mem, 0b111);
    test::require(s.decision() == xp::Decision::joined && s.joined_device() == 3 && !s.joined_gamepad(), "the controller that confirmed");
    // the next screen is closed without a third panel: nobody chose
    Rig q;
    q.open_screen();
    xp::Panel t(xp::parse_spec(kSpec));
    const uint32_t other = create_third(q, t);
    q.claim(other, 2, 1);  // claimed, not confirmed
    q.mem.write32(Rig::kScreen + 0x24, 3, 0);
    t.on_frame(q.mem, kThree);
    test::require(t.decision() == xp::Decision::declined && t.joined_device() == 0 && !t.joined_gamepad(), "declined: no controller");
    {   // review 3: confirmed on the GamePad (controller id 0)
        Rig g;
        g.open_screen();
        xp::Panel u(xp::parse_spec(kSpec));
        const uint32_t p3 = create_third(g, u);
        g.claim(g.p0(), 1, 2);
        g.claim(g.p1(), 2, 2);
        g.claim(p3, 0, 2);
        g.mem.write32(Rig::kScreen + 0x24, 3, 0);
        u.on_frame(g.mem, kThree);
        test::require(u.decision() == xp::Decision::joined && u.joined_gamepad(), "joined on the GamePad");
    }
    // joined, then a later screen with two controllers only closes: the old choice is gone
    r.remove_task(third);
    r.mem.write32(Rig::kScreen + 0x24, 2, 0);
    s.on_frame(r.mem, kTwo);
    test::require(s.joined_device() == 3, "still the choice while the next screen is open");
    r.mem.write32(Rig::kScreen + 0x24, 3, 0);
    s.on_frame(r.mem, kTwo);
    test::require(s.decision() == xp::Decision::unknown && s.joined_device() == 0 && !s.joined_gamepad(), "not asked: no controller");
}

// The manager took the third panel along (screen and panel records both gone, the memory still looks alive):
// no second destroy.
void test_orphan_already_gone() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s);
    r.remove_task(Rig::kScreen);
    r.remove_task(third);
    test::require(s.on_frame(r.mem, kThree).fn == 0 && s.third() == 0 && s.destroys() == 0, "forgotten, not destroyed");
    // a task with the panel's name owned by something else does not count
    Rig q;
    q.open_screen();
    xp::Panel t(xp::parse_spec(kSpec));
    const uint32_t gone = create_third(q, t);
    q.remove_task(Rig::kScreen);
    q.remove_task(gone);
    q.add_task("Panel", 0x10090000);
    q.add_task("Screen2", gone);
    test::require(t.on_frame(q.mem, kThree).fn == 0 && t.third() == 0, "other tasks do not keep it alive");
}

// Four controllers: the one that claimed the third panel leaves, two others stay. The screen may not wait for it.
void test_owner_unplugged() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s, 0b111);
    r.claim(r.p0(), 0);
    r.claim(r.p1(), 1);
    r.claim(third, 3);
    r.mem.write32(Rig::kScreen + 0x34, 9, 0);
    test::require(s.on_frame(r.mem, 0b111).fn == 0 && r.mem.read32(Rig::kScreen + 0x34, 0) == 0, "held while its owner is there");
    auto f = s.on_frame(r.mem, 0b011);
    test::require(f.fn == kDtor && f.a0 == third, "owner gone: the panel is replaced");
    r.remove_task(third);
    s.after_call(r.mem, 0);
    test::require(std::strcmp(s.on_frame(r.mem, 0b011).what, "ctx") == 0, "a fresh one for the controller that is left");
    // a confirmed panel too, and an owner id that is no controller
    Rig q;
    q.open_screen();
    xp::Panel t(xp::parse_spec(kSpec));
    const uint32_t c = create_third(q, t, 0b111);
    q.claim(c, 3, 2);
    test::require(t.on_frame(q.mem, 0b011).fn == kDtor, "confirmed and gone");
    q.claim(c, 7, 1);
    test::require(t.on_frame(q.mem, 0b1111).fn == kDtor, "id 7 is no controller");
    q.claim(c, 0, 1);
    test::require(t.on_frame(q.mem, 0b1111).fn == kDtor, "id 0 is the main pad, never the third panel's");
    q.claim(c, 4, 1);
    test::require(t.on_frame(q.mem, 0b1011).fn == 0, "id 4 connected: kept");
    q.claim(c, 3, 1);
    q.mem.write32(Rig::kScreen + 0x24, 1, 0);  // still opening: left to the game
    test::require(t.on_frame(q.mem, 0b011).fn == 0, "not while opening");
}

// A constructor whose panels never become tasks is not called for ever.
void test_create_capped() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    uint32_t creates = 0;
    for (int i = 0; i < 80; ++i) {
        const auto f = s.on_frame(r.mem, kThree);
        if (f.fn == 0) continue;
        if (std::strcmp(f.what, "ctx") == 0) {
            s.after_call(r.mem, 0x10007000);
        } else {
            test::require(std::strcmp(f.what, "create") == 0, "ctx / create only");
            ++creates;
            s.after_call(r.mem, r.make_panel(false));
        }
    }
    test::require(creates == 8, "eight tries a screen");
    // a new screen: again
    r.remove_task(Rig::kScreen);
    s.on_frame(r.mem, kThree);
    r.add_task("Screen", Rig::kScreen);
    bool again = false;
    for (int i = 0; i < 4; ++i) {
        const auto f = s.on_frame(r.mem, kThree);
        if (std::strcmp(f.what, "ctx") == 0) s.after_call(r.mem, 0x10007000);
        if (std::strcmp(f.what, "create") == 0) again = true;
    }
    test::require(again, "the count is per screen");
}

// Two controllers: a root pane scale that is the game's own (an opening animation) is not "ours to restore".
void test_two_controllers_game_scale() {
    Rig r;
    r.open_screen();
    r.mem.write32(r.p0() + 0x700 + 0x34, bits(0.9f), 0);
    r.mem.write32(r.p0() + 0x700 + 0x38, bits(0.9f), 0);
    xp::Panel s(xp::parse_spec(kSpec));
    for (int i = 0; i < 3; ++i) test::require(s.on_frame(r.mem, kTwo).fn == 0, "no call");
    test::require(r.x(r.p0()) == 123.0f && r.mem.read32(r.p0() + 0x700 + 0x34, 0) == bits(0.9f) &&
                      r.mem.read32(r.p0() + 0x700 + 0x38, 0) == bits(0.9f),
                  "the game's scale and place stay");
}

// The mode changes or the screen drops a panel while the third panel is alive: it goes at once.
void test_drop_on_mode_change() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s);
    r.mem.write32(Rig::kScreen + 0x38, 0, 0);
    auto f = s.on_frame(r.mem, kThree);
    test::require(f.fn == kDtor && f.a0 == third, "mode changed: destroyed");
    Rig q;
    q.open_screen();
    xp::Panel t(xp::parse_spec(kSpec));
    const uint32_t other = create_third(q, t);
    q.mem.write32(Rig::kScreen + 0x74, 0, 0);
    f = t.on_frame(q.mem, kThree);
    test::require(f.fn == kDtor && f.a0 == other, "a panel pointer cleared: destroyed");
    // a context fetched before the mode changed is not used later
    Rig u;
    u.open_screen();
    xp::Panel v(xp::parse_spec(kSpec));
    v.on_frame(u.mem, kThree);
    v.after_call(u.mem, 0x10007000);
    u.mem.write32(Rig::kScreen + 0x38, 0, 0);
    v.on_frame(u.mem, kThree);
    u.mem.write32(Rig::kScreen + 0x38, 2, 0);
    test::require(std::strcmp(v.on_frame(u.mem, kThree).what, "ctx") == 0, "the context is asked for again");
    Rig w;
    w.open_screen();
    xp::Panel x(xp::parse_spec(kSpec));
    x.on_frame(w.mem, kThree);
    x.after_call(w.mem, 0x10007000);
    const uint32_t keep = w.p1();
    w.mem.write32(Rig::kScreen + 0x74, 0, 0);
    x.on_frame(w.mem, kThree);
    w.mem.write32(Rig::kScreen + 0x74, keep, 0);
    test::require(std::strcmp(x.on_frame(w.mem, kThree).what, "ctx") == 0, "after a cleared panel pointer too");
}

// A panel this code did not make, met after its first look at a screen (an earlier screen's panel still
// closing), is the game's: never destroyed, never dressed.
void test_foreign_panel() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    test::require(s.on_frame(r.mem, kTwo).fn == 0, "two controllers: idle");
    const uint32_t foreign = r.make_panel();
    for (int i = 0; i < 3; ++i) test::require(s.on_frame(r.mem, kTwo).fn == 0, "the game's panel is not destroyed");
    for (int i = 0; i < 3; ++i) test::require(s.on_frame(r.mem, kThree).fn == 0, "and no third one beside it");
    test::require(r.x(foreign) == 123.0f && s.third() == 0, "untouched");
    r.remove_task(foreign);
    test::require(std::strcmp(s.on_frame(r.mem, kThree).what, "ctx") == 0, "gone: the third panel is on offer");
}

// The game's own two panels change colour with the third panel on offer and get their own back with two controllers.
void test_tint_game_panels() {
    const std::string spec = std::string(kSpec) + ",tint1=W_label,sel1=01000203,tint2=W_blue,sel2=02010003";
    const xp::Spec parsed = xp::parse_spec(spec);
    test::require(parsed.tint1.size() == 1 && parsed.tint1[0] == "W_label" && parsed.tint2.size() == 1 && parsed.tint2[0] == "W_blue" &&
                      parsed.sel1 == 0x01000203 && parsed.sel2 == 0x02010003 && parsed.tint.size() == 2,
                  "tint1 / tint2 keys");
    test::require(xp::parse_spec(kSpec).tint1.empty() && xp::parse_spec(kSpec).sel1 == 0x00010203 && xp::parse_spec(kSpec).sel2 == 0x00010203,
                  "optional, plain by default");
    Rig r;
    r.open_screen();
    xp::Panel s(parsed);
    const auto sel = [&](uint32_t panel, uint32_t i) { return r.mem.read32(panel + 0x200 + i * 0x90 + 0x84, 0); };
    s.on_frame(r.mem, kTwo);
    test::require(sel(r.p0(), 3) == 0x00010203 && sel(r.p1(), 0) == 0x00010203 && s.tints() == 0, "two controllers: plain");
    const uint32_t third = create_third(r, s);
    test::require(sel(r.p0(), 3) == 0x01000203 && sel(r.p0(), 0) == 0x00010203, "panel 1: its label only, sel1");
    test::require(sel(r.p1(), 0) == 0x02010003 && sel(r.p1(), 1) == 0x02010003 && sel(r.p1(), 2) == 0x02010003 &&
                      sel(r.p1(), 3) == 0x00010203,
                  "panel 2: its window (content + two frames), sel2");
    test::require(s.tints() == 4, "four textures so far");
    s.on_frame(r.mem, kThree);
    test::require(sel(third, 0) == 0x00020103 && sel(third, 3) == 0x00020103 && s.tints() == 8, "the third panel keeps tint / sel");
    // the game repaints a texture: not looked at again while the panel is the same (one pane walk a panel)
    r.mem.write32(r.p0() + 0x200 + 3 * 0x90 + 0x84, 0x00010203, 0);
    s.on_frame(r.mem, kThree);
    test::require(sel(r.p0(), 3) == 0x00010203, "tinted once a panel");
    r.mem.write32(r.p0() + 0x200 + 3 * 0x90 + 0x84, 0x01000203, 0);
    // the controller leaves: the third panel goes, the two get their colours back
    auto f = s.on_frame(r.mem, kTwo);
    test::require(f.fn == kDtor, "destroy");
    r.remove_task(third);
    s.after_call(r.mem, 0);
    s.on_frame(r.mem, kTwo);
    test::require(sel(r.p0(), 3) == 0x00010203 && sel(r.p1(), 0) == 0x00010203 && sel(r.p1(), 2) == 0x00010203, "plain again");
    // and back: tinted again
    s.on_frame(r.mem, kThree);
    test::require(sel(r.p0(), 3) == 0x01000203 && sel(r.p1(), 1) == 0x02010003, "three again: tinted again");
    // a pane that is not there yet: tried again next frame
    Rig q;
    q.open_screen();
    q.mem.write8(q.p0() + 0xF00 + 0x80, 'X', 0);
    xp::Panel t(parsed);
    t.on_frame(q.mem, kThree);
    test::require(q.mem.read32(q.p0() + 0x200 + 3 * 0x90 + 0x84, 0) == 0x00010203, "no such pane");
    q.mem.write8(q.p0() + 0xF00 + 0x80, 'W', 0);
    t.on_frame(q.mem, kThree);
    test::require(q.mem.read32(q.p0() + 0x200 + 3 * 0x90 + 0x84, 0) == 0x01000203, "found the next frame");
}

}  // namespace

// yoshi3p-panelfix: the screen opened from a menu (modes 0 and 1) with both extra controllers
// already connected offers the third panel too, with the game's own context argument for that mode.
void test_menu_modes() {
    const std::string spec = std::string(kSpec) + ",ctx_args=6+7+7";
    test::require(xp::parse_spec(spec).ctx_args.size() == 3 && xp::parse_spec(spec).ctx_args[0] == 6 &&
                      xp::parse_spec(spec).ctx_args[2] == 7,
                  "ctx_args parsed");
    test::require(xp::parse_spec(kSpec).ctx_args.empty(), "ctx_args optional");
    const std::string base = "root=1,screen=S,panel=P,ctor=2,ctx_fn=3,ctx_obj=4,claim_fn=5,press_fn=6";
    test::require_throws([&] { xp::parse_spec(base + ",ctx_args="); }, "1..8", "empty ctx_args");
    test::require_throws([&] { xp::parse_spec(base + ",ctx_args=1+2+3+4+5+6+7+8+9"); }, "1..8", "too many modes");
    test::require_throws([&] { xp::parse_spec(base + ",ctx_args=6+Z"); }, "bad value", "bad ctx arg");
    for (uint32_t mode : {0u, 1u, 2u}) {
        Rig r;
        r.open_screen(2, mode);
        xp::Panel s(xp::parse_spec(spec));
        const auto f = s.on_frame(r.mem, kThree);
        test::require(f.fn == 0x02000200 && std::strcmp(f.what, "ctx") == 0, "menu mode: ctx");
        test::require(f.a1 == (mode == 0 ? 6u : 7u), "the game's ctx arg for the mode");
        test::require(f.mode == mode && f.state == 2 && f.p0 == r.p0() && f.p1 == r.p1(), "screen words reported");
        s.after_call(r.mem, 0x30000000);
        const auto c = s.on_frame(r.mem, kThree);
        test::require(c.fn == 0x02000100 && c.a1 == 0x30000000, "menu mode: create");
        test::require(r.x(r.p0()) == -416.0f, "the game's panels make room");
    }
    {
        Rig r;
        r.open_screen(2, 3);
        xp::Panel s(xp::parse_spec(spec));
        for (int i = 0; i < 3; ++i) test::require(s.on_frame(r.mem, kThree).fn == 0, "a mode past ctx_args: the game's screen");
        test::require(r.x(r.p0()) == 123.0f, "untouched");
    }
    {   // without ctx_args only mode_is (old behaviour)
        Rig r;
        r.open_screen(2, 0);
        xp::Panel s(xp::parse_spec(kSpec));
        test::require(s.on_frame(r.mem, kThree).fn == 0, "no ctx_args: mode 0 stays the game's");
    }
    {   // a context fetched in one mode is not used in another
        Rig r;
        r.open_screen(2, 1);
        xp::Panel s(xp::parse_spec(spec));
        test::require(s.on_frame(r.mem, kThree).a1 == 7, "ctx for mode 1");
        s.after_call(r.mem, 0x30000000);
        r.mem.write32(Rig::kScreen + 0x38, 0, 0);
        const auto f = s.on_frame(r.mem, kThree);
        test::require(std::strcmp(f.what, "ctx") == 0 && f.a1 == 6, "mode 0 now: a fresh ctx with its own arg");
    }
    {   // both extra controllers there before the screen exists (boot), then the screen opens from the menu
        Rig r;
        xp::Panel s(xp::parse_spec(spec));
        for (int i = 0; i < 5; ++i) test::require(s.on_frame(r.mem, kThree).fn == 0, "no screen yet");
        r.open_screen(1, 0);
        test::require(std::strcmp(s.on_frame(r.mem, kThree).what, "ctx") == 0, "opening with pads already there: offered");
    }
}

// yoshi3p-panelfix: a screen task the game kept from an earlier open (another mode, done) comes first in the
// task list; the live co-op screen after it still gets the third panel.
void test_stale_screen_first() {
    Rig r;
    const uint32_t stale = 0x10018000;  // the earlier screen: menu mode 0, state 4 (done), its own two panels
    r.add_task("Screen", stale);
    r.mem.write32(stale + 0x24, 4, 0);
    r.mem.write32(stale + 0x38, 0, 0);
    r.mem.write32(stale + 0x70, r.make_panel(false), 0);
    r.mem.write32(stale + 0x74, r.make_panel(false), 0);
    xp::Panel s(xp::parse_spec(kSpec));
    auto f = s.on_frame(r.mem, kThree);
    test::require(f.fn == 0 && f.screen == stale && std::strcmp(f.why, "mode not offered") == 0, "only the stale one: refused with a reason");
    r.open_screen();  // the level card's co-op screen, a later task
    f = s.on_frame(r.mem, kThree);
    test::require(f.screen == Rig::kScreen && std::strcmp(f.what, "ctx") == 0, "the live screen is found behind the stale one");
    s.after_call(r.mem, 0x10007000);
    test::require(std::strcmp(s.on_frame(r.mem, kThree).what, "create") == 0, "and gets its third panel");
    // the live screen closes: it stays the one worked with (not the stale first one)
    const uint32_t third = r.make_panel();
    s.after_call(r.mem, third);
    r.mem.write32(Rig::kScreen + 0x24, 3, 0);
    f = s.on_frame(r.mem, kThree);
    test::require(f.screen == Rig::kScreen && f.fn == kDtor, "closing: the live screen's third panel is destroyed");
    {   // a stale screen in the co-op mode but done, or open but in a mode not offered, is passed over too
        for (int variant = 0; variant < 2; ++variant) {
            Rig q;
            const uint32_t old = 0x10018000;
            q.add_task("Screen", old);
            q.mem.write32(old + 0x24, variant == 0 ? 4 : 2, 0);
            q.mem.write32(old + 0x38, variant == 0 ? 2 : 0, 0);
            q.mem.write32(old + 0x70, q.make_panel(false), 0);
            q.mem.write32(old + 0x74, q.make_panel(false), 0);
            q.open_screen();
            xp::Panel u(xp::parse_spec(kSpec));
            const auto g = u.on_frame(q.mem, kThree);
            test::require(g.screen == Rig::kScreen && std::strcmp(g.what, "ctx") == 0,
                          variant == 0 ? "a done co-op screen first: the live one" : "an open menu screen first: the live one");
        }
    }
}

// reviewfix 01-01: a screen the game keeps from an earlier open holds its own two panels, and they are tasks
// too. They are never taken as the third panel: not adopted (moved, scaled, destroyed) on a fresh start, and
// not mistaken for a foreign panel that blocks the live screen's third panel later.
void test_kept_screen_panels_are_not_the_third() {
    const auto kept = [](Rig& r) {
        const uint32_t old = 0x10018000;  // done (4), menu mode 0; both panels are live tasks
        r.add_task("Screen", old);
        r.mem.write32(old + 0x24, 4, 0);
        r.mem.write32(old + 0x38, 0, 0);
        r.mem.write32(old + 0x70, r.make_panel(), 0);
        r.mem.write32(old + 0x74, r.make_panel(), 0);
        return old;
    };
    {   // kept screen first, then the live one: fresh start
        Rig r;
        const uint32_t old = kept(r);
        r.open_screen();
        xp::Panel s(xp::parse_spec(kSpec));
        const auto f = s.on_frame(r.mem, kThree);
        test::require(f.screen == Rig::kScreen && f.third == 0 && std::strcmp(f.what, "ctx") == 0,
                      "the kept screen's panels are not adopted: a third panel is made");
        const uint32_t a = r.mem.read32(old + 0x70, 0), b = r.mem.read32(old + 0x74, 0);
        test::require(r.x(a) == 123.0f && r.x(b) == 123.0f && r.scale_bits(a) == bits(1.0f) && r.scale_bits(b) == bits(1.0f),
                      "the kept screen's panels are left alone");
        s.after_call(r.mem, 0x10007000);
        test::require(std::strcmp(s.on_frame(r.mem, kThree).what, "create") == 0, "then created");
        const uint32_t third = r.make_panel();
        s.after_call(r.mem, third);
        const auto g = s.on_frame(r.mem, kThree);
        test::require(g.third == third && g.fn == 0 && r.x(third) == 416.0f, "the made panel is the third");
    }
    {   // the live screen first, the kept one (a later task) shows up after this code started: not "foreign"
        Rig r;
        r.open_screen();
        xp::Panel s(xp::parse_spec(kSpec));
        test::require(std::strcmp(s.on_frame(r.mem, kThree).what, "ctx") == 0, "ctx");
        kept(r);
        s.after_call(r.mem, 0x10007000);
        const auto f = s.on_frame(r.mem, kThree);
        test::require(f.third == 0 && *f.why == '\0' && std::strcmp(f.what, "create") == 0,
                      "a kept screen listed after the live one does not block the third panel");
    }
    {   // more kept screens than the held list takes: the live screen's own panels are still never the third
        Rig r;
        for (uint32_t i = 0; i < 9; ++i) {
            const uint32_t old = 0x10018000 + i * 0x100;
            r.add_task("Screen", old);
            r.mem.write32(old + 0x24, 4, 0);
            r.mem.write32(old + 0x70, r.make_panel(false), 0);
            r.mem.write32(old + 0x74, r.make_panel(false), 0);
        }
        r.open_screen();
        xp::Panel s(xp::parse_spec(kSpec));
        const auto f = s.on_frame(r.mem, kThree);
        test::require(f.screen == Rig::kScreen && f.third == 0 && std::strcmp(f.what, "ctx") == 0,
                      "nine kept screens: the live screen's panels are skipped by name");
    }
    {   // review 2: a kept screen still holding the address of a freed panel that our new third panel reuses
        Rig r;
        r.open_screen();
        xp::Panel s(xp::parse_spec(kSpec));
        const uint32_t old = 0x10018000;
        r.add_task("Screen", old);
        r.mem.write32(old + 0x24, 4, 0);
        r.mem.write32(old + 0x70, r.next_panel(), 0);  // the address the constructor hands out next
        r.mem.write32(old + 0x74, 0x10070000, 0);
        const uint32_t third = create_third(r, s);
        const auto g = s.on_frame(r.mem, kThree);
        test::require(g.third == third && g.fn == 0 && s.creates() == 1, "our own panel is never skipped: no second create");
    }
    {   // a task of another name with a panel pointer at the same offset does not hide the third panel
        // (after a savestate load: the third panel is adopted from the task walk, nothing is ours yet)
        Rig r;
        r.open_screen();
        const uint32_t third = r.make_panel();
        r.add_task("Other", 0x10040000);
        r.mem.write32(0x10040000 + 0x70, third, 0);
        xp::Panel s(xp::parse_spec(kSpec));
        const auto f = s.on_frame(r.mem, kThree);
        test::require(f.third == third && *f.what == '\0', "adopted: only screen tasks hold panels");
    }
}

// yoshi3p-panelfix: the reasons a screen gets no third panel are reported.
void test_refusal_reasons() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    test::require(std::strcmp(s.on_frame(r.mem, kTwo).why, "fewer than two extra controllers") == 0, "one extra controller");
    r.mem.write32(Rig::kScreen + 0x74, 0, 0);
    test::require(std::strcmp(s.on_frame(r.mem, kThree).why, "the game's panels not built yet") == 0, "loading");
    Rig q;
    q.open_screen();
    xp::Panel t(xp::parse_spec(kSpec));
    test::require(*t.on_frame(q.mem, kThree).why == '\0', "offered: no reason");
}

// yoshi3p-panelfix: the game's panels hold every connected controller (player 1 confirmed on a KPAD one): the
// third panel could not be claimed, so closing it is not a "no" (the shadow may still come on the GamePad).
void test_unclaimable_not_declined() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s);
    r.claim(r.p0(), 1, 2);
    r.claim(r.p1(), 2, 2);
    r.mem.write32(Rig::kScreen + 0x24, 3, 0);
    s.on_frame(r.mem, kThree);
    test::require(s.decision() == xp::Decision::unknown, "nobody could claim it: unknown");
    (void)third;
    Rig q;
    q.open_screen();
    xp::Panel u(xp::parse_spec(kSpec));
    create_third(q, u, 0b111);
    q.claim(q.p0(), 1, 2);
    q.claim(q.p1(), 2, 2);
    q.mem.write32(Rig::kScreen + 0x24, 3, 0);
    u.on_frame(q.mem, 0b111);
    test::require(u.decision() == xp::Decision::declined, "a free controller was there: declined");
}

// yoshi3p-panelfix (USER 01-01, mode 0 screen): the game hands the third panel a controller one of its own
// panels holds; it is re-claimed for the free connected controller, once.
void test_reclaim_taken_controller() {
    Rig r;
    r.open_screen(2, 0);
    xp::Panel s(xp::parse_spec(std::string(kSpec) + ",ctx_args=6+7+7"));
    auto f = s.on_frame(r.mem, 0b11);
    s.after_call(r.mem, 0x10007000);
    f = s.on_frame(r.mem, 0b11);
    const uint32_t third = r.make_panel();
    s.after_call(r.mem, third);
    r.claim(r.p0(), 5);
    r.claim(r.p1(), 1);
    r.claim(third, 1);  // the game's copy of player 2's controller
    f = s.on_frame(r.mem, 0b11);
    test::require(f.fn == 0x02000300 && f.a0 == third && f.a1 == 2 && std::strcmp(f.what, "reclaim") == 0, "re-claimed for controller 2");
    test::require(f.claims[2] == 1 && f.devs[1] == 1 && f.devs[2] == 1, "claims and controllers reported");
    s.after_call(r.mem, 1);
    r.claim(third, 2);
    test::require(s.on_frame(r.mem, 0b11).fn == 0, "its own controller now: left alone");
    r.claim(third, 1);
    test::require(s.on_frame(r.mem, 0b01).fn == kDtor, "no free controller: the taken one is not kept (replaced)");
    {   // the game gave both KPAD controllers to its own panels: the third goes to the GamePad (id 0) and stays
        Rig q;
        q.open_screen(2, 0);
        xp::Panel u(xp::parse_spec(std::string(kSpec) + ",ctx_args=6+7+7"));
        u.on_frame(q.mem, 0b11);
        u.after_call(q.mem, 0x10007000);
        u.on_frame(q.mem, 0b11);
        const uint32_t t = q.make_panel();
        u.after_call(q.mem, t);
        q.claim(q.p0(), 1);
        q.claim(q.p1(), 2);
        q.claim(t, 2);
        auto g = u.on_frame(q.mem, 0b11);
        test::require(g.fn == 0x02000300 && g.a0 == t && g.a1 == 0 && std::strcmp(g.what, "reclaim") == 0, "the GamePad");
        u.after_call(q.mem, 1);
        q.claim(t, 0);
        test::require(u.on_frame(q.mem, 0b11).fn == 0, "kept on the GamePad (not destroyed as an unplugged owner)");
        q.claim(q.p0(), 5);
        q.claim(t, 2);
        g = u.on_frame(q.mem, 0b11);
        test::require(g.fn == 0x02000300 && g.a1 == 1, "player 1 on the main pad: the free KPAD controller, not the GamePad");
    }
}

// yoshi3p-panelfix (USER 01-01, log claim=1/1/0 dev=1/2/0): the game's panels hold both KPAD controllers, the
// third waits for the GamePad: its confirm edge claims the panel (id 0), the next one confirms it.
void test_gamepad_claims_third() {
    Rig r;
    r.open_screen();
    xp::Panel s(xp::parse_spec(kSpec));
    const uint32_t third = create_third(r, s, 0b11);
    r.claim(r.p0(), 1);
    r.claim(r.p1(), 2);
    r.claim(third, 0, 0);
    s.gamepad_buttons(0, 0x8000);
    test::require(s.on_frame(r.mem, 0b11).fn == 0, "no press: nothing (and no KPAD poll: both KPADs are taken)");
    s.gamepad_buttons(0x8000, 0x8000);
    auto f = s.on_frame(r.mem, 0b11);
    test::require(f.fn == 0x02000300 && f.a0 == third && f.a1 == 0 && std::strcmp(f.what, "claim") == 0, "A edge: claimed for the GamePad");
    s.after_call(r.mem, 1);
    s.gamepad_buttons(0x8000, 0x8000);
    test::require(s.on_frame(r.mem, 0b11).fn == 0, "claim not taken yet, A still held: no second claim");
    r.claim(third, 0, 1);
    s.gamepad_buttons(0x8000, 0x8000);
    test::require(s.on_frame(r.mem, 0b11).fn == 0 && r.mem.read32(third + 0x38, 0) == 1, "held A is no new edge");
    s.gamepad_buttons(0, 0x8000);
    s.on_frame(r.mem, 0b11);
    s.gamepad_buttons(0x8000, 0x8000);
    s.on_frame(r.mem, 0b11);
    test::require(r.mem.read32(third + 0x38, 0) == 1, "the confirm is the game's own (OK on the panel), never written here");
    // player 1 on the main pad: the GamePad is player 1's, never the third panel's
    Rig q;
    q.open_screen();
    xp::Panel u(xp::parse_spec(kSpec));
    const uint32_t t3 = create_third(q, u, 0b11);
    q.claim(q.p0(), 5);
    q.claim(q.p1(), 1);
    q.claim(t3, 0, 0);
    u.gamepad_buttons(0, 0x8000);
    u.on_frame(q.mem, 0b11);
    u.gamepad_buttons(0x8000, 0x8000);
    const auto g = u.on_frame(q.mem, 0b11);
    test::require(!(g.fn == 0x02000300 && g.a1 == 0), "main pad is player 1's");
}

int main() {
    test_parse();
    test_enabled();
    test_version();
    test_idle();
    test_two_controllers_untouched();
    test_three_controllers();
    test_states_and_modes();
    test_create_failed();
    test_claim();
    test_claim_candidates();
    test_hold();
    test_close_joined();
    test_close_declined_and_unknown();
    test_hot_plug();
    test_orphan();
    test_adopt_after_load();
    test_dress_retry();
    test_stops_follow();
    test_stops_guards();
    test_joined_device();
    test_orphan_already_gone();
    test_owner_unplugged();
    test_create_capped();
    test_two_controllers_game_scale();
    test_drop_on_mode_change();
    test_foreign_panel();
    test_tint_game_panels();
    test_menu_modes();
    test_stale_screen_first();
    test_kept_screen_panels_are_not_the_third();
    test_refusal_reasons();
    test_unclaimable_not_declined();
    test_reclaim_taken_controller();
    test_gamepad_claims_third();
    std::puts("extra_panel_test: ok");
    return 0;
}
