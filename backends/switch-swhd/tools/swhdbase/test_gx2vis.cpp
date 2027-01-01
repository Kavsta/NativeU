// SPDX-License-Identifier: MPL-2.0
// (swhd-base gx2vis) Host test of the PM4 packet classification (gx2/yexp_pm4.h) and the GX2 stub exit table
// (gx2/yexp_gx2_counts.cpp). Synthetic words only. Built by test_gx2vis.sh.
#include "gx2/yexp_gx2_counts.h"
#include "gx2/yexp_pm4.h"

#include <cstdarg>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

static std::vector<std::string> g_lines;
// the stats line's registry: what gx2/yexp_gx2_counts.cpp registers
static std::vector<std::pair<std::string, const void*>>& registered() {
    static std::vector<std::pair<std::string, const void*>> v;
    return v;
}
namespace yexp {
void register_counter(const char* name, const void* counter) { registered().push_back({name, counter}); }
}
void log_msg(const char* fmt, ...) {
    char b[256];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    g_lines.push_back(b);
}

static int g_fail, g_checks;
#define CHECK(x) do { g_checks++; if (!(x)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

using namespace yexp_pm4;

static uint32_t type3(uint32_t opcode, uint32_t payload) { return 0xC0000000u | ((payload - 1) << 16) | (opcode << 8); }

static void test_pm4() {
    // filler: one word whatever its other bits say
    Packet p = classify(0x80000000u, 0, 1);
    CHECK(p.kind == kFiller && p.size == 1);
    CHECK(classify(0x80FF6900u, 3, 4).kind == kFiller);
    // every register opcode: its base, offset-only = empty, one value = registers
    const struct { uint32_t op, base; } regs[] = {{0x68, 0x2000}, {0x69, 0xA000}, {0x6A, 0xC000}, {0x6B, 0xF3E0},
                                                  {0x6C, 0xF880}, {0x6D, 0xE000}, {0x6E, 0xF000}, {0x6F, 0xF3FC}};
    for (const auto& r : regs) {
        p = classify(type3(r.op, 1), 0, 2);
        CHECK(p.kind == kEmpty && p.size == 2 && p.count == 1 && p.opcode == r.op && p.base == r.base);
        p = classify(type3(r.op, 2), 0, 3);
        CHECK(p.kind == kRegs && p.size == 3 && p.count == 2 && p.base == r.base);
    }
    CHECK(register_base(0x67) == 0 && register_base(0x70) == 0 && register_base(0x10) == 0);
    // GX2's own size-0 table packet (header count field 0), in the middle of a list
    p = classify(0xC0006900u, 5, 10);
    CHECK(p.kind == kEmpty && p.size == 2);
    // nop and unknown opcodes
    CHECK(classify(type3(0x10, 3), 0, 4).kind == kNop);
    CHECK(classify(type3(0x10, 1), 0, 2).kind == kNop);
    p = classify(type3(0x46, 2), 0, 3);
    CHECK(p.kind == kOther && p.size == 3 && p.opcode == 0x46);
    // type 0: raw when it fits, else bad; type 1: bad
    p = classify(0x00012345u, 0, 3);
    CHECK(p.kind == kRaw && p.size == 3 && p.count == 2);
    CHECK(classify(0x00012345u, 0, 2).kind == kBad);
    CHECK(classify(0x40000000u, 0, 8).kind == kBad);
    // exact fit at the end of the list, one word short, and an index past the list
    CHECK(classify(type3(0x69, 2), 7, 10).kind == kRegs);
    CHECK(classify(type3(0x69, 2), 8, 10).kind == kBad);
    CHECK(classify(type3(0x69, 1), 9, 10).kind == kBad);
    CHECK(classify(type3(0x69, 1), 10, 10).kind == kBad);
    CHECK(classify(0xFFFF6900u, 0, 10).kind == kBad);
}

static bool has(const std::string& s) {
    for (const auto& l : g_lines)
        if (l == s) return true;
    return false;
}

static void test_stubs() {
    yexp_gx2_stub_report();
    CHECK(g_lines.size() == 1 && g_lines[0] == "[gx2-stub-table] 0 GX2 stubs called (answered without their work)");
    g_lines.clear();
    yexp_gx2_stub(kYexpStubSetAAMode);
    for (int i = 0; i < 3; i++) yexp_gx2_stub(kYexpStubSetComputeShader);
    yexp_gx2_stub(kYexpStubSetAAModeMsaa);
    yexp_gx2_stub_report();
    CHECK(g_lines.size() == 4 && g_lines[0] == "[gx2-stub-table] 3 GX2 stubs called (answered without their work)");
    char want[128];
    snprintf(want, sizeof want, "[gx2-stub-table] %-40s %12llu", "GX2SetAAMode", 1ull);
    CHECK(has(want));
    snprintf(want, sizeof want, "[gx2-stub-table] %-40s %12llu", "GX2SetComputeShader", 3ull);
    CHECK(has(want));
    snprintf(want, sizeof want, "[gx2-stub-table] %-40s %12llu", "GX2SetAAMode(MSAA)", 1ull);
    CHECK(has(want));
    CHECK(g_yexp_gx2_stub_total.load() == 5);
    // every counter has a name, without spaces (the checker reads name then count)
    for (uint32_t i = 0; i < kYexpStubCount; i++) {
        const char* n = g_yexp_gx2_stub_names[i];
        CHECK(n && n[0] && std::string(n).find(' ') == std::string::npos);
    }
    CHECK(std::string(g_yexp_gx2_stub_names[kYexpStubGsRingBuffer]) == "GX2SetGeometryShader*RingBuffer");
    CHECK(std::string(g_yexp_gx2_stub_names[kYexpStubTessellation]) == "GX2SetTessellation*");
}

// (stubaudit) the state census rows: none until a draw was counted, then every row (zeros too) after the stub table
static void test_census() {
    g_lines.clear();
    g_yexp_state_census[1] = 7;  // sampler binds without draws: still no rows
    yexp_gx2_stub_report();
    for (const auto& l : g_lines) CHECK(l.find("[gx2-state-census]") == std::string::npos);
    g_lines.clear();
    g_yexp_state_census[0] = 10;
    g_yexp_state_census[3] = 2;
    yexp_gx2_stub_report();
    size_t first = g_lines.size();
    for (size_t i = 0; i < g_lines.size(); i++)
        if (g_lines[i].find("[gx2-state-census]") == 0) { first = i; break; }
    CHECK(first < g_lines.size() && g_lines[first] == "[gx2-state-census] 14 rows (draws / sampler_binds = denominators)");
    CHECK(g_lines.size() == first + 15);
    char want[128];
    snprintf(want, sizeof want, "[gx2-state-census] %-40s %12llu", "draws", 10ull);
    CHECK(has(want));
    snprintf(want, sizeof want, "[gx2-state-census] %-40s %12llu", "sampler_binds", 7ull);
    CHECK(has(want));
    snprintf(want, sizeof want, "[gx2-state-census] %-40s %12llu", "smp_border_register_set", 2ull);
    CHECK(has(want));
    snprintf(want, sizeof want, "[gx2-state-census] %-40s %12llu", "zclip_split", 0ull);
    CHECK(has(want));
    for (auto& v : g_yexp_state_census) v = 0;
}

static void test_registry() {
    int empty = 0, unhandled = 0;
    for (const auto& r : registered()) {
        if (r.first == "gx2_pm4_empty") empty += r.second == &g_yexp_gx2_pm4_empty;
        if (r.first == "gx2_pm4_unhandled") unhandled += r.second == &g_yexp_gx2_pm4_unhandled;
    }
    CHECK(empty == 1 && unhandled == 1);
}

static void test_skips() {
    struct Skips {
        uint64_t noFetchShader, shaderPending, shaderFailed, noTarget, scissorEmpty, streamFull, unsupported;
    } s{};
    const auto is = [&](const uint64_t& r, const std::atomic<uint64_t>& c) { return &yexp_gx2_skip_counter(s, r) == &c; };
    CHECK(is(s.noFetchShader, g_yexp_gx2_draws_skip_shader));
    CHECK(is(s.shaderPending, g_yexp_gx2_draws_skip_shader));
    CHECK(is(s.shaderFailed, g_yexp_gx2_draws_skip_shader));
    CHECK(is(s.unsupported, g_yexp_gx2_draws_skip_unsupported));
    CHECK(is(s.noTarget, g_yexp_gx2_draws_skip_benign));
    CHECK(is(s.scissorEmpty, g_yexp_gx2_draws_skip_benign));
    CHECK(is(s.streamFull, g_yexp_gx2_draws_skip_other));
    int benign = 0;
    for (const auto& r : registered())
        if (r.first == "gx2_skip_benign") benign += r.second == &g_yexp_gx2_draws_skip_benign;
    CHECK(benign == 1);
}

int main() {
    test_skips();
    test_registry();
    test_pm4();
    test_stubs();
    test_census();  // (stubaudit)
    printf("gx2vis: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
