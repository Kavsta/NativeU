// nxpmlist step 0 NWIIU_NX_LIST_DATA=profile (runtime/gx2_list_data.h): counters + 1-in-64 sampled timing of the
// display-list record / replay path, no behaviour change. Proven here on synthetic GX2 command streams:
//   - the word: profile only; verify / 1 (step 1, not built) and junk stay off with a notice;
//   - counts are exact: commands recorded / replayed by kind, record and payload bytes, write-back bytes split by
//     payload kind (index / uniform / texture / other);
//   - sampling: about 1 in 64 commands is timed; the line scales sampled times by all / sampled;
//   - no behaviour change: random record / replay schedules give the same uniform state, event stream and replay
//     block bytes with the word off and on; off leaves every counter at 0;
//   - the report line carries the reach estimate (record + context + uniform/other write-back + promotion).
#undef NDEBUG
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/gx2_list_data.h"
#include "runtime/gx2_runtime.h"
#include "test_support.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace nwii::runtime {
struct Gx2RuntimeTestAccess {
    static std::vector<uint8_t> payload(Gx2Runtime& gx2, uint32_t list) {
        const auto it = gx2.recorded_display_lists_.find(list);
        if (it == gx2.recorded_display_lists_.end()) return {};
        std::vector<uint8_t> bytes(it->second.replay_capacity);
        if (!bytes.empty()) gx2.memory_.read_bytes(it->second.replay_address, bytes, 0);
        return bytes;
    }
    static void report(Gx2Runtime& gx2) { gx2.listdata_report(); }
};
}  // namespace nwii::runtime

namespace {
using namespace nwii::runtime;
namespace ld = nwii::runtime::listdata;
using Access = Gx2RuntimeTestAccess;
constexpr uint32_t kReturn = 0x02000000, kData = 0x10000000;
constexpr uint32_t kListA = 0x30000000, kListB = kListA + 0x1000;
enum : uint32_t { Begin, End, Call, DrawEx, UniformReg, PixelUniformReg, DrawIndexed, Viewport };
constexpr std::array<const char*, 8> kNames{"GX2BeginDisplayListEx", "GX2EndDisplayList", "GX2CallDisplayList",
                                            "GX2DrawEx", "GX2SetVertexUniformReg", "GX2SetPixelUniformReg",
                                            "GX2DrawIndexedEx", "GX2SetViewportReg"};

struct Fixture {
    ExecutionImage image;
    std::unique_ptr<CafeRuntime> runtime;
    std::unique_ptr<Executor> executor;
    std::vector<int> events;

    Fixture() {
        const std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
        image.memory.map(kReturn, 4, {true, false, true}, branch);
        image.memory.map(kData, 0x4000, {true, true, false});
        image.memory.map(kListA, 0x2000, {true, true, false});
        for (uint32_t i = 0; i < kNames.size(); ++i)
            image.imports.emplace(0xC0000000 + i * 4, ImportTarget{"gx2", kNames[i]});
        runtime = std::make_unique<CafeRuntime>(image);
        executor = std::make_unique<Executor>(image);
        runtime->register_imports(*executor);
        runtime->gx2().attach_event_callback(this, [](void* context, Gx2Event event, const Gx2State&) {
            static_cast<Fixture*>(context)->events.push_back(static_cast<int>(event));
        });
    }
    Gx2Runtime& gx2() { return runtime->gx2(); }
    uint32_t issue(uint32_t id, std::initializer_list<uint32_t> args) {
        CPUContext cpu;
        cpu.pc = 0xC0000000 + id * 4;
        cpu.lr = kReturn;
        uint32_t i = 3;
        for (auto a : args) cpu.gpr[i++] = a;
        executor->run(cpu, 1);
        test::require(cpu.pc == kReturn, "fixture command returns");
        return cpu.gpr[3];
    }
    void fill(uint32_t address, uint32_t bytes, uint32_t seed) {
        for (uint32_t i = 0; i < bytes; i += 4) image.memory.write32(address + i, seed + i, 0);
    }
    // 4 vertex uniform regs (16 B), a draw, 8 pixel uniform regs (32 B), an indexed draw (6 u16 = 12 B),
    // a viewport (48 B, "other"), a draw: 6 commands, 3 draws, 108 payload bytes.
    uint32_t record(uint32_t list, uint32_t seed) {
        fill(kData + 0x400, 0x40, seed);
        fill(kData + 0x800, 0x80, seed ^ 0x5555);
        fill(kData + 0xC00, 0x10, 0x00010002);
        fill(kData + 0xD00, 0x30, 0x3F800000);
        issue(Begin, {list, 0x800});
        issue(UniformReg, {0, 4, kData + 0x400});
        issue(DrawEx, {4, 3, 0, 1});
        issue(PixelUniformReg, {0, 8, kData + 0x800});
        issue(DrawIndexed, {4, 6, 0, kData + 0xC00, 0, 1});
        issue(Viewport, {kData + 0xD00});
        issue(DrawEx, {4, 3, 0, 1});
        return issue(End, {list});
    }
};

ld::Snapshot snap() { return ld::snapshot(ld::stats(), 0); }

void test_word() {
    const char* notice = nullptr;
    test::require(ld::parse(nullptr, &notice) == ld::kOff && notice == nullptr, "unset: off");
    test::require(ld::parse("", &notice) == ld::kOff && notice == nullptr, "empty: off");
    test::require(ld::parse("0", &notice) == ld::kOff && notice == nullptr, "0: off");
    test::require(ld::parse("profile", &notice) == ld::kProfile && notice == nullptr, "profile");
    for (const char* v : {"1", "verify", "yes", "profile2"}) {
        test::require(ld::parse(v, &notice) == ld::kOff && notice != nullptr && std::strcmp(notice, v) == 0,
                      std::string("not built / not understood: off with notice: ") + v);
    }
}

// Exact counts for one recording and N replays.
void test_counts() {
    ld::set_mode_for_test(ld::kProfile);
    Fixture f;
    const ld::Snapshot a = snap();
    const uint32_t size = f.record(kListA, 0x11110000);
    const ld::Snapshot r = snap();
    test::require(r.rec[ld::kUniform] - a.rec[ld::kUniform] == 2, "2 uniform commands recorded");
    test::require(r.rec[ld::kDraw] - a.rec[ld::kDraw] == 3, "3 draws recorded");
    test::require(r.rec[ld::kOther] - a.rec[ld::kOther] == 1, "viewport recorded as other");
    test::require(r.rec[ld::kSetter] - a.rec[ld::kSetter] == 0, "no typed setter in this list");
    test::require(r.pay_bytes - a.pay_bytes == 16 + 32 + 12 + 48, "payload bytes copied at record");
    test::require(r.rec_bytes - a.rec_bytes >= 6 * 100, "record bytes = 6 command records (>= 100 B each)");
    constexpr uint32_t kReplays = 128;
    for (uint32_t i = 0; i < kReplays; ++i) f.issue(Call, {kListA, size});
    const ld::Snapshot p = snap();
    test::require(p.rp[ld::kUniform] - r.rp[ld::kUniform] == 2 * kReplays, "uniform commands replayed");
    test::require(p.rp[ld::kDraw] - r.rp[ld::kDraw] == 3 * kReplays, "draws replayed");
    test::require(p.rp[ld::kOther] - r.rp[ld::kOther] == kReplays, "other replayed");
    test::require(p.wb_bytes[ld::kWbUniform] - r.wb_bytes[ld::kWbUniform] == 48ull * kReplays, "uniform write-back");
    test::require(p.wb_bytes[ld::kWbIndex] - r.wb_bytes[ld::kWbIndex] == 12ull * kReplays, "index write-back");
    test::require(p.wb_bytes[ld::kWbOther] - r.wb_bytes[ld::kWbOther] == 48ull * kReplays, "other write-back");
    test::require(p.wb_bytes[ld::kWbTexture] - r.wb_bytes[ld::kWbTexture] == 0, "no texture payload");
    const uint64_t sampled = p.rp_sampled - r.rp_sampled;
    test::require(sampled >= 6 * kReplays / ld::kSampleEvery - 1 && sampled <= 6 * kReplays / ld::kSampleEvery + 1,
                  "about 1 in 64 replayed commands timed");
    test::require(p.rec_sampled - a.rec_sampled <= 1, "record sampling: at most 1 of 6");
    Access::report(f.gx2());
    ld::set_mode_for_test(ld::kOff);
}

// Off: no counter moves.
void test_off_silent() {
    ld::set_mode_for_test(ld::kOff);
    Fixture f;
    const ld::Snapshot a = snap();
    const uint32_t size = f.record(kListA, 0x22220000);
    for (int i = 0; i < 100; ++i) f.issue(Call, {kListA, size});
    const ld::Snapshot b = snap();
    test::require(std::memcmp(&a, &b, sizeof a) == 0, "off: counters unchanged");
}

// Same behaviour with the word on and off over random schedules.
void test_equivalence() {
    std::mt19937 rng(1234);
    for (int round = 0; round < 20; ++round) {
        const uint32_t seed = rng();
        std::vector<int> ops(160);
        for (auto& o : ops) o = static_cast<int>(rng() % 5);
        struct Out {
            std::vector<int> events;
            std::vector<uint32_t> regs;
            std::vector<uint8_t> a, b;
        } out[2];
        for (int m = 0; m < 2; ++m) {
            ld::set_mode_for_test(m == 0 ? ld::kOff : ld::kProfile);
            Fixture f;
            uint32_t sa = f.record(kListA, seed), sb = f.record(kListB, seed ^ 0xABCD);
            for (size_t i = 0; i < ops.size(); ++i) {
                switch (ops[i]) {
                case 0: f.issue(Call, {kListA, sa}); break;
                case 1: f.issue(Call, {kListB, sb}); break;
                case 2: sa = f.record(kListA, seed + static_cast<uint32_t>(i)); break;
                case 3: sb = f.record(kListB, seed - static_cast<uint32_t>(i)); break;
                default: f.issue(Call, {kListA, sa}); f.issue(Call, {kListB, sb}); break;
                }
                out[m].regs.push_back(f.gx2().state().uniforms.vertex()[0]);
                out[m].regs.push_back(f.gx2().state().uniforms.pixel()[3]);
            }
            out[m].events = f.events;
            out[m].a = Access::payload(f.gx2(), kListA);
            out[m].b = Access::payload(f.gx2(), kListB);
        }
        test::require(out[0].events == out[1].events, "same event stream off / profile");
        test::require(out[0].regs == out[1].regs, "same uniform registers after every step");
        test::require(out[0].a == out[1].a && out[0].b == out[1].b, "same replay block bytes");
    }
    ld::set_mode_for_test(ld::kOff);
}

void test_line() {
    ld::Snapshot a, b;
    b.rec[ld::kUniform] = 600;   // 2 frames
    b.rp[ld::kDraw] = 640;
    b.rec_sampled = 6, b.rec_ns = 6000;          // 1 us each sampled, 600 records -> 600 us -> 0.3 ms/f
    b.rp_sampled = 10, b.ctx_ns = 2000, b.wb_ns = 4000, b.body_ns = 10000;  // scale 64
    b.wb_bytes[ld::kWbIndex] = 3000, b.wb_bytes[ld::kWbUniform] = 1000;      // reach share 25 %
    b.promo_ns = 2000000;  // 1 ms/f
    const std::string s = ld::line(300, a, b, 2.0);
    std::fputs(s.c_str(), stdout);
    test::require(s.find("rec=0.300") != std::string::npos, "record ms scaled by all / sampled");
    test::require(s.find("ctx=0.064") != std::string::npos && s.find("wb=0.128") != std::string::npos &&
                      s.find("body=0.320") != std::string::npos,
                  "replay parts scaled by 64");
    test::require(s.find("promo=1.000") != std::string::npos, "promotion unscaled");
    // reach = 0.300 + 0.064 + 0.128 * 0.25 + 1.000 = 1.396
    test::require(s.find("reach_ms/f=1.396") != std::string::npos, "reach = rec + ctx + reachable wb + promo");
}

}  // namespace

int main() {
    test_word();
    test_line();
    test_counts();
    test_off_silent();
    test_equivalence();
    std::printf("gx2_list_data_test: ok\n");
    return 0;
}
