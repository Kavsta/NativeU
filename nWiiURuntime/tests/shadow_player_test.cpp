// yoshi3p: shadow player (runtime/shadow_player.h) on a synthetic guest heap.
#include "runtime/shadow_player.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace {
namespace sh = nwii::runtime::shadow;
using nwii::runtime::GuestMemory;

constexpr const char* kSpec =
    "stage=10000000,count=F4,objmgr=10000004,list=90,number=56C,device=574,spawn=02000000,"
    "expect=915E00F4,expect_at=80,source=1,channel=1,delay=3";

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

void test_pick_device() {
    sh::Shadow s(sh::parse_spec(kSpec));  // channel 1 = controller id 2
    test::require(s.pick_device(0b11, 1) == 2, "the spec channel");
    test::require(s.pick_device(0b11, 2) == 1, "P2 confirmed on channel 1: the shadow takes channel 0");
    test::require(s.pick_device(0b01, 1) == 0 && s.pick_device(0, 1) == 0, "nothing free = 0");
    test::require(s.pick_device(0b1101, 1) == 3, "the lowest other connected channel");
    test::require(s.pick_device(0b10, 5) == 2, "P2 on the GamePad (5)");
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
} // namespace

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
    test_partner_at_spawn();
    test_device_follows_source();
    std::puts("shadow_player_test: ok");
    return 0;
}
