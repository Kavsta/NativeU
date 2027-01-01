// yoshi3p-laneA: bump hearts off (runtime/bump_hearts.h) on a synthetic guest heap.
#include "runtime/bump_hearts.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace {
namespace bh = nwii::runtime::bhearts;
using nwii::runtime::GuestMemory;
using test::require;

bool throws(const char* text) {
    try {
        bh::parse_spec(text);
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

void test_parse() {
    const bh::Spec y = bh::parse_spec("ctrl=4D8,counter=5D0,max=4B0,thr=102ED6A4+102ED6A8");
    require(y.ctrl == 0x4D8 && y.counter == 0x5D0 && y.max == 0x4B0, "the Yoshi spec");
    require(y.thresholds.size() == 2 && y.thresholds[0] == 0x102ED6A4 && y.thresholds[1] == 0x102ED6A8, "two thresholds");
    const bh::Spec s = bh::parse_spec("ctrl=100,,counter=20,max=10,thr=30");
    require(s.ctrl == 0x100 && s.counter == 0x20 && s.max == 0x10, "hex keys");
    require(s.thresholds.size() == 1 && s.thresholds[0] == 0x30, "one threshold");
    require(bh::parse_spec("thr=1+2,thr=3,ctrl=1,counter=1,max=1").thresholds.size() == 1, "a later thr replaces");
    require(throws(""), "no spec: nothing assumed");
    require(throws("ctrl=4D8,counter=5D0"), "max missing");
    require(throws("ctrl=4D8,max=4B0"), "counter missing");
    require(throws("counter=5D0,max=4B0"), "ctrl missing");
    require(throws("ctrl=1,counter=1,max=1,thr=1+"), "empty threshold");
    require(throws("ctrl=1,counter=1,max=1,thr=1+zz"), "bad threshold");
    require(throws("ctrl,counter=1,max=1"), "no '='");
    require(throws("ctrl=zz,counter=1,max=1"), "bad hex");
    require(throws("ctrl=,counter=1,max=1"), "empty value");
    require(throws("ctrl=12x,counter=1,max=1"), "trailing junk");
    require(throws("life=4D8,ctrl=1,counter=1,max=1"), "unknown key");
    require(throws("ctrl=1,counter=100000001,max=1"), "over 32 bits");
}

void test_suppress() {
    require(!bh::suppress_in(nullptr), "unset = stock");
    require(bh::suppress_in("off") && bh::suppress_in("0") && bh::suppress_in("no") && bh::suppress_in("false"), "off words");
    require(!bh::suppress_in("on") && !bh::suppress_in("1") && !bh::suppress_in(""), "on words");
}

void test_clear() {
    GuestMemory mem;
    mem.map(0x10000000, 0x10000, {true, true, false});
    const bh::Spec sp = bh::parse_spec("ctrl=4D8,counter=5D0,max=4B0");
    // three bodies with display objects; counters 7, 0, 0x4B0
    const uint32_t b[3] = {0x10000000, 0x10001000, 0x10002000};
    const uint32_t c[3] = {0x10004000, 0x10005000, 0x10006000};
    for (int i = 0; i < 3; ++i) mem.write32(b[i] + sp.ctrl, c[i], 0);
    mem.write32(c[0] + sp.counter, 7, 0);
    mem.write32(c[1] + sp.counter, 0, 0);
    mem.write32(c[2] + sp.counter, 0x4B0, 0);
    mem.write32(c[0] + sp.counter - 4, 0x11111111, 0);  // neighbours untouched
    mem.write32(c[0] + sp.counter + 4, 0x22222222, 0);
    bh::Result r = bh::clear_idle(mem, b, sp);
    require(r.cleared == 2 && r.odd == 0, "two counters cleared (one was 0)");
    require(mem.read32(c[0] + sp.counter, 0) == 0 && mem.read32(c[2] + sp.counter, 0) == 0, "counters are 0");
    require(mem.read32(c[0] + sp.counter - 4, 0) == 0x11111111 && mem.read32(c[0] + sp.counter + 4, 0) == 0x22222222,
            "only the counter word is written");
    // a value above max is not a counter: left alone
    mem.write32(c[1] + sp.counter, 0x4B1, 0);
    r = bh::clear_idle(mem, b, sp);
    require(r.cleared == 0 && r.odd == 1 && mem.read32(c[1] + sp.counter, 0) == 0x4B1, "odd value left alone");
    // missing body, null display pointer, unmapped display: skipped, no throw. Page 0 reads here, so a body of 0 or a
    // null display pointer would be followed if they were not checked.
    mem.map(0x00000000, 0x1000, {true, true, false});
    mem.write32(sp.ctrl, 0x10004000, 0);     // "body 0" -> c[0]
    mem.write32(c[0] + sp.counter, 3, 0);
    mem.write32(sp.counter, 4, 0);           // "display 0" + counter
    const uint32_t some[3] = {0, 0x10003000, 0x10007000};
    mem.write32(0x10003000 + sp.ctrl, 0, 0);
    mem.write32(0x10007000 + sp.ctrl, 0x20000000, 0);  // unmapped
    r = bh::clear_idle(mem, some, sp);
    require(r.cleared == 0 && r.odd == 0, "missing / null / unmapped skipped");
    require(mem.read32(c[0] + sp.counter, 0) == 3 && mem.read32(sp.counter, 0) == 4, "nothing followed through 0");
    // a read-only display: the write faults, nothing counted, no throw
    std::vector<uint8_t> page(0x1000, 0);
    page[sp.counter + 3] = 7;  // big-endian counter 7 at display + counter
    mem.map(0x10010000, 0x1000, {true, false, false}, page);
    require(mem.read32(0x10010000 + sp.counter, 0) == 7, "read-only counter set up");
    const uint32_t ro[3] = {0x1000A000, 0, 0};
    mem.write32(0x1000A000 + sp.ctrl, 0x10010000, 0);
    bool threw = false;
    try {
        r = bh::clear_idle(mem, ro, sp);
    } catch (...) {
        threw = true;
    }
    require(!threw && r.cleared == 0 && mem.read32(0x10010000 + sp.counter, 0) == 7, "a write fault is swallowed and not counted");
    // thresholds text
    mem.write32(0x1000B000, 300, 0);
    const bh::Spec t = bh::parse_spec("ctrl=1,counter=1,max=1,thr=1000B000+20000000");
    require(bh::thresholds_text(mem, t) == "1000B000=300 20000000=?", "thresholds logged, unreadable as ?");
    mem.write32(0x1000B004, 2, 0);
    const bh::Spec t2 = bh::parse_spec("ctrl=1,counter=1,max=1,thr=1000B000+1000B004");
    require(bh::thresholds_text(mem, t2) == "1000B000=300 1000B004=2", "two readable thresholds");
    // a custom layout
    const bh::Spec other = bh::parse_spec("ctrl=10,counter=8,max=5");
    const uint32_t one[3] = {0x10008000, 0, 0};
    mem.write32(0x10008000 + 0x10, 0x10009000, 0);
    mem.write32(0x10009000 + 0x8, 5, 0);
    r = bh::clear_idle(mem, one, other);
    require(r.cleared == 1 && mem.read32(0x10009008, 0) == 0, "spec offsets used; max is inclusive");
}
}  // namespace

int main() {
    test_parse();
    test_suppress();
    test_clear();
    std::printf("bump_hearts_test: ok\n");
    return 0;
}
