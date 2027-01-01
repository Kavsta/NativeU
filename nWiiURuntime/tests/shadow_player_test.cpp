// yoshi3p: shadow player (runtime/shadow_player.h) on a synthetic guest heap.
#include "runtime/shadow_player.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
namespace sh = nwii::runtime::shadow;
using nwii::runtime::GuestMemory;

constexpr const char* kSpec =
    "stage=10000000,count=F4,objmgr=10000004,list=90,number=56C,device=574,spawn=02000000,"
    "expect=915E00F4,expect_at=80,source=1,channel=1,delay=3,start_delay=0";

constexpr uint32_t kBoth = 0b11;    // KPAD 0 (player 2) + KPAD 1 (player 3) connected
constexpr uint32_t kP2Only = 0b01;  // only player 2's controller

// Heap layout: 10000000 -> stage 10001000, 10000004 -> mgr 10002000,
// mgr+0x90 -> list 10003000, list+8 -> sentinel 10003100, nodes from 10003200,
// players from 10010000 (0x1000 apart).
struct Rig {
    GuestMemory mem;
    uint32_t nodes = 0;
    Rig() {
        mem.map(0x02000000, 0x1000, {true, true, true});
        mem.map(0x10000000, 0x40000, {true, true, false});
        mem.write32(0x02000080, 0x915E00F4, 0);
        mem.write32(0x10000000, 0x10001000, 0);
        mem.write32(0x10001000 + 0xF4, 2, 0);
        mem.write32(0x10000004, 0x10002000, 0);
        mem.write32(0x10002000 + 0x90, 0x10003000, 0);
        mem.write32(0x10003000 + 8, 0x10003100, 0);
        mem.write32(0x10003100, 0x10003100, 0);  // empty ring
    }
    // Appends a player (number, controller id, active flag) at the list tail.
    uint32_t add(uint32_t number, uint32_t device, uint32_t active = 1) {
        const uint32_t obj = 0x10010000 + nodes * 0x1000;
        const uint32_t node = 0x10003200 + nodes * 0x10;
        ++nodes;
        mem.write32(obj + 0xC, active, 0);
        mem.write32(obj + 0x56C, number, 0);
        mem.write32(obj + 0x574, device, 0);
        uint32_t last = 0x10003100;
        while (mem.read32(last, 0) != 0x10003100) last = mem.read32(last, 0);
        mem.write32(node, 0x10003100, 0);
        mem.write32(node + 8, obj, 0);
        mem.write32(last, node, 0);
        return obj;
    }
    void remove(uint32_t obj) {
        uint32_t prev = 0x10003100;
        for (uint32_t n = mem.read32(prev, 0); n != 0x10003100; prev = n, n = mem.read32(n, 0)) {
            if (mem.read32(n + 8, 0) == obj) {
                mem.write32(prev, mem.read32(n, 0), 0);
                return;
            }
        }
    }
    uint32_t count() { return mem.read32(0x10001000 + 0xF4, 0); }
};

void test_parse() {
    const sh::Spec s = sh::parse_spec(kSpec);
    test::require(s.stage == 0x10000000 && s.count == 0xF4 && s.objmgr == 0x10000004 && s.list == 0x90 &&
                      s.number == 0x56C && s.device == 0x574 && s.spawn == 0x02000000,
                  "required keys");
    test::require(s.has_expect && s.expect == 0x915E00F4 && s.expect_at == 0x80, "expect + offset");
    test::require(s.source == 1 && s.channel == 1 && s.delay == 3 && s.partner == 0, "options");
    const sh::Spec d = sh::parse_spec(" stage=1, count=2,objmgr=3,list=4,number=5,device=6,spawn=7 ,");
    test::require(d.source == 1 && d.channel == 1 && d.delay == 30 && !d.has_expect,
                  "defaults, spaces, trailing comma");
    test::require(sh::parse_spec("stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=7,delay=10").delay == 10,
                  "delay is decimal");
    test::require_throws([] { sh::parse_spec("stage=1,count=2,objmgr=3,list=4,number=5,device=6"); },
                         "needs stage", "spawn missing");
    test::require_throws([] { sh::parse_spec("stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=7,foo=1"); },
                         "unknown key", "unknown key");
    test::require_throws([] { sh::parse_spec("stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=XYZ"); },
                         "bad value", "bad hex");
    test::require_throws([] { sh::parse_spec("stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn"); },
                         "no '='", "no equals");
    test::require_throws([] { sh::parse_spec("stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=7,channel=4"); },
                         "channel", "channel range");
}

void test_enabled() {
    test::require(!sh::enabled_in(nullptr) && !sh::enabled_in("") && !sh::enabled_in("0"), "off");
    test::require(sh::enabled_in("1") && sh::enabled_in("2"), "on");
}

void test_version() {
    Rig r;
    sh::Shadow s(sh::parse_spec(kSpec));
    test::require(s.check_version(r.mem), "expected word");
    r.mem.write32(0x02000080, 0x60000000, 0);
    test::require(!s.check_version(r.mem), "other word = other version");
    sh::Shadow unmapped(sh::parse_spec(
        "stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=30000000,expect=1"));
    test::require(!unmapped.check_version(r.mem), "unmapped = no");
    sh::Shadow none(sh::parse_spec("stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=30000000"));
    test::require(none.check_version(r.mem), "no expect = yes");
}

void test_scan() {
    Rig r;
    sh::Shadow s(sh::parse_spec(kSpec));
    test::require(s.scan(r.mem).players == 0, "empty list");
    const uint32_t p1 = r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    r.add(1, 1, 0);  // an inactive body is no player
    sh::Bodies b = s.scan(r.mem);
    test::require(b.players == 2 && b.source == p2 && b.shadow == 0, "P1 + P2, inactive skipped");
    (void)p1;
    const uint32_t sh3 = r.add(1, 1);
    b = s.scan(r.mem);
    test::require(b.players == 3 && b.source == p2 && b.shadow == sh3 && b.source_device == 1,
                  "the second number-1 body is the shadow");
    // a broken pointer chain is no bodies, not a fault
    r.mem.write32(0x10000004, 0x30000000, 0);
    test::require(s.scan(r.mem).players == 0, "unmapped manager");
    r.mem.write32(0x10000004, 0, 0);
    test::require(s.scan(r.mem).players == 0, "null manager");
}

void test_scan_bounded() {
    Rig r;
    sh::Shadow s(sh::parse_spec(kSpec));
    const uint32_t p2 = r.add(1, 1);
    // a ring that never returns to the sentinel
    const uint32_t node = 0x10003200;
    r.mem.write32(node, node, 0);
    const sh::Bodies b = s.scan(r.mem);
    test::require(b.source == p2 && b.players == static_cast<uint32_t>(sh::Shadow::kMaxNodes), "walk is bounded");
}

void test_spawn_cycle() {
    Rig r;
    sh::Shadow s(sh::parse_spec(kSpec));
    r.add(0, 5);
    // no P2 yet: nothing, however long
    for (int i = 0; i < 10; ++i) test::require(!s.on_frame(r.mem, kBoth).spawn, "no source, no spawn");
    const uint32_t p2 = r.add(1, 1);
    // not connected: waits
    for (int i = 0; i < 10; ++i) test::require(!s.on_frame(r.mem, kP2Only).spawn, "P3 pad not connected");
    test::require(!s.on_frame(r.mem, kBoth).spawn && !s.on_frame(r.mem, kBoth).spawn, "delay 3: frames 1-2 wait");
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.spawn && f.stage == 0x10001000 && f.bodies.source == p2, "frame 3 spawns with the stage");
    test::require(s.pending() && !s.on_frame(r.mem, kBoth).spawn, "one spawn in flight at a time");
    // the guest SpawnPlayer made a body with number 1 (controller 1) and bumped the count
    const uint32_t body = r.add(1, 1);
    r.mem.write32(0x10001000 + 0xF4, 3, 0);
    test::require(s.after_spawn(r.mem, f.stage, body), "after_spawn");
    test::require(r.mem.read32(body + 0x574, 0) == 2 && r.count() == 2 && !s.pending() && s.spawns() == 1,
                  "controller id 2, count back to 2");
    for (int i = 0; i < 10; ++i) {
        const auto g = s.on_frame(r.mem, kBoth);
        test::require(!g.spawn && g.bodies.shadow == body && g.bodies.source == p2, "shadow present: no spawn");
    }
    // the game resets the controller id: the shadow keeps its own
    r.mem.write32(body + 0x574, 1, 0);
    const auto g = s.on_frame(r.mem, kBoth);
    test::require(g.bodies.shadow == body && g.bodies.source == p2, "remembered body stays the shadow");
    test::require(r.mem.read32(body + 0x574, 0) == 2 && s.device_fixes() == 1, "controller id restored");
    // the body is gone (death / level exit): respawn after the delay
    r.remove(body);
    test::require(!s.on_frame(r.mem, kBoth).spawn && !s.on_frame(r.mem, kBoth).spawn, "respawn waits");
    test::require(s.on_frame(r.mem, kBoth).spawn, "respawn");
    test::require(!s.after_spawn(r.mem, 0x10001000, 0) && !s.pending() && s.spawns() == 1, "a failed spawn");
}

void test_waits_reset() {
    Rig r;
    sh::Shadow s(sh::parse_spec(kSpec));
    r.add(1, 1);
    test::require(!s.on_frame(r.mem, kBoth).spawn && !s.on_frame(r.mem, kBoth).spawn, "2 frames");
    test::require(!s.on_frame(r.mem, kP2Only).spawn, "disconnect resets the wait");
    test::require(!s.on_frame(r.mem, kBoth).spawn && !s.on_frame(r.mem, kBoth).spawn, "waits again");
    test::require(s.on_frame(r.mem, kBoth).spawn, "full delay after the reconnect");
}

void test_count_guard() {
    Rig r;
    sh::Shadow s(sh::parse_spec(kSpec));
    r.add(1, 1);
    r.mem.write32(0x10001000 + 0xF4, 1, 0);  // a 1-player count with a number-1 body (demo, scene change)
    for (int i = 0; i < 10; ++i) test::require(!s.on_frame(r.mem, kBoth).spawn, "count <= source: no spawn");
    r.mem.write32(0x10000000, 0, 0);
    r.mem.write32(0x10001000 + 0xF4, 2, 0);
    for (int i = 0; i < 10; ++i) test::require(!s.on_frame(r.mem, kBoth).spawn, "no stage: no spawn");
}

void test_savestate_adopt() {
    Rig r;
    sh::Shadow s(sh::parse_spec(kSpec));
    r.add(0, 5);
    r.add(1, 1);
    const uint32_t old = r.add(1, 2);  // a shadow from before the load
    for (int i = 0; i < 10; ++i) {
        const auto f = s.on_frame(r.mem, kBoth);
        test::require(!f.spawn && f.bodies.shadow == old, "adopted, not spawned again");
    }
}

void test_after_spawn_count_floor() {
    Rig r;
    sh::Shadow s(sh::parse_spec(kSpec));
    const uint32_t body = r.add(1, 1);
    r.mem.write32(0x10001000 + 0xF4, 0, 0);
    test::require(s.after_spawn(r.mem, 0x10001000, body) && r.count() == 0, "count never wraps below 0");
}
void test_partner_at_spawn() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",partner=9A0"));
    const uint32_t p1 = r.add(0, 5);
    r.mem.write32(p1 + 0, 0xAAAA0001, 0);
    r.mem.write32(p1 + 4, 0xBBBB0002, 0);
    r.add(1, 1);
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.spawn && f.bodies.first == p1, "spawn");
    const uint32_t body = r.add(1, 1);
    test::require(s.after_spawn(r.mem, f.stage, body), "after_spawn");
    test::require(r.mem.read32(body + 0x9A0, 0) == 0xAAAA0001 && r.mem.read32(body + 0x9A4, 0) == 0xBBBB0002,
                  "the partner handle is set before the body's first update");
}

void test_join_parse() {
    const std::string base = "stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=7";
    const sh::Spec j = sh::parse_spec(base + ",join=0211BB4C,slot=10C,slot_bytes=14");
    test::require(j.join == 0x0211BB4C && j.slot == 0x10C && j.slot_bytes == 0x14, "join keys");
    test::require(sh::parse_spec(base).join == 0, "join is optional");
    test::require_throws([&] { sh::parse_spec(base + ",join=8"); }, "join needs slot", "join without a slot");
    test::require_throws([&] { sh::parse_spec(base + ",join=8,slot=10C,slot_bytes=44"); }, "slot_bytes",
                         "slot too big");
    test::require_throws([&] { sh::parse_spec(base + ",join=8,slot=10C,slot_bytes=6"); }, "slot_bytes",
                         "slot not whole words");
}

// The join call as the game makes it: it reads the number-1 lookup (hidden),
// spawns a number-1 body, rewrites the join slot, pairs the first two list
// members, bumps the count.
void test_join_cycle() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",partner=9A0,join=02000100,slot=10C,slot_bytes=14"));
    const uint32_t stage = 0x10001000;
    const uint32_t p1 = r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    r.mem.write32(p1 + 0, 0x11110000, 0);
    r.mem.write32(p1 + 4, 0x11110004, 0);
    r.mem.write32(p2 + 0, 0x22220000, 0);
    r.mem.write32(p2 + 4, 0x22220004, 0);
    r.mem.write32(p1 + 0x9A0, 0x22220000, 0);  // the game's own pairing
    r.mem.write32(p1 + 0x9A4, 0x22220004, 0);
    r.mem.write32(p2 + 0x9A0, 0x11110000, 0);
    r.mem.write32(p2 + 0x9A4, 0x11110004, 0);
    for (uint32_t i = 0; i < 5; ++i) r.mem.write32(stage + 0x10C + 4 * i, 0xC0DE0000 + i, 0);
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.spawn && f.device == 2 && s.pending(), "asks for the join");
    test::require(s.prepare_join(r.mem, f.stage, f.bodies), "prepare");
    test::require(r.mem.read32(p2 + 0x56C, 0) == sh::Shadow::kHidden && r.count() == 1,
                  "the source's number is hidden, the count one lower");
    // the guest join
    const uint32_t body = r.add(1, 1);
    r.mem.write32(stage + 0x10C, 1, 0);
    r.mem.write32(stage + 0x110, 2, 0);
    r.mem.write32(p1 + 0x9A0, 0xBAD, 0);
    r.mem.write32(p2 + 0x9A0, 0xBAD, 0);
    r.mem.write32(stage + 0xF4, r.count() + 1, 0);
    for (int i = 0; i < 10; ++i)
        test::require(s.on_frame(r.mem, kBoth).spawn == false, "no second request while pending");
    test::require(s.finish_join(r.mem) == body && !s.pending() && s.spawns() == 1, "adopts the new body");
    test::require(r.mem.read32(p2 + 0x56C, 0) == 1 && r.count() == 2, "number + count back");
    for (uint32_t i = 0; i < 5; ++i)
        test::require(r.mem.read32(stage + 0x10C + 4 * i, 0) == 0xC0DE0000 + i, "the join slot back");
    test::require(r.mem.read32(p1 + 0x9A0, 0) == 0x22220000 && r.mem.read32(p2 + 0x9A0, 0) == 0x11110000,
                  "P1 and P2 partner handles back");
    test::require(r.mem.read32(body + 0x574, 0) == 2 && r.mem.read32(body + 0x9A0, 0) == 0x11110000 &&
                      r.mem.read32(body + 0x9A4, 0) == 0x11110004,
                  "the shadow's controller + partner = P1");
    const auto g = s.on_frame(r.mem, kBoth);
    test::require(g.bodies.source == p2 && g.bodies.shadow == body && !g.spawn, "stable after the join");
    test::require(s.finish_join(r.mem) == 0, "a second finish does nothing");
}

void test_join_failed() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",join=02000100,slot=10C,slot_bytes=14"));
    r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.spawn && s.prepare_join(r.mem, f.stage, f.bodies), "prepare");
    test::require(s.finish_join(r.mem) == 0 && !s.pending() && s.spawns() == 0, "no body = no shadow");
    test::require(r.mem.read32(p2 + 0x56C, 0) == 1 && r.count() == 2, "restored anyway");
    r.mem.write32(0x10001000 + 0xF4, 0, 0);
    test::require(!s.prepare_join(r.mem, f.stage, f.bodies) && r.mem.read32(p2 + 0x56C, 0) == 1,
                  "count 0: no call, nothing hidden");
}

void test_activate_once() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",activate=02000200,area=D8"));
    const uint32_t p1 = r.add(0, 5);
    r.mem.write32(p1 + 0xD8, 0xA2EA0000, 0);
    r.add(1, 1);
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    const auto f = s.on_frame(r.mem, kBoth);
    const uint32_t body = r.add(1, 1);
    test::require(f.spawn && s.after_spawn(r.mem, f.stage, body), "spawn");
    const auto g = s.on_frame(r.mem, kBoth);
    test::require(g.call_fn == 0x02000200 && g.call_a0 == body && g.call_a1 == 0xA2EA0000 && s.activations() == 1,
                  "activate into player 1's area the frame after");
    test::require(s.on_frame(r.mem, kBoth).call_fn == 0, "only once");
    {
        Rig z;
        sh::Shadow s0(sh::parse_spec(std::string(kSpec) + ",activate=02000200,area=D8"));
        z.add(0, 5);  // area word 0 (the main area)
        z.add(1, 1);
        s0.on_frame(z.mem, kBoth);
        s0.on_frame(z.mem, kBoth);
        const auto f0 = s0.on_frame(z.mem, kBoth);
        const uint32_t b0 = z.add(1, 1);
        test::require(f0.spawn && s0.after_spawn(z.mem, f0.stage, b0), "spawn (area 0)");
        const auto g0 = s0.on_frame(z.mem, kBoth);
        test::require(g0.call_fn == 0x02000200 && g0.call_a0 == b0 && g0.call_a1 == 0, "area 0 is activated too");
    }
    sh::Shadow none(sh::parse_spec(kSpec));
    none.on_frame(r.mem, kBoth);
    test::require(none.on_frame(r.mem, kBoth).call_fn == 0, "no activate without the key");
}

void test_start_delay() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",start_delay=10"));
    r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    int first = -1;
    for (int i = 0; i < 40 && first < 0; ++i)
        if (s.on_frame(r.mem, kBoth).spawn) first = i;
    test::require(first == 10 + 2, "the source must exist start_delay frames, then delay");
    const uint32_t body = r.add(1, 1);
    r.mem.write32(0x10001000 + 0xF4, 3, 0);  // the guest spawn counted it
    s.after_spawn(r.mem, 0x10001000, body);
    r.remove(body);  // the shadow dies: only `delay` applies
    int again = -1;
    for (int i = 0; i < 40 && again < 0; ++i)
        if (s.on_frame(r.mem, kBoth).spawn) again = i;
    test::require(again == 2, "a respawn waits delay only");
    const uint32_t body2 = r.add(1, 1);
    r.mem.write32(0x10001000 + 0xF4, 3, 0);  // the guest spawn counted it
    s.after_spawn(r.mem, 0x10001000, body2);
    r.remove(body2);
    r.remove(p2);  // a new level: a new source body
    r.add(1, 1);
    int next = -1;
    for (int i = 0; i < 40 && next < 0; ++i)
        if (s.on_frame(r.mem, kBoth).spawn) next = i;
    test::require(next == 10 + 2, "a new source restarts start_delay");
    test::require(sh::parse_spec("stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=7").start_delay == 360,
                  "start_delay default");
}

void put_xy(Rig& r, uint32_t body, float x, float y) {
    uint32_t w;
    std::memcpy(&w, &x, 4);
    r.mem.write32(body + 0xA0, w, 0);
    std::memcpy(&w, &y, 4);
    r.mem.write32(body + 0xA4, w, 0);
}

void test_place_then_activate_then_leash() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",place=13C,vtable=8,pos=A0,activate=02000200,area=D8,leash=24"));
    const uint32_t p1 = r.add(0, 5);
    put_xy(r, p1, 40.0f, 63.0f);
    r.add(1, 1);
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    const auto f = s.on_frame(r.mem, kBoth);
    const uint32_t body = r.add(1, 1);
    r.mem.write32(body + 8, 0x10030000, 0);           // vtable
    r.mem.write32(0x10030000 + 0x13C, 0x02000300, 0);  // setPosition
    put_xy(r, body, 30.0f, 22.0f);
    test::require(f.spawn && s.after_spawn(r.mem, f.stage, body), "spawn");
    const auto g = s.on_frame(r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && g.call_a0 == body && g.call_a1 == p1 + 0xA0 &&
                      std::string(g.call_what) == "place",
                  "first the body goes to player 1");
    put_xy(r, body, 40.0f, 63.0f);  // the guest setPosition
    const auto h = s.on_frame(r.mem, kBoth);
    test::require(h.call_fn == 0x02000200 && std::string(h.call_what) == "activate", "then activate");
    test::require(s.on_frame(r.mem, kBoth).call_fn == 0 && s.teleports() == 0, "then nothing while near");
    put_xy(r, body, 40.0f, -500.0f);  // fell
    const auto k = s.on_frame(r.mem, kBoth);
    test::require(k.call_fn == 0x02000300 && s.teleports() == 1, "a fallen shadow is put back");
    for (int i = 0; i < 59; ++i) test::require(s.on_frame(r.mem, kBoth).call_fn == 0, "cooldown");
    test::require(s.on_frame(r.mem, kBoth).call_fn == 0x02000300 && s.teleports() == 2, "again after 60 frames");
    put_xy(r, body, 40.0f + 23.0f, 63.0f);
    for (int i = 0; i < 70; ++i) test::require(s.on_frame(r.mem, kBoth).call_fn == 0, "inside the leash");
    put_xy(r, body, 40.0f - 25.0f, 63.0f);
    test::require(s.on_frame(r.mem, kBoth).call_fn == 0x02000300, "left of player 1 too");
    r.mem.write32(body + 0xA0, 0x7FC00000, 0);  // NaN
    for (int i = 0; i < 59; ++i) s.on_frame(r.mem, kBoth);
    test::require(s.on_frame(r.mem, kBoth).call_fn == 0x02000300, "NaN counts as off the leash");
    r.mem.write32(body + 8, 0, 0);  // no vtable: no call
    for (int i = 0; i < 61; ++i) test::require(s.on_frame(r.mem, kBoth).call_fn == 0, "no vtable, no call");
}

// lane B: while the body is in the game's bubble (set_hold_leash) the leash
// never moves it; the hold survives reset(), and releasing it lets the leash act.
void test_leash_hold() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",place=13C,vtable=8,pos=A0,leash=24"));
    const uint32_t p1 = r.add(0, 5);
    put_xy(r, p1, 40.0f, 63.0f);
    r.add(1, 1);
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    const auto f = s.on_frame(r.mem, kBoth);
    const uint32_t body = r.add(1, 1);
    r.mem.write32(body + 8, 0x10030000, 0);
    r.mem.write32(0x10030000 + 0x13C, 0x02000300, 0);
    put_xy(r, body, 40.0f, 63.0f);
    test::require(f.spawn && s.after_spawn(r.mem, f.stage, body), "spawn");
    test::require(std::string(s.on_frame(r.mem, kBoth).call_what) == "place", "place");
    test::require(s.on_frame(r.mem, kBoth).call_fn == 0, "near: nothing");
    test::require(!s.hold_leash(), "no hold by default");
    put_xy(r, body, 40.0f, 200.0f);  // the bubble floats high above player 1
    s.set_hold_leash(true);
    for (int i = 0; i < 200; ++i) test::require(s.on_frame(r.mem, kBoth).call_fn == 0, "held: the bubble floats");
    test::require(s.teleports() == 0, "no teleport while held");
    s.reset();
    test::require(s.hold_leash(), "the hold survives a reset");
    s.set_hold_leash(false);
    bool placed = false;
    for (int i = 0; i < 5 && !placed; ++i) placed = s.on_frame(r.mem, kBoth).call_fn == 0x02000300;
    test::require(placed && s.teleports() == 1, "released: the leash acts again");
}

void test_review_cases() {
    // a load resets the shadow; a failed call frees the next try (with backoff)
    Rig r;
    sh::Shadow s(sh::parse_spec(kSpec));
    r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    test::require(s.on_frame(r.mem, kBoth).spawn && s.pending(), "spawn asked");
    s.reset();
    test::require(!s.pending(), "reset clears a call a load dropped");
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    test::require(s.on_frame(r.mem, kBoth).spawn, "asks again after the reset");
    s.call_failed(r.mem);
    test::require(!s.pending(), "call_failed clears pending");
    int n = 0;
    while (!s.on_frame(r.mem, kBoth).spawn && n < 100) ++n;
    test::require(n == 5, "one failure doubles the delay (3 -> 6)");
    s.after_spawn(r.mem, 0x10001000, 0);
    n = 0;
    while (!s.on_frame(r.mem, kBoth).spawn && n < 100) ++n;
    test::require(n == 11, "two failures: 12 frames");

    // player 2 away: the shadow keeps off its last controller
    Rig q;
    sh::Shadow t(sh::parse_spec(kSpec));
    q.add(0, 5);
    const uint32_t q2 = q.add(1, 2);  // P2 confirmed on the shadow's channel (controller 2)
    const uint32_t q3 = q.add(1, 1);  // the shadow on the other one
    test::require(t.on_frame(q.mem, kBoth).device == 1, "shadow takes controller 1");
    q.remove(q2);
    const auto g = t.on_frame(q.mem, kBoth);
    test::require(g.bodies.shadow == q3 && g.device == 1, "P2 away: no switch to its controller");
    (void)p2;

    // a refused join frees the next try
    Rig j;
    sh::Shadow u(sh::parse_spec(std::string(kSpec) + ",join=02000100,slot=10C,slot_bytes=14"));
    j.add(0, 5);
    const uint32_t j2 = j.add(1, 1);
    u.on_frame(j.mem, kBoth);
    u.on_frame(j.mem, kBoth);
    const auto jf = u.on_frame(j.mem, kBoth);
    j.mem.write32(0x10001000 + 0xF4, 0, 0);
    test::require(!u.prepare_join(j.mem, jf.stage, jf.bodies) && !u.pending(), "count 0: no call, not pending");
    j.mem.write32(0x10001000 + 0xF4, 2, 0);
    const auto jg = u.on_frame(j.mem, kBoth);
    (void)jg;
    for (int i = 0; i < 3; ++i) u.on_frame(j.mem, kBoth);
    // a join whose call could not start puts everything back
    Rig k;
    sh::Shadow v(sh::parse_spec(std::string(kSpec) + ",join=02000100,slot=10C,slot_bytes=14"));
    k.add(0, 5);
    const uint32_t k2 = k.add(1, 1);
    v.on_frame(k.mem, kBoth);
    v.on_frame(k.mem, kBoth);
    const auto kf = v.on_frame(k.mem, kBoth);
    test::require(v.prepare_join(k.mem, kf.stage, kf.bodies), "prepare");
    v.call_failed(k.mem);
    test::require(k.mem.read32(k2 + 0x56C, 0) == 1 && k.count() == 2 && !v.pending(), "call_failed restores");
    (void)j2;

    // a new level (stage pointer change) forgets the old bodies
    Rig m;
    sh::Shadow w(sh::parse_spec(kSpec));
    m.add(0, 5);
    m.add(1, 1);
    m.add(1, 2);
    test::require(w.on_frame(m.mem, kBoth).bodies.shadow != 0, "adopted");
    m.mem.write32(0x10000000, 0x10001800, 0);  // another stage
    m.mem.write32(0x10001800 + 0xF4, 2, 0);
    test::require(w.on_frame(m.mem, kBoth).bodies.shadow != 0, "still found by order after the change");

    // spec validation
    test::require_throws([] { sh::parse_spec("stage=0,count=2,objmgr=3,list=4,number=5,device=6,spawn=7"); },
                         "must be addresses", "stage 0");
    test::require_throws([] { sh::parse_spec("stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=7,source=0"); },
                         "non-zero player", "source 0");
    test::require_throws([] { sh::parse_spec("stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=7,leash=5"); },
                         "leash needs place", "leash without place");
}

void test_respawned_p2_adoption() {
    // P2 died and respawned after the shadow: the later body is P2, the
    // shadow is recognised by its controller after a load
    Rig r;
    sh::Shadow s(sh::parse_spec(kSpec));
    r.add(0, 5);
    const uint32_t shadow = r.add(1, 2);  // the shadow (controller 2) now first
    const uint32_t p2 = r.add(1, 1);      // P2's new body later in the list
    test::require(s.on_frame(r.mem, kBoth).bodies.shadow == p2, "no evidence yet: list order");
    s.reset();
    // the reset forgets the last shadow controller, so seed it with one frame of the shadow alone
    Rig q;
    sh::Shadow t(sh::parse_spec(kSpec));
    q.add(0, 5);
    const uint32_t qp2 = q.add(1, 1);
    const uint32_t qsh = q.add(1, 2);
    test::require(t.on_frame(q.mem, kBoth).bodies.shadow == qsh, "shadow 2nd");
    q.remove(qp2);
    const uint32_t qp2b = q.add(1, 1);  // respawned P2, after the shadow
    // the remembered body still wins
    const auto g = t.on_frame(q.mem, kBoth);
    test::require(g.bodies.shadow == qsh && g.bodies.source == qp2b, "remembered shadow, new P2");
    (void)shadow;
}

void test_pick_device() {
    sh::Shadow s(sh::parse_spec(kSpec));  // channel 1 = controller id 2
    test::require(s.pick_device(0b11, 1) == 2, "the spec channel");
    test::require(s.pick_device(0b11, 2) == 1, "P2 confirmed on channel 1: the shadow takes channel 0");
    test::require(s.pick_device(0b01, 1) == 0 && s.pick_device(0, 1) == 0, "nothing free = 0");
    test::require(s.pick_device(0b1101, 1) == 3, "the lowest other connected channel");
    test::require(s.pick_device(0b10, 5) == 2, "P2 on the GamePad (5)");
    // player 1's controller is never the shadow's
    test::require(s.pick_device(0b11, 1, 2) == 0 && s.pick_device(0b111, 1, 2) == 3, "not player 1's");
    test::require(s.pick_device(0b110, 3, 2) == 0, "not player 1's as the fallback either");
    // the controller that confirmed the third panel comes first
    s.set_preferred(3);
    test::require(s.preferred() == 3 && s.pick_device(0b111, 1) == 3, "the chosen controller before the spec channel");
    test::require(s.pick_device(0b011, 1) == 2, "chosen one unplugged: the spec channel");
    test::require(s.pick_device(0b111, 3) == 2 && s.pick_device(0b111, 1, 3) == 2, "chosen one taken by P2 / P1");
    s.set_preferred(9);
    test::require(s.pick_device(0b1111, 1) == 2, "no such controller");
    s.set_preferred(4);
    s.reset();
    test::require(s.preferred() == 4 && s.pick_device(0b1011, 1) == 4, "kept across a savestate load, highest id works");
}

void test_device_follows_source() {
    Rig r;
    sh::Shadow s(sh::parse_spec(kSpec));
    const uint32_t p2 = r.add(1, 2);  // P2 confirmed on the Mac's player-3 controller
    test::require(!s.on_frame(r.mem, kBoth).spawn && !s.on_frame(r.mem, kBoth).spawn, "delay");
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.spawn && f.device == 1, "spawn on the free channel 0");
    const uint32_t body = r.add(1, 1);
    test::require(s.after_spawn(r.mem, f.stage, body) && r.mem.read32(body + 0x574, 0) == 1, "controller id 1");
    const auto g = s.on_frame(r.mem, kBoth);
    test::require(g.bodies.source == p2 && g.bodies.shadow == body && s.device_fixes() == 0, "stable");
}

void test_partner() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",partner=9A0"));
    const uint32_t p1 = r.add(0, 5);
    r.mem.write32(p1 + 0, 0xAAAA0001, 0);
    r.mem.write32(p1 + 4, 0xBBBB0002, 0);
    r.add(1, 1);
    const uint32_t body = r.add(1, 2);
    auto f = s.on_frame(r.mem, kBoth);
    test::require(f.bodies.first == p1 && f.bodies.shadow == body, "player 1 found");
    test::require(r.mem.read32(body + 0x9A0, 0) == 0xAAAA0001 && r.mem.read32(body + 0x9A4, 0) == 0xBBBB0002 &&
                      s.partner_sets() == 1,
                  "the shadow's partner handle = player 1's");
    s.on_frame(r.mem, kBoth);
    test::require(s.partner_sets() == 1, "written once while it holds");
    r.mem.write32(p1 + 0, 0xAAAA0003, 0);  // player 1 respawned
    s.on_frame(r.mem, kBoth);
    test::require(r.mem.read32(body + 0x9A0, 0) == 0xAAAA0003 && s.partner_sets() == 2, "follows player 1");
    sh::Shadow none(sh::parse_spec(kSpec));
    r.mem.write32(body + 0x9A0, 0, 0);
    r.mem.write32(body + 0x9A4, 0, 0);
    none.on_frame(r.mem, kBoth);
    test::require(r.mem.read32(body + 0x9A0, 0) == 0 && none.partner_sets() == 0, "no partner key: untouched");
}

// yoshi3p-ui (USER playtest 12-31: "the third Yoshi is controlled by the player two joystick"): the body's pad
// reads use the controller id BYTE of its input object, which the game's SpawnPlayer copies from the source
// player's spawn record. With spec input= the shadow gets its own controller there.
constexpr const char* kInputSpec = ",input=4E0,input_dev=394";
// Gives a body an input object (0x400 apart from 0x10030000) reading controller `device`.
uint32_t give_input(Rig& r, uint32_t body, uint32_t device) {
    const uint32_t in = 0x10030000 + ((body - 0x10010000) / 0x1000) * 0x400;
    r.mem.write32(body + 0x4E0, in, 0);
    r.mem.write8(in + 0x394, static_cast<uint8_t>(device), 0);
    r.mem.write8(in + 0x393, 0xEE, 0);  // neighbours must stay untouched
    r.mem.write8(in + 0x395, 0xDD, 0);
    return in;
}
uint32_t input_device(Rig& r, uint32_t body) { return r.mem.read8(r.mem.read32(body + 0x4E0, 0) + 0x394, 0); }

void test_input_parse() {
    const std::string base = "stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=7";
    const sh::Spec s = sh::parse_spec(base + ",input=4E0,input_dev=394");
    test::require(s.input == 0x4E0 && s.input_dev == 0x394, "input keys");
    test::require(sh::parse_spec(base).input == 0 && sh::parse_spec(base).input_dev == 0, "input is optional");
    test::require_throws([&] { sh::parse_spec(base + ",input_dev=394"); }, "go together",
                         "a byte offset without the pointer");
    test::require_throws([&] { sh::parse_spec(base + ",input=4E0"); }, "go together", "a pointer without the byte offset");
}

// Three devices -> three channels: P1 GamePad (0), P2 KPAD 0 (1), P3 KPAD 1 (2).
void test_input_three_devices() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + kInputSpec));
    const uint32_t p1 = r.add(0, 5);
    give_input(r, p1, 0);
    const uint32_t p2 = r.add(1, 1);
    give_input(r, p2, 1);
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.spawn && f.device == 2 && f.bodies.source_device == 1, "P3 asks for controller id 2");
    // the guest SpawnPlayer: the new body's input object is built from the source's record = controller 1
    const uint32_t body = r.add(1, 1);
    const uint32_t in = give_input(r, body, 1);
    test::require(s.after_spawn(r.mem, f.stage, body), "after_spawn");
    test::require(input_device(r, body) == 2, "the shadow's input object reads controller 2, not player 2's");
    test::require(r.mem.read8(in + 0x393, 0) == 0xEE && r.mem.read8(in + 0x395, 0) == 0xDD, "one byte only");
    test::require(r.mem.read32(body + 0x574, 0) == 2, "the id word follows");
    test::require(input_device(r, p1) == 0 && input_device(r, p2) == 1, "P1 and P2 keep their controllers");
    // the game rebuilds / resets the input device (revive, transformation): put back every frame
    r.mem.write8(in + 0x394, 1, 0);
    const auto g = s.on_frame(r.mem, kBoth);
    test::require(g.bodies.shadow == body && input_device(r, body) == 2 && s.device_fixes() == 1,
                  "byte restored, counted once");
    s.on_frame(r.mem, kBoth);
    test::require(s.device_fixes() == 1, "no write while it holds");
}

// Player 2 confirmed on the second Pro Controller (its input byte = 2): the shadow takes the other one. The id
// WORD of player 2 stays 1 (the constructor sets it by number), so only the byte tells.
void test_input_source_on_other_channel() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + kInputSpec));
    r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    give_input(r, p2, 2);
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.spawn && f.bodies.source_device == 2 && f.device == 1, "the source reads 2: the shadow gets 1");
    const uint32_t body = r.add(1, 1);
    give_input(r, body, 2);
    test::require(s.after_spawn(r.mem, f.stage, body) && input_device(r, body) == 1, "shadow on controller 1");
    test::require(input_device(r, p2) == 2, "player 2 untouched");
}

// Hot-plug: the third controller arrives mid-level (join), leaves (the body stays, no fight over player 2's
// pad) and returns.
void test_input_hot_plug() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + kInputSpec));
    r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    give_input(r, p2, 1);
    for (int i = 0; i < 20; ++i) test::require(!s.on_frame(r.mem, kP2Only).spawn, "two controllers: no third body");
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.spawn && f.device == 2, "third controller plugged: join");
    const uint32_t body = r.add(1, 1);
    give_input(r, body, 1);
    test::require(s.after_spawn(r.mem, f.stage, body) && input_device(r, body) == 2, "on its own controller");
    // unplugged: no controller for the shadow; it must not fall back to player 2's
    for (int i = 0; i < 5; ++i) {
        const auto g = s.on_frame(r.mem, kP2Only);
        test::require(g.device == 0 && g.bodies.shadow == body && input_device(r, body) == 2 && !g.spawn,
                      "unplugged: keeps its (now silent) controller id");
    }
    test::require(input_device(r, p2) == 1, "player 2 never changed");
    const auto h = s.on_frame(r.mem, kBoth);
    test::require(h.device == 2 && input_device(r, body) == 2 && s.device_fixes() == 0, "replugged: same slot");
}

// A body without an input object yet (mid-construction): no fault, no write through a null pointer.
void test_input_null_object() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + kInputSpec));
    r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);  // no input object: pointer 0
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.bodies.source == p2 && f.bodies.source_device == 0, "no input object reads as 0");
    const uint32_t body = r.add(1, 1);
    test::require(s.after_spawn(r.mem, 0x10001000, body), "after_spawn without an input object");
    // a write through the null pointer would fault (address 0x394 is not mapped) and fail after_spawn
    test::require(r.mem.read32(body + 0x4E0, 0) == 0, "still no input object");
}

// After a savestate load the shadow is found by the byte (the id word says nothing with input=).
void test_input_adopt_after_load() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + kInputSpec));
    r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    give_input(r, p2, 1);
    const uint32_t old = r.add(1, 1);
    give_input(r, old, 2);
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(!f.spawn && f.bodies.shadow == old && f.bodies.source == p2 && f.bodies.source_device == 1,
                  "adopted by list order, devices read from the bytes");
}

// Player 2 respawned after the shadow and nothing is remembered: the earlier body is the shadow when its input
// BYTE reads the shadow's last controller (the id words say the opposite here and must not be used).
void test_input_adopt_by_byte() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + kInputSpec));
    r.add(0, 5);
    const uint32_t old = r.add(1, 1);
    give_input(r, old, 1);
    test::require(s.on_frame(r.mem, kBoth).device == 2, "the shadow's controller is known (2)");
    r.remove(old);
    const uint32_t shadow = r.add(1, 1);  // word 1, byte 2
    give_input(r, shadow, 2);
    const uint32_t p2 = r.add(1, 2);  // word 2, byte 1
    give_input(r, p2, 1);
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.bodies.shadow == shadow && f.bodies.source == p2 && f.bodies.source_device == 1,
                  "the earlier body reads the shadow's controller");
    test::require(input_device(r, shadow) == 2 && input_device(r, p2) == 1, "both keep their controllers");
}

// The colour call count is a session counter: a savestate load (reset) keeps it.
void test_colour_count_survives_reset() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",colour_fn=02000300,colour_at=570,colour3=C3"));
    r.add(0, 5);
    r.add(1, 1);
    r.add(1, 2);
    test::require(s.on_frame(r.mem, kBoth).call_fn == 0x02000300 && s.colour_sets() == 1, "one call");
    s.reset();
    test::require(s.colour_sets() == 1, "kept across reset");
}

// Colours: while a shadow is in play each listed body gets the game's setColour once.
constexpr const char* kColourSpec = ",colour_fn=02000300,colour_at=570,colour1=A1,colour2=B2,colour3=C3";
void test_colour_parse() {
    const std::string base = "stage=1,count=2,objmgr=3,list=4,number=5,device=6,spawn=7";
    const sh::Spec s = sh::parse_spec(base + ",colour_fn=028F2DDC,colour_at=570,colour3=0");
    test::require(s.colour_fn == 0x028F2DDC && s.colour_at == 0x570 && s.colour_mask == 4 && s.colour3 == 0,
                  "colour id 0 is a colour (the mask tells)");
    test::require(sh::parse_spec(base + ",colour_fn=1,colour_at=2,colour1=7,colour2=8").colour_mask == 3, "1 + 2");
    test::require(sh::parse_spec(base).colour_mask == 0, "none");
    test::require_throws([&] { sh::parse_spec(base + ",colour3=1"); }, "colours need", "no setter");
    test::require_throws([&] { sh::parse_spec(base + ",colour_fn=1,colour3=1"); }, "colours need", "no field");
}

void test_colours() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + kColourSpec));
    const uint32_t p1 = r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    r.mem.write32(p1 + 0x570, 0x10, 0);
    r.mem.write32(p2 + 0x570, 0x20, 0);
    // two players only: the game's colours stay
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.spawn && f.call_fn == 0 && s.colour_sets() == 0, "no colour call before a shadow exists");
    const uint32_t body = r.add(1, 1);
    r.mem.write32(body + 0x570, 0x20, 0);  // spawned in the source's colour
    test::require(s.after_spawn(r.mem, f.stage, body), "after_spawn");
    auto g = s.on_frame(r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && g.call_a0 == p1 && g.call_a1 == 0xA1 &&
                      std::strcmp(g.call_what, "colour") == 0,
                  "player 1 first");
    r.mem.write32(p1 + 0x570, 0xA1, 0);  // the guest setter stored it
    g = s.on_frame(r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && g.call_a0 == p2 && g.call_a1 == 0xB2, "then player 2");
    r.mem.write32(p2 + 0x570, 0xB2, 0);
    g = s.on_frame(r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && g.call_a0 == body && g.call_a1 == 0xC3, "then the shadow");
    r.mem.write32(body + 0x570, 0xC3, 0);
    test::require(s.colour_sets() == 3, "three calls");
    for (int i = 0; i < 100; ++i) test::require(s.on_frame(r.mem, kBoth).call_fn == 0, "all set: no more calls");
    // the game changes player 2's colour back (a respawn copies the record): set again
    r.mem.write32(p2 + 0x570, 0x20, 0);
    g = s.on_frame(r.mem, kBoth);
    test::require(g.call_a0 == p2 && g.call_a1 == 0xB2 && s.colour_sets() == 4, "re-set");
}

// A setter that does not take: one call per body every 30 frames, and the other bodies still get theirs.
void test_colour_backoff() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + kColourSpec));
    const uint32_t p1 = r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    const uint32_t body = r.add(1, 2);
    auto g = s.on_frame(r.mem, kBoth);
    test::require(g.call_a0 == p1, "player 1 asked");
    g = s.on_frame(r.mem, kBoth);
    test::require(g.call_a0 == p2, "player 1 waits, player 2 asked");
    g = s.on_frame(r.mem, kBoth);
    test::require(g.call_a0 == body, "the shadow asked");
    int calls = 0;
    for (int i = 0; i < 26; ++i) calls += s.on_frame(r.mem, kBoth).call_fn != 0;
    test::require(calls == 0, "nobody asked again inside 30 frames");
    test::require(s.on_frame(r.mem, kBoth).call_fn == 0 && s.on_frame(r.mem, kBoth).call_fn == 0, "frames 30, 31");
    g = s.on_frame(r.mem, kBoth);
    test::require(g.call_a0 == p1 && s.colour_sets() == 4, "player 1 again after its 30 frames");
}

// Only the listed bodies; the shadow alone is the usual profile row.
void test_colour_shadow_only() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",colour_fn=02000300,colour_at=570,colour3=C3"));
    const uint32_t p1 = r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    const uint32_t body = r.add(1, 2);
    r.mem.write32(p1 + 0x570, 0x10, 0);
    r.mem.write32(p2 + 0x570, 0x20, 0);
    const auto g = s.on_frame(r.mem, kBoth);
    test::require(g.call_a0 == body && g.call_a1 == 0xC3, "the shadow only");
    r.mem.write32(body + 0x570, 0xC3, 0);
    for (int i = 0; i < 40; ++i) test::require(s.on_frame(r.mem, kBoth).call_fn == 0, "players 1 and 2 keep theirs");
    test::require(r.mem.read32(p1 + 0x570, 0) == 0x10 && r.mem.read32(p2 + 0x570, 0) == 0x20, "untouched");
}

// The colour call comes before the placement of a fresh body (the game colours right after it creates).
void test_colour_before_place() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) +
                                ",place=13C,vtable=8,pos=A0,colour_fn=02000300,colour_at=570,colour3=C3"));
    const uint32_t p1 = r.add(0, 5);
    r.add(1, 1);
    s.on_frame(r.mem, kBoth);
    s.on_frame(r.mem, kBoth);
    const auto f = s.on_frame(r.mem, kBoth);
    const uint32_t body = r.add(1, 1);
    r.mem.write32(body + 8, 0x10020000, 0);
    r.mem.write32(0x10020000 + 0x13C, 0x02000400, 0);
    test::require(f.spawn && s.after_spawn(r.mem, f.stage, body), "spawn");
    auto g = s.on_frame(r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && g.call_a0 == body, "colour first");
    r.mem.write32(body + 0x570, 0xC3, 0);
    g = s.on_frame(r.mem, kBoth);
    test::require(g.call_fn == 0x02000400 && g.call_a0 == body && g.call_a1 == p1 + 0xA0, "then the placement");
}
// Player 1 plays on a Pro Controller (input byte 2), player 2 on the first: the shadow may not share player 1's.
void test_input_first_on_a_channel() {
    Rig r;
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + kInputSpec));
    const uint32_t p1 = r.add(0, 5);
    give_input(r, p1, 2);
    const uint32_t p2 = r.add(1, 1);
    give_input(r, p2, 1);
    s.on_frame(r.mem, 0b111);
    s.on_frame(r.mem, 0b111);
    const auto f = s.on_frame(r.mem, 0b111);
    test::require(f.device == 3, "controller 2 is player 1's: the shadow takes 3");
    const auto g = s.on_frame(r.mem, 0b011);
    test::require(g.device == 0, "no free controller: none");
}


// ---- laneC: level start (fresh), intro steps, side place, fall + follow ----
constexpr const char* kIntro =
    "intro=028F00A0.me.#0+c9A8+0280E398.me.sD8+0293ACA4.m4EC+v13C.me.aA0+0280E0A0.me.sD0+02000400.ret.p1";

float getf(Rig& r, uint32_t a) {
    const uint32_t w = r.mem.read32(a, 0);
    float v;
    std::memcpy(&v, &w, 4);
    return v;
}
void put_xyz(Rig& r, uint32_t body, float x, float y, float z) {
    put_xy(r, body, x, y);
    uint32_t w;
    std::memcpy(&w, &z, 4);
    r.mem.write32(body + 0xA8, w, 0);
}
std::string fresh_spec(const std::string& extra = "") {
    return std::string(kSpec) + ",place=13C,vtable=8,pos=A0,fresh=5,side=1," + kIntro + extra;
}

void test_intro_parse() {
    const sh::Spec s = sh::parse_spec(fresh_spec());
    test::require(s.fresh == 5 && s.side == 1 && s.step_count == 7, "fresh, side, 7 steps");
    test::require(s.steps[0].fn == 0x028F00A0 && s.steps[0].a0.kind == sh::Spec::kMe &&
                      s.steps[0].a1.kind == sh::Spec::kConst && s.steps[0].a1.value == 0,
                  "call with me + #0");
    test::require(s.steps[1].copy && s.steps[1].fn == 0x9A8, "copy step");
    test::require(s.steps[2].a1.kind == sh::Spec::kSrcWord && s.steps[2].a1.value == 0xD8, "sD8");
    test::require(s.steps[3].a0.kind == sh::Spec::kMeWord && s.steps[3].a0.value == 0x4EC &&
                      s.steps[3].a1.kind == sh::Spec::kNone,
                  "mOFF as A0, no A1");
    test::require(s.steps[4].virt && s.steps[4].fn == 0x13C && s.steps[4].a1.kind == sh::Spec::kMeAddr &&
                      s.steps[4].a1.value == 0xA0,
                  "virtual + aOFF");
    test::require(s.steps[6].a0.kind == sh::Spec::kRet && s.steps[6].a1.kind == sh::Spec::kP1, "ret + p1");
    const sh::Spec one = sh::parse_spec(std::string(kSpec) + ",intro=02000400");
    test::require(one.step_count == 1 && one.steps[0].a0.kind == sh::Spec::kMe && one.steps[0].a1.kind == sh::Spec::kNone,
                  "A0 defaults to me");
    test::require(sh::parse_spec(std::string(kSpec) + ",intro=02000400.src").steps[0].a0.kind == sh::Spec::kSrc, "src");
    test::require(sh::parse_spec(kSpec).fresh == 0 && sh::parse_spec(kSpec).step_count == 0, "off by default");
    test::require(sh::parse_spec(std::string(kSpec) + ",fresh=12").fresh == 12, "fresh is decimal");
    const std::string b = kSpec;
    test::require_throws([&] { sh::parse_spec(b + ",intro=02000400.zz"); }, "bad intro argument", "bad token");
    test::require_throws([&] { sh::parse_spec(b + ",intro=02000400.#"); }, "bad intro argument", "empty const");
    test::require_throws([&] { sh::parse_spec(b + ",intro=02000400.#123456789"); }, "bad intro argument", "9 digits");
    test::require_throws([&] { sh::parse_spec(b + ",intro=02000400.me.me.me"); }, "at most 2", "3 arguments");
    test::require_throws([&] { sh::parse_spec(b + ",intro=c10.me"); }, "copy step", "copy with args");
    test::require_throws([&] { sh::parse_spec(b + ",intro=0"); }, "call to 0", "call to 0");
    test::require_throws([&] { sh::parse_spec(b + ",intro=02000400++02000400"); }, "empty intro step", "empty step");
    test::require_throws([&] { sh::parse_spec(b + ",intro=02000400.sXY"); }, "bad intro argument", "bad hex");
    std::string many = b + ",intro=1";
    for (int i = 0; i < 16; ++i) many += "+1";
    test::require_throws([&] { sh::parse_spec(many); }, "more than 16", "17 steps");
    std::string sixteen = b + ",intro=1";
    for (int i = 0; i < 15; ++i) sixteen += "+1";
    test::require(sh::parse_spec(sixteen).step_count == 16, "16 steps ok");
    test::require_throws([&] { sh::parse_spec(b + ",fall=10,drop=4"); }, "need place", "fall needs place");
    test::require_throws([&] { sh::parse_spec(b + ",follow=10"); }, "need place", "follow needs place");
    test::require_throws([&] { sh::parse_spec(b + ",place=13C,fall=10"); }, "fall needs drop", "fall needs drop");
}

// The level start as the game makes it: P1 and P2 appear in the same frame.
struct Start {
    Rig r;
    uint32_t p1 = 0, p2 = 0;
    explicit Start(sh::Shadow& s) {
        s.on_frame(r.mem, kBoth);  // primes (empty list)
        p1 = r.add(0, 5);
        p2 = r.add(1, 1);
        put_xyz(r, p1, 40.0f, 63.0f, 1.0f);
        put_xyz(r, p2, 42.5f, 63.0f, 1.0f);
        r.mem.write32(p2 + 0xD8, 0xA2EA0002, 0);
        r.mem.write32(p2 + 0xD0, 2, 0);
        r.mem.write32(p2 + 0x9A8, 0x00C0FFEE, 0);
    }
    uint32_t body() {
        const uint32_t b = r.add(1, 1);
        r.mem.write32(b + 8, 0x10030000, 0);
        r.mem.write32(0x10030000 + 0x13C, 0x02000300, 0);
        r.mem.write32(b + 0x4EC, 0x10031000, 0);
        r.mem.write32(0x10001000 + 0xF4, 3, 0);
        put_xyz(r, b, 30.0f, 22.0f, 0.0f);
        return b;
    }
};

void test_fresh_start_spawns_at_once_and_runs_steps() {
    sh::Shadow s(sh::parse_spec(fresh_spec() + ",start_delay=360,delay=30"));
    Start st(s);
    const auto f = s.on_frame(st.r.mem, kBoth);
    test::require(f.spawn && s.fresh_starts() == 1, "a level start spawns in the same frame (no delays)");
    const uint32_t b = st.body();
    test::require(s.after_spawn(st.r.mem, f.stage, b) && s.intro_pending(), "intro armed after the spawn");
    test::require(st.r.count() == 2, "count back to 2");
    auto c = s.intro_next(st.r.mem, 0);
    test::require(c.fn == 0x028F00A0 && c.a0 == b && c.a1 == 0 && c.step == 0, "step 0");
    test::require(getf(st.r, b + 0xA0) == 45.0f && getf(st.r, b + 0xA4) == 63.0f && getf(st.r, b + 0xA8) == 1.0f,
                  "side place: P2 + (P2 - P1) once more");
    c = s.intro_next(st.r.mem, 0x1234);
    test::require(st.r.mem.read32(b + 0x9A8, 0) == 0x00C0FFEE, "copy step ran");
    test::require(c.fn == 0x0280E398 && c.a0 == b && c.a1 == 0xA2EA0002 && c.step == 2, "activate into P2's area");
    c = s.intro_next(st.r.mem, 0);
    test::require(c.fn == 0x0293ACA4 && c.a0 == 0x10031000 && c.a1 == 0, "mOFF");
    c = s.intro_next(st.r.mem, 0);
    test::require(c.fn == 0x02000300 && c.a0 == b && c.a1 == b + 0xA0, "setPosition through the vtable");
    c = s.intro_next(st.r.mem, 0);
    test::require(c.fn == 0x0280E0A0 && c.a1 == 2, "P2's facing");
    c = s.intro_next(st.r.mem, 0xBEEF);
    test::require(c.fn == 0x02000400 && c.a0 == 0xBEEF && c.a1 == st.p1, "ret + p1");
    test::require(s.intro_next(st.r.mem, 0).fn == 0 && !s.intro_pending() && s.intros() == 1, "done");
    test::require(s.intro_next(st.r.mem, 0).fn == 0 && s.intros() == 1, "nothing after done");
    for (int i = 0; i < 20; ++i) {
        const auto g = s.on_frame(st.r.mem, kBoth);
        test::require(!g.spawn && !g.intro && g.call_fn == 0, "no place/activate after the steps");
    }
}

void test_fresh_side_zero_and_no_p1_offset() {
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",place=13C,pos=A0,fresh=5,side=0,intro=02000400"));
    Start st(s);
    const auto f = s.on_frame(st.r.mem, kBoth);
    const uint32_t b = st.body();
    test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn");
    test::require(s.intro_next(st.r.mem, 0).fn == 0x02000400, "step");
    test::require(getf(st.r, b + 0xA0) == 42.5f, "side=0: the source's own spot");
}

void test_fresh_without_steps() {
    // a level start without intro steps: spawned at once, then the old place + activate
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",place=13C,vtable=8,pos=A0,fresh=5,start_delay=360"));
    Start st(s);
    const auto f = s.on_frame(st.r.mem, kBoth);
    test::require(f.spawn, "spawned at once");
    const uint32_t b = st.body();
    test::require(s.after_spawn(st.r.mem, f.stage, b) && !s.intro_pending(), "no intro without steps");
    const auto g = s.on_frame(st.r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && g.call_a1 == st.p1 + 0xA0, "placed at player 1 as before");
}

void test_join_is_not_a_level_start() {
    sh::Shadow s(sh::parse_spec(fresh_spec() + ",start_delay=10"));
    Rig r;
    s.on_frame(r.mem, kBoth);
    r.add(0, 5);
    for (int i = 0; i < 20; ++i) s.on_frame(r.mem, kBoth);  // player 1 is old
    r.add(1, 1);                                          // P2 drops in
    int first = -1;
    for (int i = 0; i < 40 && first < 0; ++i)
        if (s.on_frame(r.mem, kBoth).spawn) first = i;
    test::require(first == 10 + 2 && s.fresh_starts() == 0, "a drop-in join waits start_delay + delay");
    const uint32_t body = r.add(1, 1);
    test::require(s.after_spawn(r.mem, 0x10001000, body) && !s.intro_pending(), "old path: no intro");
}

void test_fresh_window() {
    // P2 appears `fresh` frames after P1: still a start; one frame later: not
    for (int late = 5; late <= 6; ++late) {
        sh::Shadow s(sh::parse_spec(fresh_spec() + ",start_delay=100"));
        Rig r;
        s.on_frame(r.mem, kBoth);
        r.add(0, 5);
        for (int i = 0; i < late; ++i) s.on_frame(r.mem, kBoth);
        r.add(1, 1);
        const bool spawn = s.on_frame(r.mem, kBoth).spawn;
        test::require(spawn == (late == 5), late == 5 ? "inside the window" : "outside the window");
    }
}

void test_first_frame_primes_only() {
    sh::Shadow s(sh::parse_spec(fresh_spec() + ",start_delay=100"));
    Rig r;
    r.add(0, 5);
    r.add(1, 1);
    test::require(!s.on_frame(r.mem, kBoth).spawn && s.fresh_starts() == 0, "a state load mid-level is no start");
    s.reset();
    test::require(!s.on_frame(r.mem, kBoth).spawn && s.fresh_starts() == 0, "nor after reset");
    // a new stage pointer primes again
    r.mem.write32(0x10000000, 0x10001800, 0);
    r.mem.write32(0x10001800 + 0xF4, 2, 0);
    test::require(!s.on_frame(r.mem, kBoth).spawn && s.fresh_starts() == 0, "nor on a new stage");
}

void test_fresh_expires_without_controller() {
    sh::Shadow s(sh::parse_spec(fresh_spec() + ",start_delay=100"));
    Start st(s);
    for (int i = 0; i < 10; ++i) test::require(!s.on_frame(st.r.mem, kP2Only).spawn, "no P3 controller");
    int first = -1;
    for (int i = 0; i < 200 && first < 0; ++i)
        if (s.on_frame(st.r.mem, kBoth).spawn) first = i;
    test::require(first > 50, "a late controller takes the start_delay path");
    const uint32_t b = st.body();
    test::require(s.after_spawn(st.r.mem, 0x10001000, b) && !s.intro_pending(), "no intro mid-level");
}

void test_fresh_keeps_a_surviving_shadow() {
    sh::Shadow s(sh::parse_spec(fresh_spec()));
    Rig r;
    s.on_frame(r.mem, kBoth);
    const uint32_t p1 = r.add(0, 5);
    for (int i = 0; i < 10; ++i) s.on_frame(r.mem, kBoth);
    const uint32_t p2 = r.add(1, 1);
    const uint32_t old = r.add(1, 2);  // adopted shadow (P2 joined late: no level start)
    r.mem.write32(old + 8, 0x10030000, 0);
    r.mem.write32(0x10030000 + 0x13C, 0x02000300, 0);
    for (int i = 0; i < 10; ++i) test::require(!s.on_frame(r.mem, kBoth).intro, "no start yet");
    test::require(s.fresh_starts() == 0, "a join is no start");
    // the game's setup makes P1 and P2 anew; the shadow survives
    r.remove(p1);
    r.remove(p2);
    const uint32_t n1 = r.add(0, 5);
    const uint32_t n2 = r.add(1, 1);
    put_xyz(r, n1, 0.0f, 0.0f, 0.0f);
    put_xyz(r, n2, 2.0f, 0.0f, 0.0f);
    const auto f = s.on_frame(r.mem, kBoth);
    test::require(f.intro && !f.spawn && f.bodies.shadow == old && f.bodies.source == n2 && s.intro_pending(),
                  "intro on the kept shadow");
    test::require(s.intro_next(r.mem, 0).fn == 0x028F00A0 && getf(r, old + 0xA0) == 4.0f, "steps + side place");
    while (s.intro_next(r.mem, 0).fn != 0) {
    }
    test::require(!s.on_frame(r.mem, kBoth).intro, "once");
}

void test_intro_virtual_zero_is_a_fault() {
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",place=13C,pos=A0,fresh=5,intro=v13C.me.aA0+02000400"));
    Start st(s);
    const auto f = s.on_frame(st.r.mem, kBoth);
    const uint32_t b = st.body();
    st.r.mem.write32(0x10030000 + 0x13C, 0, 0);
    test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn");
    test::require(s.intro_next(st.r.mem, 0).fn == 0 && s.intro_faults() == 1 && s.intros() == 0 && !s.intro_pending(),
                  "a 0 virtual ends the steps");
    sh::Shadow t(sh::parse_spec(std::string(kSpec) + ",place=13C,pos=A0,fresh=5,intro=02000400.s40000000"));
    Start st2(t);
    const auto g = t.on_frame(st2.r.mem, kBoth);
    const uint32_t b2 = st2.body();
    test::require(g.spawn && t.after_spawn(st2.r.mem, g.stage, b2), "spawn 2");
    st2.r.mem.write32(st2.p2 + 0x40000000 - 0x40000000, 0, 0);
    test::require(t.intro_next(st2.r.mem, 0).fn == 0 && t.intro_faults() == 1, "unreadable argument ends the steps");
    t.intro_failed();
    test::require(t.intro_faults() == 2 && !t.intro_pending(), "intro_failed counts");
}

void test_fall_fallback() {
    sh::Shadow s(sh::parse_spec(fresh_spec(",fall=3,drop=4")));
    Start st(s);
    const auto f = s.on_frame(st.r.mem, kBoth);
    const uint32_t b = st.body();
    test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn");
    while (s.intro_next(st.r.mem, 0).fn != 0) {
    }
    // fine at its place: no fallback
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0 && s.on_frame(st.r.mem, kBoth).call_fn == 0, "wait");
    put_xyz(st.r, b, 45.0f + 3.9f, 63.0f - 3.9f, 1.0f);
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0 && s.fallbacks() == 0, "inside drop: kept");
    // a second run: it fell
    sh::Shadow t(sh::parse_spec(fresh_spec(",fall=3,drop=4")));
    Start s2(t);
    const auto g = t.on_frame(s2.r.mem, kBoth);
    const uint32_t c = s2.body();
    test::require(g.spawn && t.after_spawn(s2.r.mem, g.stage, c), "spawn 2");
    while (t.intro_next(s2.r.mem, 0).fn != 0) {
    }
    put_xyz(s2.r, c, 45.0f, 40.0f, 1.0f);
    test::require(t.on_frame(s2.r.mem, kBoth).call_fn == 0 && t.on_frame(s2.r.mem, kBoth).call_fn == 0, "frames 1-2");
    const auto h = t.on_frame(s2.r.mem, kBoth);
    test::require(h.call_fn == 0x02000300 && h.call_a0 == c && h.call_a1 == c + 0xA0 && t.fallbacks() == 1 &&
                      std::string(h.call_what) == "fallback",
                  "frame 3: fallback");
    test::require(getf(s2.r, c + 0xA0) == 41.25f && getf(s2.r, c + 0xA4) == 63.0f, "P2's spot, half way back to P1");
    for (int i = 0; i < 10; ++i) test::require(t.on_frame(s2.r.mem, kBoth).call_fn == 0, "once");
    // pushed sideways (a wall) counts too
    sh::Shadow u(sh::parse_spec(fresh_spec(",fall=1,drop=4")));
    Start s3(u);
    const auto k = u.on_frame(s3.r.mem, kBoth);
    const uint32_t d = s3.body();
    test::require(k.spawn && u.after_spawn(s3.r.mem, k.stage, d), "spawn 3");
    while (u.intro_next(s3.r.mem, 0).fn != 0) {
    }
    put_xyz(s3.r, d, 45.0f - 4.5f, 63.0f, 1.0f);
    test::require(u.on_frame(s3.r.mem, kBoth).call_fn == 0x02000300 && u.fallbacks() == 1, "x off counts");
    sh::Shadow v(sh::parse_spec(fresh_spec(",fall=1,drop=4")));
    Start s4(v);
    const auto m = v.on_frame(s4.r.mem, kBoth);
    const uint32_t e = s4.body();
    test::require(m.spawn && v.after_spawn(s4.r.mem, m.stage, e), "spawn 4");
    while (v.intro_next(s4.r.mem, 0).fn != 0) {
    }
    s4.r.mem.write32(e + 0xA4, 0x7FC00000, 0);
    test::require(v.on_frame(s4.r.mem, kBoth).call_fn == 0x02000300, "NaN counts");
}

void test_follow() {
    sh::Shadow s(sh::parse_spec(fresh_spec(",follow=12")));
    Start st(s);
    const auto f = s.on_frame(st.r.mem, kBoth);
    const uint32_t b = st.body();
    test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn");
    while (s.intro_next(st.r.mem, 0).fn != 0) {
    }
    put_xyz(st.r, st.p2, 42.5f + 11.0f, 63.0f, 1.0f);  // walking/running: under 12 a frame
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0 && s.follows() == 0, "a step is no jump");
    put_xyz(st.r, st.p2, 300.0f, 63.0f, 1.0f);  // a pipe: P2 elsewhere
    const auto g = s.on_frame(st.r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && s.follows() == 1 && std::string(g.call_what) == "follow", "follow");
    test::require(getf(st.r, b + 0xA0) == 302.5f, "next to P2 with the start offset");
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0 && s.follows() == 1, "P2 stays there: no second follow");
    put_xyz(st.r, st.p2, 300.0f, 63.0f - 12.5f, 1.0f);
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0x02000300 && s.follows() == 2, "y jumps too");
    put_xyz(st.r, st.p2, 300.0f, 63.0f + 12.5f, 1.0f);
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0x02000300 && s.follows() == 3, "both directions");
    put_xyz(st.r, st.p2, 300.0f - 12.5f, 75.5f, 1.0f);
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0x02000300 && s.follows() == 4, "x left");
    // no follow key: nothing
    sh::Shadow t(sh::parse_spec(fresh_spec()));
    Start s2(t);
    const auto h = t.on_frame(s2.r.mem, kBoth);
    const uint32_t c = s2.body();
    test::require(h.spawn && t.after_spawn(s2.r.mem, h.stage, c), "spawn 2");
    while (t.intro_next(s2.r.mem, 0).fn != 0) {
    }
    put_xyz(s2.r, s2.p2, 300.0f, 63.0f, 1.0f);
    test::require(t.on_frame(s2.r.mem, kBoth).call_fn == 0, "follow off");
}

// reviewfix 01-01: player 2 dies and respawns far away (egg / revive acts): that is no door or pipe, so the
// shadow is not pulled along; the first frame after the acts only takes the new spot, a real jump after it
// is followed again.
void test_follow_skips_source_respawn() {
    sh::Shadow s(sh::parse_spec(fresh_spec(",follow=12")));
    Start st(s);
    const auto f = s.on_frame(st.r.mem, kBoth);
    const uint32_t b = st.body();
    test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn");
    while (s.intro_next(st.r.mem, 0).fn != 0) {
    }
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0, "settled");
    s.set_source_in_egg(true);
    put_xyz(st.r, st.p2, 120.0f, 80.0f, 1.0f);  // the egg floats off
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0 && s.follows() == 0, "P2 in its egg: no follow");
    put_xyz(st.r, st.p2, 300.0f, 63.0f, 1.0f);  // respawned, still in the revive act
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0 && s.follows() == 0, "respawn spot: no follow");
    s.set_source_in_egg(false);
    put_xyz(st.r, st.p2, 330.0f, 63.0f, 1.0f);  // out of the acts: the last egg-frame spot is not the base
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0 && s.follows() == 0, "first frame after: only primes");
    put_xyz(st.r, st.p2, 600.0f, 63.0f, 1.0f);
    const auto g = s.on_frame(st.r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && s.follows() == 1, "a real jump after the respawn is followed");
}

void test_follow_without_start_offset() {
    // a shadow from the old path (no level start): the offset is P1 -> P2 at the jump
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",place=13C,vtable=8,pos=A0,follow=12"));
    Rig r;
    const uint32_t p1 = r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    const uint32_t b = r.add(1, 2);
    r.mem.write32(b + 8, 0x10030000, 0);
    r.mem.write32(0x10030000 + 0x13C, 0x02000300, 0);
    put_xyz(r, p1, 10.0f, 0.0f, 0.0f);
    put_xyz(r, p2, 11.0f, 0.0f, 0.0f);
    for (int i = 0; i < 3; ++i) s.on_frame(r.mem, kBoth);
    put_xyz(r, p1, 100.0f, 0.0f, 0.0f);
    put_xyz(r, p2, 103.0f, 0.0f, 0.0f);
    const auto g = s.on_frame(r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && getf(r, b + 0xA0) == 106.0f, "offset P1 -> P2 applied once more");
    // a new source body is no jump
    r.remove(p2);
    const uint32_t q = r.add(1, 1);
    put_xyz(r, q, 500.0f, 0.0f, 0.0f);
    test::require(s.on_frame(r.mem, kBoth).call_fn == 0, "new source body: no follow");
}

void test_leash_beside_player1() {
    // with a level-start offset the leash puts the shadow next to player 1, away from P2, not onto P1
    sh::Shadow s(sh::parse_spec(fresh_spec(",leash=24")));
    Start st(s);
    const auto f = s.on_frame(st.r.mem, kBoth);
    const uint32_t b = st.body();
    test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn");
    while (s.intro_next(st.r.mem, 0).fn != 0) {
    }
    put_xyz(st.r, b, 45.0f - 30.0f, 70.0f, 7.0f);  // off the leash; y, z elsewhere
    put_xyz(st.r, st.p2, 30.0f, 60.0f, 1.0f);       // P2 left of P1
    const auto g = s.on_frame(st.r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && g.call_a0 == b && g.call_a1 == b + 0xA0 && s.teleports() == 1, "leash call");
    test::require(getf(st.r, b + 0xA0) == 42.5f && getf(st.r, b + 0xA4) == 63.0f && getf(st.r, b + 0xA8) == 1.0f,
                  "P1 + 2.5 (the start distance), on the right: P2 is left");
    for (int i = 0; i < 60; ++i) s.on_frame(st.r.mem, kBoth);
    put_xyz(st.r, st.p2, 50.0f, 60.0f, 1.0f);  // P2 right of P1
    put_xyz(st.r, b, -100.0f, 63.0f, 1.0f);
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0x02000300 && getf(st.r, b + 0xA0) == 37.5f, "left side");
    // gap only (no level start)
    sh::Shadow t(sh::parse_spec(std::string(kSpec) + ",place=13C,vtable=8,pos=A0,leash=24,gap=40"));
    Rig r;
    const uint32_t p1 = r.add(0, 5);
    r.add(1, 1);
    const uint32_t c = r.add(1, 2);
    r.mem.write32(c + 8, 0x10030000, 0);
    r.mem.write32(0x10030000 + 0x13C, 0x02000300, 0);
    put_xyz(r, p1, 10.0f, 5.0f, 0.0f);
    put_xyz(r, c, 100.0f, 5.0f, 0.0f);
    const auto h = t.on_frame(r.mem, kBoth);
    test::require(h.call_fn == 0x02000300 && getf(r, c + 0xA0) == 14.0f && getf(r, c + 0xA4) == 5.0f, "gap 4.0, P2 at 0 = left");
}

void test_follow_gap() {
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",place=13C,vtable=8,pos=A0,follow=12,gap=40"));
    Rig r;
    const uint32_t p1 = r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    const uint32_t b = r.add(1, 2);
    r.mem.write32(b + 8, 0x10030000, 0);
    r.mem.write32(0x10030000 + 0x13C, 0x02000300, 0);
    put_xyz(r, p1, 10.0f, 0.0f, 0.0f);
    put_xyz(r, p2, 30.0f, 0.0f, 0.0f);
    for (int i = 0; i < 3; ++i) s.on_frame(r.mem, kBoth);
    put_xyz(r, p1, 100.0f, 0.0f, 0.0f);
    put_xyz(r, p2, 90.0f, 2.0f, 0.0f);  // P2 left of P1 after the pipe
    test::require(s.on_frame(r.mem, kBoth).call_fn == 0x02000300 && getf(r, b + 0xA0) == 86.0f && getf(r, b + 0xA4) == 2.0f,
                  "gap on the P1 -> P2 side, not the (large) P1 -> P2 distance");
}

void test_lock_sync_and_mirror() {
    sh::Shadow s(sh::parse_spec(fresh_spec(",lock=5F4,face_fn=02000500,face_at=D0")));
    Start st(s);
    const auto f = s.on_frame(st.r.mem, kBoth);
    const uint32_t b = st.body();
    test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn");
    while (s.intro_next(st.r.mem, 0).fn != 0) {
    }
    st.r.mem.write32(b + 0xD0, 2, 0);  // facing as P2 (the intro step)
    st.r.mem.write8(st.p2 + 0x5F4, 1, 0);  // P2 held by the intro
    auto g = s.on_frame(st.r.mem, kBoth);
    test::require(st.r.mem.read8(b + 0x5F4, 0) == 1 && s.lock_syncs() == 1, "the shadow is held with P2");
    test::require(g.call_fn == 0, "at its place: no mirror call");
    put_xyz(st.r, st.p2, 50.0f, 60.0f, 1.0f);  // the script moves P2
    g = s.on_frame(st.r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && g.call_a1 == b + 0xA0 && std::string(g.call_what) == "mirror" && s.mirrors() == 1,
                  "mirror: setPosition");
    test::require(getf(st.r, b + 0xA0) == 52.5f && getf(st.r, b + 0xA4) == 60.0f, "P2 + the side offset");
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0, "in place: nothing");
    put_xyz(st.r, st.p2, 50.0f, 60.0f, 1.5f);
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0x02000300, "z counts");
    st.r.mem.write32(st.p2 + 0xD0, 1, 0);  // P2 turns
    g = s.on_frame(st.r.mem, kBoth);
    test::require(g.call_fn == 0x02000500 && g.call_a0 == b && g.call_a1 == 1 && std::string(g.call_what) == "face", "facing");
    st.r.mem.write32(b + 0xD0, 1, 0);
    {
        // held far from player 1: the leash stays out of it
        sh::Shadow u(sh::parse_spec(fresh_spec(",lock=5F4,leash=24")));
        Start s2(u);
        const auto k = u.on_frame(s2.r.mem, kBoth);
        const uint32_t c = s2.body();
        test::require(k.spawn && u.after_spawn(s2.r.mem, k.stage, c), "spawn (leash)");
        while (u.intro_next(s2.r.mem, 0).fn != 0) {
        }
        s2.r.mem.write8(s2.p2 + 0x5F4, 1, 0);
        put_xyz(s2.r, s2.p2, 140.0f, 63.0f, 1.0f);
        put_xyz(s2.r, c, 142.5f, 63.0f, 1.0f);
        for (int i = 0; i < 5; ++i) test::require(u.on_frame(s2.r.mem, kBoth).call_fn == 0 && u.teleports() == 0, "no leash while held");
        s2.r.mem.write8(s2.p2 + 0x5F4, 0, 0);
        test::require(u.on_frame(s2.r.mem, kBoth).call_fn == 0x02000300 && u.teleports() == 1, "leash again after the release");
        // held, then the source goes away: the hold is not remembered
        for (int i = 0; i < 61; ++i) u.on_frame(s2.r.mem, kBoth);
        s2.r.mem.write8(s2.p2 + 0x5F4, 1, 0);
        put_xyz(s2.r, s2.p2, 140.0f, 63.0f, 1.0f);
        put_xyz(s2.r, c, 142.5f, 63.0f, 1.0f);
        u.on_frame(s2.r.mem, kBoth);
        s2.r.remove(s2.p2);
        const uint64_t tp = u.teleports();
        for (int i = 0; i < 3; ++i) u.on_frame(s2.r.mem, kBoth);
        test::require(u.teleports() == tp + 1, "no source: the leash works again");
    }
    // P2 released: the shadow too, and no more mirroring
    st.r.mem.write8(st.p2 + 0x5F4, 0, 0);
    put_xyz(st.r, st.p2, 70.0f, 60.0f, 1.5f);
    g = s.on_frame(st.r.mem, kBoth);
    test::require(st.r.mem.read8(b + 0x5F4, 0) == 0 && s.lock_syncs() == 2 && g.call_fn == 0, "released with P2");
    // the shadow's own hold (its own reasons) is left alone while P2's byte does not change
    st.r.mem.write8(b + 0x5F4, 1, 0);
    s.on_frame(st.r.mem, kBoth);
    test::require(st.r.mem.read8(b + 0x5F4, 0) == 1 && s.lock_syncs() == 2, "no edge: untouched");
    s.reset();
    test::require(s.lock_syncs() == 2 && s.mirrors() == 2, "counts kept across reset");
}

void test_lock_new_source_copied() {
    // a new source (level start) is copied at once even when its byte equals the last one seen
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",place=13C,vtable=8,pos=A0,lock=5F4,gap=40"));
    Rig r;
    r.add(0, 5);
    const uint32_t p2 = r.add(1, 1);
    const uint32_t b = r.add(1, 2);
    r.mem.write32(b + 8, 0x10030000, 0);
    r.mem.write32(0x10030000 + 0x13C, 0x02000300, 0);
    r.mem.write8(p2 + 0x5F4, 1, 0);
    s.on_frame(r.mem, kBoth);
    test::require(r.mem.read8(b + 0x5F4, 0) == 1, "first frame copies");
    r.mem.write8(b + 0x5F4, 0, 0);
    r.remove(p2);
    const uint32_t q = r.add(1, 1);
    r.mem.write8(q + 0x5F4, 1, 0);
    s.on_frame(r.mem, kBoth);
    test::require(r.mem.read8(b + 0x5F4, 0) == 1, "a new source is copied at once");
    // no level-start offset: the gap, on the P1 -> P2 side
    put_xyz(r, q, 20.0f, 0.0f, 0.0f);
    const auto g = s.on_frame(r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && getf(r, b + 0xA0) == 24.0f, "mirror with the gap (P2 right of P1 at 0)");
    {
        sh::Shadow t(sh::parse_spec(std::string(kSpec) + ",place=13C,vtable=8,pos=A0,lock=5F4"));
        Rig r2;
        const uint32_t a1 = r2.add(0, 5);
        const uint32_t a2 = r2.add(1, 1);
        const uint32_t a3 = r2.add(1, 2);
        r2.mem.write32(a3 + 8, 0x10030000, 0);
        r2.mem.write32(0x10030000 + 0x13C, 0x02000300, 0);
        put_xyz(r2, a1, 0.0f, 0.0f, 0.0f);
        put_xyz(r2, a2, 20.0f, 0.0f, 0.0f);
        put_xyz(r2, a3, 24.0f, 0.0f, 0.0f);
        r2.mem.write8(a2 + 0x5F4, 1, 0);
        for (int i = 0; i < 40; ++i) {
            const auto k = t.on_frame(r2.mem, kBoth);
            test::require(std::string(k.call_what) != "mirror" && t.mirrors() == 0, "no offset at all: no mirror");
        }
        test::require(r2.mem.read8(a3 + 0x5F4, 0) == 1, "the lock byte still copied (t ran)");
    }
    const std::string base = kSpec;
    test::require_throws([&] { sh::parse_spec(base + ",lock=5F4"); }, "lock needs place", "lock needs place");
    test::require_throws([&] { sh::parse_spec(base + ",place=13C,face_fn=1"); }, "face_fn and face_at", "face pair");
    test::require_throws([&] { sh::parse_spec(base + ",place=13C,face_at=D0"); }, "face_fn and face_at", "face pair 2");
}

void test_review_fixes() {
    // face once per new facing: a face_fn that does not take does not starve the mirror
    {
        sh::Shadow s(sh::parse_spec(fresh_spec(",lock=5F4,face_fn=02000500,face_at=D0")));
        Start st(s);
        const auto f = s.on_frame(st.r.mem, kBoth);
        const uint32_t b = st.body();
        test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn");
        while (s.intro_next(st.r.mem, 0).fn != 0) {
        }
        st.r.mem.write32(b + 0xD0, 2, 0);
        st.r.mem.write32(st.p2 + 0xD0, 1, 0);
        st.r.mem.write8(st.p2 + 0x5F4, 1, 0);
        test::require(std::string(s.on_frame(st.r.mem, kBoth).call_what) == "face", "face asked");
        put_xyz(st.r, st.p2, 50.0f, 60.0f, 1.0f);
        const auto g = s.on_frame(st.r.mem, kBoth);
        test::require(std::string(g.call_what) == "mirror", "the facing did not take: the mirror still runs");
        // P2 goes away while held: the hold we set is released
        test::require(st.r.mem.read8(b + 0x5F4, 0) == 1, "held");
        st.r.remove(st.p2);
        s.on_frame(st.r.mem, kBoth);
        test::require(st.r.mem.read8(b + 0x5F4, 0) == 0, "released when P2 is gone");
    }
    // a hold the game set on the shadow itself is not released when P2 goes
    {
        sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",place=13C,vtable=8,pos=A0,lock=5F4"));
        Rig r;
        r.add(0, 5);
        const uint32_t p2 = r.add(1, 1);
        const uint32_t b = r.add(1, 2);
        s.on_frame(r.mem, kBoth);
        s.on_frame(r.mem, kBoth);
        r.mem.write8(b + 0x5F4, 1, 0);
        r.remove(p2);
        for (int i = 0; i < 3; ++i) s.on_frame(r.mem, kBoth);
        test::require(r.mem.read8(b + 0x5F4, 0) == 1, "not ours: left alone");
    }
    // a new shadow while P2 is held gets the hold at once
    {
        sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",place=13C,vtable=8,pos=A0,lock=5F4"));
        Rig r;
        r.add(0, 5);
        const uint32_t p2 = r.add(1, 1);
        const uint32_t b = r.add(1, 2);
        r.mem.write8(p2 + 0x5F4, 1, 0);
        for (int i = 0; i < 3; ++i) s.on_frame(r.mem, kBoth);
        test::require(r.mem.read8(b + 0x5F4, 0) == 1, "first shadow held");
        r.remove(b);
        const uint32_t c = r.add(1, 2);
        for (int i = 0; i < 3; ++i) s.on_frame(r.mem, kBoth);
        test::require(r.mem.read8(c + 0x5F4, 0) == 1, "a new shadow is held too");
    }
    // a new level: the last level's side offset does not carry over (gap again)
    {
        sh::Shadow s(sh::parse_spec(fresh_spec(",leash=24,gap=40")));
        Start st(s);
        const auto f = s.on_frame(st.r.mem, kBoth);
        const uint32_t b = st.body();
        test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn (stage)");
        while (s.intro_next(st.r.mem, 0).fn != 0) {
        }
        st.r.mem.write32(0x10000000, 0x10001800, 0);  // another stage
        s.on_frame(st.r.mem, kBoth);
        put_xyz(st.r, b, -200.0f, 63.0f, 1.0f);
        for (int i = 0; i < 80; ++i) s.on_frame(st.r.mem, kBoth);
        test::require(getf(st.r, b + 0xA0) == 36.0f, "P1 - gap 4.0 (away from P2), not the old 2.5");
        // a follow on the new level uses the gap, not a zero offset onto P2
        sh::Shadow u(sh::parse_spec(fresh_spec(",follow=8,gap=40")));
        Start s2(u);
        const auto k = u.on_frame(s2.r.mem, kBoth);
        const uint32_t c = s2.body();
        test::require(k.spawn && u.after_spawn(s2.r.mem, k.stage, c), "spawn (stage 2)");
        while (u.intro_next(s2.r.mem, 0).fn != 0) {
        }
        s2.r.mem.write32(0x10000000, 0x10001800, 0);
        for (int i = 0; i < 3; ++i) u.on_frame(s2.r.mem, kBoth);
        put_xyz(s2.r, s2.p2, 142.5f, 63.0f, 1.0f);  // a pipe
        test::require(std::string(u.on_frame(s2.r.mem, kBoth).call_what) == "follow" && getf(s2.r, c + 0xA0) == 146.5f,
                      "follow: P2 + gap");
    }
    // the leash target is kept under half the leash (a wide start offset)
    {
        sh::Shadow s(sh::parse_spec(fresh_spec(",leash=24")));
        Start st(s);
        put_xyz(st.r, st.p2, 70.0f, 63.0f, 1.0f);  // P2 30 right of P1 at the start
        const auto f = s.on_frame(st.r.mem, kBoth);
        const uint32_t b = st.body();
        test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn (wide)");
        while (s.intro_next(st.r.mem, 0).fn != 0) {
        }
        put_xyz(st.r, b, -200.0f, 63.0f, 1.0f);
        const auto g = s.on_frame(st.r.mem, kBoth);
        test::require(g.call_fn == 0x02000300 && getf(st.r, b + 0xA0) == 40.0f - 12.0f,
                      "P1 - 12 (half the leash, away from P2), not - 30");
    }
}

void test_laneC_counters_survive_reset() {
    sh::Shadow s(sh::parse_spec(fresh_spec(",fall=1,drop=4,follow=12")));
    Start st(s);
    const auto f = s.on_frame(st.r.mem, kBoth);
    const uint32_t b = st.body();
    test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn");
    while (s.intro_next(st.r.mem, 0).fn != 0) {
    }
    put_xyz(st.r, b, 0.0f, 0.0f, 0.0f);
    s.on_frame(st.r.mem, kBoth);  // fall check fires
    s.on_frame(st.r.mem, kBoth);  // follow sees P2
    put_xyz(st.r, st.p2, 300.0f, 63.0f, 1.0f);
    s.on_frame(st.r.mem, kBoth);
    test::require(s.fresh_starts() == 1 && s.intros() == 1 && s.fallbacks() == 1 && s.follows() == 1, "counts");
    s.intro_failed();
    s.reset();
    test::require(s.fresh_starts() == 1 && s.intros() == 1 && s.fallbacks() == 1 && s.follows() == 1 &&
                      s.intro_faults() == 1,
                  "kept across reset");
}
} // namespace

// yoshi3p int (lanes B + C): the gap leash (lane C) also waits while the bubble holds it (lane B)
void test_int_gap_leash_waits_for_bubble() {
    sh::Shadow t(sh::parse_spec(std::string(kSpec) + ",place=13C,vtable=8,pos=A0,leash=24,gap=40"));
    Rig r;
    const uint32_t p1 = r.add(0, 5);
    r.add(1, 1);
    const uint32_t c = r.add(1, 2);
    r.mem.write32(c + 8, 0x10030000, 0);
    r.mem.write32(0x10030000 + 0x13C, 0x02000300, 0);
    put_xyz(r, p1, 10.0f, 5.0f, 0.0f);
    put_xyz(r, c, 100.0f, 50.0f, 0.0f);
    t.set_hold_leash(true);
    for (int i = 0; i < 100; ++i) test::require(t.on_frame(r.mem, kBoth).call_fn == 0, "bubble hold: no gap leash");
    test::require(t.teleports() == 0 && getf(r, c + 0xA0) == 100.0f, "untouched while held");
    t.set_hold_leash(false);
    const auto h = t.on_frame(r.mem, kBoth);
    test::require(h.call_fn == 0x02000300 && getf(r, c + 0xA0) == 14.0f && t.teleports() == 1, "released: gap leash beside P1");
}

// yoshi3p int: the bubble call is not issued over the shadow's own work or while held
void test_int_bubble_may_call() {
    sh::Shadow::Frame f;
    test::require(sh::bubble_may_call(f, true, false), "idle frame, same body: ok");
    test::require(!sh::bubble_may_call(f, false, false), "other body: no");
    test::require(!sh::bubble_may_call(f, true, true), "held with P2: no");
    f.call_fn = 0x02000300;
    test::require(!sh::bubble_may_call(f, true, false), "own call: no");
    f.call_fn = 0;
    f.spawn = true;
    test::require(!sh::bubble_may_call(f, true, false), "spawn: no");
    f.spawn = false;
    f.intro = true;
    test::require(!sh::bubble_may_call(f, true, false), "intro steps: no");
    // reviewfix 01-01: the request's body and level, against last frame's (the stage word kept by the caller)
    test::require(sh::same_shadow_body(0x10001000, 0x20000000, 0x10001000, 0x20000000), "same body, same level: yes");
    test::require(!sh::same_shadow_body(0x10001000, 0x20000000, 0x10001000, 0x20004000), "same address in a new level: no");
    test::require(!sh::same_shadow_body(0x10001000, 0x20000000, 0x10002000, 0x20000000), "another body: no");
    test::require(!sh::same_shadow_body(0, 0x20000000, 0, 0x20000000), "no body last frame: no");
    // held() follows the source's lock byte
    sh::Shadow s(sh::parse_spec(fresh_spec(",lock=5F4")));
    Start st(s);
    const auto g = s.on_frame(st.r.mem, kBoth);
    const uint32_t b = st.body();
    test::require(g.spawn && s.after_spawn(st.r.mem, g.stage, b), "spawn");
    while (s.intro_next(st.r.mem, 0).fn != 0) {
    }
    s.on_frame(st.r.mem, kBoth);
    test::require(!s.held(), "not held");
    st.r.mem.write8(st.p2 + 0x5F4, 1, 0);
    s.on_frame(st.r.mem, kBoth);
    test::require(s.held(), "held with P2");
    st.r.mem.write8(st.p2 + 0x5F4, 0, 0);
    s.on_frame(st.r.mem, kBoth);
    test::require(!s.held(), "released with P2");
}

// yoshi3p int: fall and follow leave the shadow alone while it is in the game's egg (lane B calm acts)
void test_int_egg_blocks_fall_and_follow() {
    sh::Shadow s(sh::parse_spec(fresh_spec(",follow=12,fall=3,drop=4")));
    Start st(s);
    const auto f = s.on_frame(st.r.mem, kBoth);
    const uint32_t b = st.body();
    test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn");
    while (s.intro_next(st.r.mem, 0).fn != 0) {
    }
    s.set_in_egg(true);
    test::require(s.in_egg(), "in egg");
    put_xyz(st.r, b, 45.0f, 40.0f, 1.0f);  // the egg floats elsewhere
    for (int i = 0; i < 5; ++i) test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0, "egg: no fallback");
    test::require(s.fallbacks() == 0, "no fallback count");
    put_xyz(st.r, st.p2, 300.0f, 63.0f, 1.0f);  // P2 through a pipe
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0 && s.follows() == 0, "egg: no follow");
    test::require(getf(st.r, b + 0xA0) == 45.0f, "egg untouched");
    s.set_in_egg(false);
    test::require(s.on_frame(st.r.mem, kBoth).call_fn == 0 && s.follows() == 0, "out of the egg: P2 still, no stale jump");
    put_xyz(st.r, st.p2, 500.0f, 63.0f, 1.0f);
    const auto g = s.on_frame(st.r.mem, kBoth);
    test::require(g.call_fn == 0x02000300 && s.follows() == 1, "out of the egg: follow again");
}

// yoshi3p int: a level-start spawn settles `settle` frames (the START camera frames P1 + P2 only)
void test_int_settle_after_level_start() {
    test::require(sh::parse_spec(fresh_spec(",settle=300")).settle == 300 && sh::parse_spec(fresh_spec()).settle == 0,
                  "settle parse, default off");
    sh::Shadow s(sh::parse_spec(fresh_spec(",settle=5")));
    Start st(s);
    test::require(!s.settling(), "nothing before a spawn");
    const auto f = s.on_frame(st.r.mem, kBoth);
    const uint32_t b = st.body();
    test::require(f.spawn && s.after_spawn(st.r.mem, f.stage, b), "spawn");
    test::require(s.settling(), "settling from the level-start spawn");
    while (s.intro_next(st.r.mem, 0).fn != 0) {
    }
    for (int i = 0; i < 4; ++i) {
        s.on_frame(st.r.mem, kBoth);
        test::require(s.settling(), "still settling");
    }
    s.on_frame(st.r.mem, kBoth);
    test::require(!s.settling(), "settled after 5 frames");
    // off: never settling
    sh::Shadow t(sh::parse_spec(fresh_spec()));
    Start s2(t);
    const auto g = t.on_frame(s2.r.mem, kBoth);
    test::require(g.spawn && t.after_spawn(s2.r.mem, g.stage, s2.body()) && !t.settling(), "settle=0: off");
    // a new level clears it
    sh::Shadow u(sh::parse_spec(fresh_spec(",settle=100")));
    Start s3(u);
    const auto h = u.on_frame(s3.r.mem, kBoth);
    test::require(h.spawn && u.after_spawn(s3.r.mem, h.stage, s3.body()) && u.settling(), "settling (3)");
    s3.r.mem.write32(0x10000000, 0, 0);  // the level is gone
    u.on_frame(s3.r.mem, kBoth);
    test::require(!u.settling(), "a new level: not settling");
}

// yoshi3p-panelfix: player 1 confirmed on a KPAD controller and player 2 on the other: with gamepad=1 the
// shadow takes the GamePad (controller id 0), never without the word, never while player 1 is on the main pad.
void test_gamepad_fallback() {
    sh::Shadow off(sh::parse_spec(kSpec));
    off.gamepad_joined();
    test::require(off.pick_device(0b11, 2, 1) == 0, "no word: nothing free");
    sh::Shadow s(sh::parse_spec(std::string(kSpec) + ",gamepad=1"));
    test::require(s.spec().gamepad == 1, "parsed");
    // reviewfix 01-01: an idle GamePad is nobody's player 3
    test::require(s.pick_device(0b11, 2, 1) == 0 && !s.gamepad_pressed(), "both on KPAD, GamePad never pressed: none");
    s.gamepad_joined();  // the third panel confirmed on the GamePad
    test::require(s.pick_device(0b11, 2, 1) == sh::Shadow::kGamePad, "both on KPAD, GamePad joined: the GamePad");
    s.reset();
    test::require(s.gamepad_pressed(), "kept over a load");
    {   // review 2: the press latch only counts while P1 and P2 are on KPAD controllers
        Rig q;
        const uint32_t a = q.add(0, 0);  // player 1 on the GamePad (id 0)
        const uint32_t b = q.add(1, 2);
        sh::Shadow t(sh::parse_spec(std::string(kSpec) + ",gamepad=1"));
        t.gamepad_buttons(0x8000);
        t.on_frame(q.mem, kBoth);
        test::require(!t.gamepad_pressed(), "a press while P1 reads the GamePad is P1's");
        q.mem.write32(a + 0x574, 1, 0);  // P1 moves to KPAD 1 (no new GamePad read: last frame's buttons are used up)
        t.on_frame(q.mem, kBoth);
        test::require(!t.gamepad_pressed() && t.on_frame(q.mem, kBoth).device == 0, "P1 moved to a KPAD: no GamePad P3 from the old press");
        t.gamepad_buttons(0x8000);
        t.on_frame(q.mem, kBoth);
        test::require(t.gamepad_pressed(), "a press with P1 and P2 on KPAD: a third person");
        t.gamepad_buttons(0);
        t.on_frame(q.mem, kBoth);
        test::require(t.gamepad_pressed(), "remembered after the release");
        q.mem.write32(b + 0x574, 5, 0);  // P2 takes the main pad
        t.on_frame(q.mem, kBoth);
        test::require(!t.gamepad_pressed(), "P2 on the main pad: forgotten");
        q.mem.write32(b + 0x574, 2, 0);
        t.gamepad_buttons(0x8000);
        t.on_frame(q.mem, kBoth);
        test::require(t.gamepad_pressed(), "pressed again");
        {   // review 3: a missing or unreadable P1 / P2 is unknown, not "on the GamePad"
            sh::Shadow v(sh::parse_spec(std::string(kSpec) + ",gamepad=1"));
            v.gamepad_buttons(0x8000);
            v.on_frame(q.mem, kBoth);
            test::require(v.gamepad_pressed(), "armed");
            q.mem.write32(b + 0xC, 0, 0);  // P2 away (respawn): no source body
            v.on_frame(q.mem, kBoth);
            test::require(v.gamepad_pressed(), "P2 away: the press is kept");
            q.mem.write32(a + 0xC, 0, 0);  // nobody (level change)
            v.on_frame(q.mem, kBoth);
            test::require(v.gamepad_pressed(), "no bodies: the press is kept");
            q.mem.write32(a + 0xC, 1, 0);
            q.mem.write32(b + 0xC, 1, 0);
        }
        {   // with input= (the Yoshi spec) a body without its input object yet is unknown too
            sh::Shadow w(sh::parse_spec(std::string(kSpec) + kInputSpec + ",gamepad=1"));
            w.gamepad_joined();
            w.on_frame(q.mem, kBoth);  // +4E0 is 0 on both bodies
            test::require(w.gamepad_pressed(), "no input objects: the press is kept");
            q.mem.write32(a + 0x4E0, 0x30000000, 0);  // P1's input object unreadable (a guest fault)
            q.mem.write32(b + 0x4E0, 0x30000000, 0);
            w.on_frame(q.mem, kBoth);
            test::require(w.gamepad_pressed(), "unreadable controller ids: the press is kept");
            q.mem.write32(a + 0x4E0, 0, 0);
            q.mem.write32(b + 0x4E0, 0, 0);
        }
        q.mem.write32(a + 0x574, 0, 0);  // P1 back on the GamePad
        t.on_frame(q.mem, kBoth);
        test::require(!t.gamepad_pressed(), "P1 on the GamePad: forgotten");
        q.mem.write32(a + 0x574, 7, 0);  // an id that is no KPAD controller
        t.gamepad_buttons(0x8000);
        t.on_frame(q.mem, kBoth);
        test::require(!t.gamepad_pressed(), "P1 on no KPAD controller: no third person");
        q.mem.write32(a + 0x574, 1, 0);
        q.mem.write32(b + 0x574, 7, 0);
        t.gamepad_buttons(0x8000);
        t.on_frame(q.mem, kBoth);
        test::require(!t.gamepad_pressed(), "P2 on no KPAD controller: no third person");
        sh::Shadow u(sh::parse_spec(std::string(kSpec) + ",gamepad=1"));
        u.gamepad_buttons(0x8000);
        Rig empty;
        u.on_frame(empty.mem, kBoth);
        test::require(!u.gamepad_pressed(), "a press with no bodies (menus) does not count");
    }
    test::require(sh::Shadow::device_id(sh::Shadow::kGamePad) == 0 && sh::Shadow::device_id(2) == 2, "GamePad = id 0");
    test::require(s.pick_device(0b111, 2, 1) == 3, "a free KPAD controller comes first");
    test::require(s.pick_device(0b11, 1, 5) == 2, "player 1 on the main pad (5): the KPAD controller");
    test::require(s.pick_device(0b01, 1, 5) == 0, "player 1 on the main pad, nothing free: none");
    test::require(s.pick_device(0b11, 2, 0) == 1, "player 1 unknown (0): no GamePad guess");
    test::require(s.pick_device(0b01, 1, 0) == 0, "player 1 on the GamePad itself: none");
    test::require(s.pick_device(0b11, 5, 1) == 2, "player 2 on the main pad: the free KPAD");
    test::require(s.pick_device(0b01, 5, 1) == 0, "player 2 on the main pad, nothing free: not the GamePad either");
    test::require(s.pick_device(0b10001, 5, 1) == 0, "player 2 on the main pad (its bit set): not the GamePad");
    test::require(s.pick_device(0, 2, 1) == 0, "declined / nothing connected: not the GamePad");
    test::require(s.pick_device(0b01, 2, 1) == 0, "player 2's controller unplugged: not the GamePad");
    test::require(s.pick_device(0b10, 2, 1) == 0, "player 1's controller unplugged: not the GamePad");
    // the whole cycle: spawned body on controller id 0, kept there
    Rig r;
    r.add(0, 1);
    const uint32_t p2 = r.add(1, 2);
    sh::Shadow c(sh::parse_spec(std::string(kSpec) + ",gamepad=1"));
    for (int i = 0; i < 6; ++i) test::require(!c.on_frame(r.mem, kBoth).spawn, "idle GamePad: no spawn");
    c.gamepad_buttons(0x8000);
    test::require(!c.on_frame(r.mem, kBoth).spawn && !c.on_frame(r.mem, kBoth).spawn, "delay");
    const auto f = c.on_frame(r.mem, kBoth);
    test::require(f.spawn && f.device == sh::Shadow::kGamePad && f.bodies.source == p2, "spawn for the GamePad");
    const uint32_t body = r.add(1, 2);
    r.mem.write32(0x10001000 + 0xF4, 3, 0);
    test::require(c.after_spawn(r.mem, f.stage, body) && r.mem.read32(body + 0x574, 0) == 0, "controller id 0");
    r.mem.write32(body + 0x574, 2, 0);  // the game resets it
    const auto g = c.on_frame(r.mem, kBoth);
    test::require(g.bodies.shadow == body && g.bodies.source == p2, "the remembered body stays the shadow");
    test::require(r.mem.read32(body + 0x574, 0) == 0 && c.device_fixes() == 1, "back on the GamePad");
}

int main() {
    test_parse();
    test_enabled();
    test_version();
    test_scan();
    test_scan_bounded();
    test_spawn_cycle();
    test_waits_reset();
    test_count_guard();
    test_savestate_adopt();
    test_after_spawn_count_floor();
    test_partner();
    test_pick_device();
    test_gamepad_fallback();
    test_input_first_on_a_channel();
    test_partner_at_spawn();
    test_join_parse();
    test_join_cycle();
    test_join_failed();
    test_activate_once();
    test_start_delay();
    test_place_then_activate_then_leash();
    test_leash_hold();
    test_review_cases();
    test_respawned_p2_adoption();
    test_device_follows_source();
    test_input_parse();
    test_input_three_devices();
    test_input_source_on_other_channel();
    test_input_hot_plug();
    test_input_null_object();
    test_input_adopt_after_load();
    test_colour_parse();
    test_colours();
    test_colour_backoff();
    test_colour_shadow_only();
    test_colour_before_place();
    test_input_adopt_by_byte();
    test_colour_count_survives_reset();
    test_intro_parse();
    test_fresh_start_spawns_at_once_and_runs_steps();
    test_fresh_side_zero_and_no_p1_offset();
    test_join_is_not_a_level_start();
    test_fresh_without_steps();
    test_fresh_window();
    test_first_frame_primes_only();
    test_fresh_expires_without_controller();
    test_fresh_keeps_a_surviving_shadow();
    test_intro_virtual_zero_is_a_fault();
    test_fall_fallback();
    test_follow();
    test_follow_without_start_offset();
    test_follow_skips_source_respawn();
    test_laneC_counters_survive_reset();
    test_leash_beside_player1();
    test_follow_gap();
    test_lock_sync_and_mirror();
    test_lock_new_source_copied();
    test_review_fixes();
    test_int_gap_leash_waits_for_bubble();
    test_int_bubble_may_call();
    test_int_egg_blocks_fall_and_follow();
    test_int_settle_after_level_start();
    std::puts("shadow_player_test: ok");
    return 0;
}
