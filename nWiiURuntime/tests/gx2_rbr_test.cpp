// nxrbr0: the state regions (runtime/gx2_state_regions.h) and the NWIIU_NX_DL_XFER / DRAW_PACKET profile
// counters, on a synthetic GX2 command stream.
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/gx2_runtime.h"
#include "runtime/gx2_state_regions.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <initializer_list>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime {
struct Gx2RuntimeTestAccess {
    static RbrProfile* rbr(Gx2Runtime& gx2) { return gx2.rbr_.get(); }
    static const Gx2State& state(Gx2Runtime& gx2) { return gx2.state_; }
};
}

namespace {
using namespace nwii::runtime;

struct Names {
    std::vector<std::string> names;
    bool loading() const { return false; }
    uint32_t version() const { return 4; }  // nxssflags: state_io asks for the format version
    template <class... T>
    void fields_named(const char* list, T&...) {
        std::string word;
        for (const char* p = list;; ++p) {
            if (*p == ',' || *p == '\0') {
                names.push_back(word);
                word.clear();
                if (*p == '\0') return;
            } else if (*p != ' ' && *p != '\n') {
                word += *p;
            }
        }
    }
};

template <class T>
void flip(T& v) { reinterpret_cast<uint8_t*>(&v)[0] ^= 1; }  // first byte of the member = a real field
void flip(Gx2TextureBindings& v) {
    Gx2DescriptorCopy d;
    d.address = 0x1000;
    d.size = 4;
    v.set(3, d);
}

void regions() {
    Gx2State state;
    Names walk;
    state.state_io(walk);
    std::set<std::string> listed;
    size_t n = 0;
#define NWII_NAME(name) listed.insert(#name), ++n;
    NWII_GX2_STATE_W(NWII_NAME)
    NWII_GX2_STATE_W_DRAW(NWII_NAME)
    NWII_GX2_STATE_P(NWII_NAME)
    NWII_GX2_STATE_V(NWII_NAME)
#undef NWII_NAME
    test::require(listed.size() == n, "no member is in two regions");
    std::set<std::string> walked(walk.names.begin(), walk.names.end());
    walked.insert("special_flags");  // not in state_io (derived from the special state calls)
    walked.insert("vertex_sampler_addresses");  // not in state_io (NWIIU_VS_SAMPLER: rebound by the game)
    walked.insert("geometry_shader_address");   // not in state_io (NWIIU_GS_EMU: rebound by the game)
    walked.insert("geometry_pm4");
    walked.insert("geometry_uniform_blocks");
    test::require(walked == listed, "every Gx2State member is in W, P or V");

    std::vector<uint8_t> scratch;
    const auto base = stateregions::state_key(state, scratch);
#define NWII_W(name)                                                                     \
    {                                                                                    \
        Gx2State other = state;                                                          \
        flip(other.name);                                                                \
        test::require(!stateregions::state_key(other, scratch).same_bind(base), "W " #name); \
    }
    NWII_GX2_STATE_W(NWII_W)
#undef NWII_W
    {
        Gx2State other = state;
        other.last_draw.count = 7;
        const auto key = stateregions::state_key(other, scratch);
        test::require(key.same_bind(base) && key.draw != base.draw, "last_draw is hashed apart");
    }
    {
        Gx2State other = state;
        ++other.draw_count, ++other.swap_count, ++other.flush_count, ++other.invalidate_seq;
        other.stream_out.draw_vertices = 3;
        other.last_invalidate.mode = 1;
        test::require(stateregions::state_key(other, scratch) == base, "V members are not hashed");
    }
}

enum : uint32_t { Begin, End, Call, PixelTexture, DrawEx, UniformReg, ClearColor, Restart };
constexpr std::array<const char*, 8> kNames{"GX2BeginDisplayListEx", "GX2EndDisplayList", "GX2CallDisplayList",
    "GX2SetPixelTexture", "GX2DrawEx", "GX2SetVertexUniformReg", "GX2ClearColor", "GX2SetPrimitiveRestartIndex"};
constexpr uint32_t kReturn = 0x02000000, kData = 0x10000000, kList = 0x30000000;

struct Fixture {
    ExecutionImage image;
    std::unique_ptr<CafeRuntime> runtime;
    std::unique_ptr<Executor> executor;
    uint64_t draws{};
    Fixture() {
        const std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
        image.memory.map(kReturn, 4, {true, false, true}, branch);
        image.memory.map(kData, 0x2000, {true, true, false});
        image.memory.map(kList, 0x8000, {true, true, false});
        for (uint32_t i = 0; i < kNames.size(); ++i)
            image.imports.emplace(0xC0000000 + i * 4, ImportTarget{"gx2", kNames[i]});
        runtime = std::make_unique<CafeRuntime>(image);
        executor = std::make_unique<Executor>(image);
        runtime->register_imports(*executor);
        runtime->gx2().attach_event_callback(this, [](void* context, Gx2Event event, const Gx2State&) {
            static_cast<Fixture*>(context)->draws += event == Gx2Event::draw;
        });
    }
    void issue(uint32_t id, std::initializer_list<uint32_t> args) {
        CPUContext cpu;
        cpu.pc = 0xC0000000 + id * 4;
        cpu.lr = kReturn;
        uint32_t i = 3;
        for (auto a : args) cpu.gpr[i++] = a;
        executor->run(cpu, 1);
        test::require(cpu.pc == kReturn, "fixture command returns");
    }
    RbrProfile& rbr() { return *Gx2RuntimeTestAccess::rbr(runtime->gx2()); }
    void record(uint32_t list, std::initializer_list<uint32_t> body) {
        issue(Begin, {list, 0x1000, 0});
        for (const uint32_t id : body) {
            if (id == UniformReg) issue(UniformReg, {0, 4, kData + 0x400});
            else if (id == DrawEx) issue(DrawEx, {4, 3, 0, 1});
            else if (id == Call) issue(Call, {kList, 64});
            else if (id == ClearColor) issue(ClearColor, {kData});
            else issue(id, {kData, 0});
        }
        issue(End, {list});
    }
    void call(uint32_t list) { issue(Call, {list, 0x1000}); }
};

void profile_counters() {
    Fixture f;
    auto& rbr = f.rbr();
    f.record(kList, {UniformReg, DrawEx, UniformReg, DrawEx});
    f.call(kList);  // first: no memo block yet
    test::require(rbr.x.lists == 1 && rbr.x.elig == 1 && rbr.x.miss_block == 1, "first call: miss block");
    test::require(rbr.p.draws == 2 && rbr.p.site == 2 && rbr.p.hit == 0, "first call: sites new");
    f.call(kList);
    // the first replay started with no last draw: only last_draw differs from now
    test::require(rbr.x.miss_hash == 1 && rbr.x.hit_bind == 1, "second call: last_draw moved");
    f.call(kList);
    test::require(rbr.x.hit == 1 && rbr.x.draws_in_hit == 2 && rbr.x.cmds_in_hit == 4, "third call: hit");
    test::require(rbr.p.hit == 4 && rbr.p.stable == 4, "same sites, same state");
    f.issue(UniformReg, {8, 4, kData});  // the caller's matrices: P, still a hit
    f.call(kList);
    test::require(rbr.x.hit == 2, "uniform registers are not part of the state");
    f.issue(PixelTexture, {kData + 0x100, 2});  // the caller binds: must miss
    f.call(kList);
    test::require(rbr.x.hit == 2 && rbr.x.miss_hash == 2 && rbr.x.hit_bind == 1, "bind state miss");
    test::require(rbr.p.hit == 6, "the packets miss too");
    const uint64_t site = rbr.p.site;
    f.issue(DrawEx, {4, 3, 0, 1});
    test::require(rbr.p.site == site && rbr.p.draws == rbr.p.site + 1, "an immediate draw has no site");
    // re-recorded: a new identity, nothing remembered
    const uint64_t pkt_hits = rbr.p.hit, hits = rbr.x.hit;
    f.record(kList, {UniformReg, DrawEx, UniformReg, DrawEx});
    f.call(kList);
    test::require(rbr.p.hit == pkt_hits && rbr.x.hit == hits, "a new recording never hits");
    // ineligible lists: a clear, a nested call
    const uint64_t inelig = rbr.x.miss_inelig;
    f.record(kList + 0x1000, {ClearColor, DrawEx});
    f.record(kList + 0x2000, {Call});
    f.call(kList + 0x1000);
    f.call(kList + 0x1000);
    test::require(rbr.x.miss_inelig == inelig + 2, "a list with a clear is not eligible");
    f.call(kList + 0x2000);
    test::require(rbr.x.miss_inelig == inelig + 3, "a list with a nested call is not eligible");
    test::require(rbr.x.lists == rbr.x.elig + rbr.x.miss_inelig &&
                  rbr.x.elig == rbr.x.hit + rbr.x.miss_hash + rbr.x.miss_block + rbr.x.miss_barrier,
                  "counters add up");
    // nxhit0: a list without payload is compared too, and the report names the member that moved
    f.record(kList + 0x3000, {Restart});
    const uint64_t empty_hits = rbr.x.hit, block = rbr.x.miss_block;
    for (int i = 0; i < 3; ++i) f.call(kList + 0x3000);
    test::require(rbr.x.miss_block == block + 1 && rbr.x.hit > empty_hits, "a payload-less list can hit");
    rbr.moved.clear();
    f.issue(PixelTexture, {kData + 0x200, 2});
    f.call(kList + 0x3000);
    test::require(std::count_if(rbr.moved.begin(), rbr.moved.end(), [](uint64_t n) { return n != 0; }) > 0, "moved");
    for (size_t i = 0; i < rbr.moved.size(); ++i)
        test::require(rbr.moved[i] == 0 || std::string_view(stateregions::w_names[i]).starts_with("pixel_"),
                      "only the texture members moved");
    const std::string text = rbr.report(300, 300);
    test::require(text.find("xfer-prof:") != std::string::npos && text.find("pkt-prof:") != std::string::npos,
                  "report lines");
    test::require(rbr.x.lists == 0 && rbr.p.draws == 0, "report resets");
    test::require(text.find("xfer-prof-moved/f:") != std::string::npos, "moved line");
}

// The words change nothing but the counters.
void no_behaviour_change() {
    const auto run = [] {
        Fixture f;
        f.record(kList, {PixelTexture, UniformReg, DrawEx, DrawEx});
        for (int i = 0; i < 3; ++i) f.call(kList);
        Gx2State state = Gx2RuntimeTestAccess::state(f.runtime->gx2());
        return std::pair{state, f.draws};
    };
    const auto on = run();
    ::unsetenv("NWIIU_NX_DL_XFER");
    ::unsetenv("NWIIU_NX_DRAW_PACKET");
    const auto off = run();
    test::require(on.second == off.second && on.first == off.first, "same draws and guest state");
    Fixture f;
    test::require(Gx2RuntimeTestAccess::rbr(f.runtime->gx2()) == nullptr, "off: nothing allocated");
    ::setenv("NWIIU_NX_DL_XFER", "1", 1);
    Fixture g;
    test::require(Gx2RuntimeTestAccess::rbr(g.runtime->gx2()) == nullptr, "an unbuilt mode is off");
}
}

int main() {
    ::setenv("NWIIU_NX_DL_MEMO", "1", 1);
    ::setenv("NWIIU_NX_DL_XFER", "profile", 1);
    ::setenv("NWIIU_NX_DRAW_PACKET", "profile", 1);
    regions();
    profile_counters();
    no_behaviour_change();
    return 0;
}
