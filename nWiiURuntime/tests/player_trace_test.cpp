// yoshi3p-laneA: player trace (runtime/player_trace.h) on a synthetic guest heap.
#include "runtime/player_trace.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
namespace pt = nwii::runtime::ptrace;
using nwii::runtime::GuestMemory;
using test::require;

uint32_t fbits(float f) {
    uint32_t w;
    std::memcpy(&w, &f, sizeof w);
    return w;
}

bool throws(const char* text) {
    try {
        pt::parse_paths(text);
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

void test_parse() {
    const auto def = pt::parse_paths("");
    require(def.size() == 3, "default = x, y, z");
    require(def[0].offsets.size() == 1 && def[0].offsets[0] == 0xA0 && def[0].kind == 'f', "default x = A0 float");
    require(def[2].offsets[0] == 0xA8, "default z = A8");
    const auto p = pt::parse_paths(" 570 ,184>70:f,4E0>394:b,9AF:x");
    require(p.size() == 4, "four paths");
    require(p[0].offsets[0] == 0x570 && p[0].kind == 'x', "plain hex");
    require(p[1].offsets.size() == 2 && p[1].offsets[0] == 0x184 && p[1].offsets[1] == 0x70 && p[1].kind == 'f', "pointer path float");
    require(p[2].kind == 'b' && p[2].offsets[1] == 0x394, "byte path");
    require(p[3].offsets[0] == 0x9AF && p[3].kind == 'x', "an offset ending in F stays hex");
    require(throws("A0:q"), "bad kind");
    require(throws("zz"), "bad hex");
    require(throws("A0>"), "dangling '>'");
    require(throws(":f"), "no offset");
    require(throws("100000000"), "over 32 bits");
}

void test_read_and_format() {
    GuestMemory mem;
    mem.map(0x10000000, 0x10000, {true, true, false});
    mem.map(0x00000000, 0x1000, {true, true, false});  // a null pointer must not be followed even when page 0 reads
    mem.write32(0x70, 0x12345678, 0);
    const uint32_t p1 = 0x10001000, p3 = 0x10003000, obj = 0x10005000;
    mem.write32(p1 + 0xA0, fbits(1.5f), 0);
    mem.write32(p1 + 0x184, obj, 0);
    mem.write32(obj + 0x70, 0xDEADBEEF, 0);
    mem.write8(obj + 0x3, 0x2A, 0);
    mem.write32(p3 + 0xA0, fbits(-2.25f), 0);
    mem.write32(p3 + 0x184, 0, 0);  // null pointer on the way
    const auto paths = pt::parse_paths("A0:f,184>70,184>3:b");
    require(pt::read_path(mem, p1, paths[0]) == "1.50", "float field");
    require(pt::read_path(mem, p1, paths[1]) == "DEADBEEF", "followed pointer");
    require(pt::read_path(mem, p1, paths[2]) == "2A", "byte through pointer");
    require(pt::read_path(mem, p3, paths[1]) == "?", "null pointer = ?");
    require(pt::read_path(mem, 0x20000000, paths[0]) == "?", "unmapped = ?");
    const uint32_t bodies[3] = {p1, 0, p3};
    const std::string line = pt::format_bodies(mem, bodies, paths);
    require(line == "p1=1.50,DEADBEEF,2A p2=- p3=-2.25,?,?", "format: " + line);
}

void test_interval() {
    require(pt::interval_in(nullptr) == 0, "unset = off");
    require(pt::interval_in("0") == 0, "0 = off");
    require(pt::interval_in("-5") == 0, "negative = off");
    require(pt::interval_in("30") == 30, "30 frames");
}
}  // namespace

int main() {
    test_parse();
    test_read_and_format();
    test_interval();
    std::puts("player_trace_test: ok");
    return 0;
}
