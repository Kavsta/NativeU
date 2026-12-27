// nxdlxfer NWIIU_NX_DL_XFER=1|verify: the list transfer memo (runtime/gx2_list_xfer.h, nxslow "fableRBR" A v1).
// Proven here:
//   - layout / perturbation: every predicted field byte is in exactly one span, perturb() flips every predicted
//     bit (bools stay 0/1), last_draw and draw_count too;
//   - patch build / apply, pure, on random setter programs from random states: the patches reproduce the program
//     from any third entry state at every point; an entry-dependent program gets no memo (and with the check
//     disabled the patches are wrong: negative control);
//   - real handlers, random schedules (record / call / caller binds / caller uniforms and draws / guest memory
//     scrambled / re-record / guest copy / retire / arena pressure / renderer progress / save-state round trip)
//     in four runtimes (DL_MEMO=1 alone, + XFER=1, + XFER=verify, DL_MEMO=check + XFER=verify): the same event
//     stream (state digest at every event, so every queued draw saw the same state), the same final Gx2State,
//     replay blocks, block bytes and stack scratch after every step; verify counts 0 mismatches; a synthetic
//     entry-dependent setter (XOR) is refused by the build;
//   - negative controls, each caught: dependence check off with the XOR setter, a stale memo carried over a
//     re-record (no invalidation), a synthetic setter with a hidden guest-memory input.
#undef NDEBUG
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/gx2_list_xfer.h"
#include "runtime/gx2_runtime.h"
#include "runtime/gx2_state_regions.h"
#include "runtime/state_archive.h"
#include "test_support.h"

#include <array>
#include <chrono>
#include <functional>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace nwii::runtime {
struct Gx2RuntimeTestAccess {
    static Gx2State& state(Gx2Runtime& gx2) { return gx2.state_; }
    static std::vector<uint8_t> payload(Gx2Runtime& gx2, uint32_t list) {
        const auto it = gx2.recorded_display_lists_.find(list);
        if (it == gx2.recorded_display_lists_.end()) return {};
        std::vector<uint8_t> bytes(it->second.replay_capacity);
        if (!bytes.empty()) gx2.memory_.read_bytes(it->second.replay_address, bytes, 0);
        return bytes;
    }
    static uint32_t block(Gx2Runtime& gx2, uint32_t list) {
        const auto it = gx2.recorded_display_lists_.find(list);
        return it == gx2.recorded_display_lists_.end() ? 0 : it->second.replay_address;
    }
    static bool known(Gx2Runtime& gx2, uint32_t list) { return gx2.recorded_display_lists_.count(list) != 0; }
    static void set_swap(Gx2Runtime& gx2, uint32_t swap) { gx2.state_.swap_count = swap; }
    static uint32_t swap(Gx2Runtime& gx2) { return gx2.state_.swap_count; }
    static size_t pressure(Gx2Runtime& gx2) { return gx2.release_display_list_blocks_under_pressure(0); }
    static void retire(Gx2Runtime& gx2) {
        gx2.last_display_list_gc_swap_ = 0;
        gx2.retire_stale_display_lists();
    }
    using Stats = Gx2Runtime::XferStats;
    static const Stats& stats(Gx2Runtime& gx2) { return gx2.xfer_stats_; }
    static int mode(Gx2Runtime& gx2) { return gx2.xfer_mode_; }
    static std::shared_ptr<const listxfer::Memo> memo(Gx2Runtime& gx2, uint32_t list) {
        return gx2.recorded_display_lists_.at(list).xfer_memo;
    }
    // negative control: a re-record that forgot to drop the memo
    static void inject(Gx2Runtime& gx2, uint32_t list, std::shared_ptr<const listxfer::Memo> m) {
        auto& e = gx2.recorded_display_lists_.at(list);
        e.xfer_memo = std::move(m);
        e.xfer_ok = 1;
    }
    static void report(Gx2Runtime& gx2) { gx2.xfer_report(); }
    // nxcapdiet NWIIU_NX_DL_FASTLANE=profile
    static const dlfast::Profile& dlfast(Gx2Runtime& gx2) { return gx2.dlfast_; }
    static int dlfast_mode(Gx2Runtime& gx2) { return static_cast<int>(gx2.dlfast_mode_); }
    static void dlfast_sample_every_call(Gx2Runtime& gx2) { gx2.dlfast_sample_mask_ = 0; }
    static void dlfast_report(Gx2Runtime& gx2) { gx2.dlfast_report(); }
};
}  // namespace nwii::runtime

namespace {
using namespace nwii::runtime;
using Access = Gx2RuntimeTestAccess;
namespace lx = listxfer;

// ---------------------------------------------------------------- pure part

std::vector<uint8_t> random_image(std::mt19937& rng) {
    std::vector<uint8_t> img(lx::layout().bytes);
    for (auto& b : img) b = static_cast<uint8_t>(rng());
    for (const uint32_t at : lx::layout().bools) img[at] &= 1;
    return img;
}

void test_layout() {
    const auto& l = lx::layout();
    test::require(l.bytes > 2000 && l.bytes < 16384, "predicted region is the bind state (a few KB)");
    std::vector<uint8_t> seen(sizeof(Gx2State), 0);
    uint32_t total = 0;
    for (const auto& s : l.spans) {
        test::require(s.off + s.len <= sizeof(Gx2State), "span inside the state");
        for (uint32_t i = 0; i < s.len; ++i) {
            test::require(seen[s.off + i] == 0, "no byte in two spans");
            seen[s.off + i] = 1;
        }
        total += s.len;
    }
    test::require(total == l.bytes, "image = spans");
    // every W member but last_draw and the bindings has bytes in the spans; P / V members have none
    Gx2State probe;
    const auto* base = lx::bytes_of(probe);
    const auto covered = [&](const void* p, size_t n) {
        const auto off = static_cast<const uint8_t*>(p) - base;
        for (size_t i = 0; i < n; ++i)
            if (seen[off + i]) return true;
        return false;
    };
#define NWII_COVER(name) \
    test::require(covered(&probe.name, sizeof probe.name) == !std::is_same_v<decltype(probe.name), Gx2TextureBindings>, \
                  "W member " #name);
    NWII_GX2_STATE_W(NWII_COVER)
#undef NWII_COVER
    test::require(!covered(&probe.last_draw, sizeof probe.last_draw), "last_draw is not predicted");
    test::require(!covered(&probe.uniforms, sizeof probe.uniforms), "uniform registers are not predicted");
    test::require(!covered(&probe.draw_count, sizeof probe.draw_count) &&
                      !covered(&probe.invalidate_ring, sizeof probe.invalidate_ring) &&
                      !covered(&probe.stream_out, sizeof probe.stream_out),
                  "V members are not predicted");
    // perturb: every predicted bit (bools: bit 0), last_draw and draw_count change; round trip
    std::mt19937 rng(7);
    Gx2State s;
    auto img = random_image(rng);
    lx::restore(l.spans, lx::bytes_of(s), img.data());
    s.last_draw = {true, false, 4, 9, 0, 0x1234, 0, 1, 0};
    s.draw_count = 77;
    Gx2State p = s;
    lx::perturb(p);
    std::vector<uint8_t> a, b;
    lx::capture(s, a);
    lx::capture(p, b);
    for (uint32_t i = 0; i < l.bytes; ++i)
        test::require(static_cast<uint8_t>(a[i] ^ b[i]) == l.flipped[i], "perturb flips exactly the flipped bits");
    for (const uint32_t at : l.bools) test::require(b[at] <= 1, "bools stay bools");
    test::require(p.last_draw != s.last_draw && p.draw_count != s.draw_count, "last_draw / draw_count perturbed");
    test::require(p.uniforms.vertex() == s.uniforms.vertex() && p.pixel_bindings == s.pixel_bindings,
                  "P and bindings untouched");
    Gx2State r = p;
    lx::copy_predicted(r, s);
    r.last_draw = s.last_draw, r.draw_count = s.draw_count;
    test::require(r == s, "copy_predicted restores the predicted bytes");
}

// A setter program on images: per point, a list of ops applied before the point is taken.
struct Op {
    int kind;  // 0 = store constant bytes, 1 = OR constant bits, 2 = copy from another offset (entry-dependent)
    uint32_t at, len, from;
    std::vector<uint8_t> bytes;
};
void run_ops(const std::vector<Op>& ops, std::vector<uint8_t>& img) {
    for (const auto& op : ops) {
        for (uint32_t i = 0; i < op.len; ++i) {
            uint8_t& b = img[op.at + i];
            if (op.kind == 0) b = op.bytes[i];
            else if (op.kind == 1) b |= op.bytes[i];
            else b = img[op.from + i];
        }
    }
}
// image offset -> the same bytes in a state's raw layout
std::vector<uint8_t> to_raw(const std::vector<uint8_t>& img) {
    std::vector<uint8_t> raw(sizeof(Gx2State), 0);
    lx::restore(lx::layout().spans, raw.data(), img.data());
    return raw;
}
std::vector<uint8_t> from_raw(const std::vector<uint8_t>& raw) {
    std::vector<uint8_t> img(lx::layout().bytes);
    lx::capture(lx::layout().spans, raw.data(), img.data());
    return img;
}

void test_patches_random() {
    const auto& l = lx::layout();
    std::mt19937 rng(11);
    uint64_t built = 0, refused = 0, control_caught = 0;
    for (int round = 0; round < 400; ++round) {
        const bool dependent = round % 4 == 3;
        const size_t points = 1 + rng() % 6;
        std::vector<std::vector<Op>> prog(points);
        for (auto& ops : prog) {
            const size_t n = rng() % 5;
            for (size_t k = 0; k < n; ++k) {
                Op op;
                op.kind = (rng() % 4 == 0) ? 1 : 0;
                op.len = 1 + rng() % 8;
                op.at = rng() % (l.bytes - op.len);
                for (uint32_t i = 0; i < op.len; ++i) {
                    uint8_t v = static_cast<uint8_t>(rng());
                    // a bool byte only ever holds 0 / 1
                    for (const uint32_t at : l.bools)
                        if (at == op.at + i) v &= 1;
                    op.bytes.push_back(v);
                }
                ops.push_back(op);
            }
        }
        if (dependent) {
            Op op{2, 0, 4, 0, {}};
            do {
                op.at = rng() % (l.bytes - 4);
                op.from = rng() % (l.bytes - 4);
            } while (op.at < op.from + 4 && op.from < op.at + 4);
            bool touches_bool = false;
            for (const uint32_t at : l.bools)
                touches_bool |= (at >= op.at && at < op.at + 4) || (at >= op.from && at < op.from + 4);
            if (touches_bool) continue;
            prog[rng() % points].push_back(op);
        }
        // the two passes
        const auto e1 = random_image(rng);
        auto raw2 = to_raw(e1);
        {
            Gx2State tmp;
            lx::restore(l.spans, lx::bytes_of(tmp), e1.data());
            lx::perturb(tmp);
            std::vector<uint8_t> img;
            lx::capture(tmp, img);
            raw2 = to_raw(img);
        }
        const auto e2 = from_raw(raw2);
        std::vector<std::vector<uint8_t>> r1, r2;
        auto c1 = e1, c2 = e2;
        for (const auto& ops : prog) {
            run_ops(ops, c1), run_ops(ops, c2);
            r1.push_back(c1), r2.push_back(c2);
        }
        lx::Memo m;
        for (size_t k = 0; k + 1 < points; ++k) m.steps.push_back({static_cast<uint32_t>(k), ~0u, 0});
        std::vector<const uint8_t*> p1, p2;
        for (size_t k = 0; k < points; ++k) p1.push_back(r1[k].data()), p2.push_back(r2[k].data());
        const auto check_from = [&](const std::vector<uint8_t>& e3) {
            auto raw = to_raw(e3);
            auto c3 = e3;
            for (size_t k = 0; k < points; ++k) {
                run_ops(prog[k], c3);
                const uint32_t begin = k == 0 ? 0 : m.steps[k - 1].runs_end;
                const uint32_t end = k < m.steps.size() ? m.steps[k].runs_end : m.exit_runs_end;
                lx::apply(m, begin, end, raw.data());
                if (from_raw(raw) != c3) return false;
            }
            return true;
        };
        const bool ok = lx::build_runs(e1.data(), e2.data(), p1, p2, m);
        if (dependent && !ok) {
            ++refused;
            lx::dependence_check_disabled_for_test() = true;
            test::require(lx::build_runs(e1.data(), e2.data(), p1, p2, m), "control: builds");
            lx::dependence_check_disabled_for_test() = false;
            bool wrong = false;
            for (int t = 0; t < 8 && !wrong; ++t) wrong = !check_from(random_image(rng));
            control_caught += wrong;
            continue;
        }
        // a copy whose source an earlier store made constant is itself constant: then it must reproduce too
        test::require(ok, "a constant program gets a memo");
        ++built;
        test::require(check_from(e1), "patches reproduce pass 1");
        for (int t = 0; t < 8; ++t) test::require(check_from(random_image(rng)), "patches reproduce any entry");
    }
    std::printf("patches: %llu built, %llu refused, control caught %llu\n", static_cast<unsigned long long>(built),
                static_cast<unsigned long long>(refused), static_cast<unsigned long long>(control_caught));
    test::require(built > 250 && refused > 50 && control_caught * 10 >= refused * 9,
                  "random programs exercised build / refusal / control");
}

// ---------------------------------------------------------------- real handlers

constexpr uint32_t kReturn = 0x02000000, kData = 0x10000000, kList = 0x30000000, kStack = 0x4FFF0000;
constexpr uint32_t kScratch = 0x50000000;  // gx2_runtime.cpp kDisplayListReplayScratch
enum : uint32_t {
    Begin, End, Call, DrawEx, DrawIndexed, VUniform, PUniform, PTexture, VTexture, Attrib, VShader, PShader, FShader,
    Blend, ColorCtl, DepthStencil, PolyCtl, ViewportReg, Scissor, ChanMasks, Sampler, AlphaTest, VBlock, ShaderMode,
    Clear, TestXor, TestRead, kCount
};
constexpr std::array<const char*, kCount> kNames{
    "GX2BeginDisplayListEx", "GX2EndDisplayList", "GX2CallDisplayList", "GX2DrawEx", "GX2DrawIndexedEx",
    "GX2SetVertexUniformReg", "GX2SetPixelUniformReg", "GX2SetPixelTexture", "GX2SetVertexTexture",
    "GX2SetAttribBuffer", "GX2SetVertexShader", "GX2SetPixelShader", "GX2SetFetchShader", "GX2SetBlendControl",
    "GX2SetColorControl", "GX2SetDepthStencilControl", "GX2SetPolygonControl", "GX2SetViewportReg",
    "GX2SetScissor", "GX2SetTargetChannelMasks", "GX2SetPixelSampler", "GX2SetAlphaTest",
    "GX2SetVertexUniformBlock", "GX2SetShaderModeEx", "GX2Invalidate", "NXGATE_TEST_OWN_XFER_XOR",
    "NXGATE_TEST_OWN_XFER_READ"};
constexpr std::array<uint32_t, 4> kLists{kList, kList + 0x1000, kList + 0x2000, kList + 0x3000};

void set_env(const char* memo, const char* xfer) {
    if (memo) setenv("NWIIU_NX_DL_MEMO", memo, 1);
    else unsetenv("NWIIU_NX_DL_MEMO");
    if (xfer) setenv("NWIIU_NX_DL_XFER", xfer, 1);
    else unsetenv("NWIIU_NX_DL_XFER");
}

struct Fixture {
    ExecutionImage image;
    std::unique_ptr<CafeRuntime> runtime;
    std::unique_ptr<Executor> executor;
    uint64_t submitted{}, executed{};
    std::vector<uint64_t> events;  // digest of (event, the state the renderer gets) per event
    std::vector<uint8_t> scratch_key;
    bool lag{};
    bool digest{true};

    Fixture(const char* memo, const char* xfer) {
        set_env(memo, xfer);
        const std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
        image.memory.map(kReturn, 4, {true, false, true}, branch);
        image.memory.map(kData, 0x10000, {true, true, false});
        image.memory.map(kList, 0x8000, {true, true, false});
        image.memory.map(kStack, 0x10000, {true, true, false});
        for (uint32_t i = 0; i < kNames.size(); ++i)
            image.imports.emplace(0xC0000000 + i * 4, ImportTarget{"gx2", kNames[i]});
        runtime = std::make_unique<CafeRuntime>(image);
        runtime->register_handler("gx2", kNames[TestXor], [this](CPUContext& cpu, GuestMemory&) {
            Access::state(gx2()).cb_target_mask ^= cpu.gpr[3];  // depends on the state it finds
            return HleAction::return_to_lr;
        });
        runtime->register_handler("gx2", kNames[TestRead], [this](CPUContext& cpu, GuestMemory& memory) {
            Access::state(gx2()).cb_target_mask = memory.read32(cpu.gpr[3], cpu.pc);  // hidden guest input
            return HleAction::return_to_lr;
        });
        executor = std::make_unique<Executor>(image);
        runtime->register_imports(*executor);
        gx2().attach_event_callback(this, [](void* context, Gx2Event event, const Gx2State& state) {
            auto& self = *static_cast<Fixture*>(context);
            ++self.submitted;
            if (!self.digest) return;
            const auto key = stateregions::state_key(state, self.scratch_key);
            uint64_t h = XXH3_64bits(&key, sizeof key);
            h ^= XXH3_64bits(state.uniforms.vertex().data(), state.uniforms.vertex().size() * 4) * 3;
            h ^= XXH3_64bits(state.uniforms.pixel().data(), state.uniforms.pixel().size() * 4) * 5;
            h ^= (state.draw_count * 0x9E3779B97F4A7C15ull) ^ static_cast<uint64_t>(event);
            self.events.push_back(h);
        });
        gx2().set_render_live([this] { return submitted; },
                              [this](uint64_t ticket, int) { executed = std::max(executed, ticket); },
                              [](const Gx2SurfaceOp&) { return false; },
                              [this] { return lag ? executed : submitted; });
        set_env(nullptr, nullptr);
    }
    Gx2Runtime& gx2() { return runtime->gx2(); }
    uint32_t issue(uint32_t id, std::initializer_list<uint32_t> args) {
        CPUContext cpu;
        cpu.pc = 0xC0000000 + id * 4;
        cpu.lr = kReturn;
        cpu.gpr[1] = kStack + 0x8000;
        uint32_t i = 3;
        for (auto a : args) cpu.gpr[i++] = a;
        executor->run(cpu, 1);
        test::require(cpu.pc == kReturn, "fixture command returns");
        return cpu.gpr[3];
    }
};

// One random command for a list body or the caller; the same values in every runtime (rng is shared).
struct Gen {
    std::mt19937 rng;
    bool with_xor{}, with_read{}, with_clear{};
    uint32_t u() { return static_cast<uint32_t>(rng()); }
    uint32_t pick(uint32_t n) { return u() % n; }
    // command id + args
    std::pair<uint32_t, std::vector<uint32_t>> command(bool body) {
        for (;;) {
            const uint32_t r = pick(100);
            if (r < 10) return {VUniform, {pick(16) * 4, 4 + pick(3) * 4, kData + 0x400 + pick(4) * 0x40}};
            if (r < 15) return {PUniform, {pick(8) * 4, 4, kData + 0x800}};
            if (r < 25) return {DrawEx, {4, 3 + pick(6), 0, 1}};
            if (r < 30) return {DrawIndexed, {4, 6, 0, kData + 0xC00, 0, 1}};
            if (r < 36) return {PTexture, {kData + 0x2000 + pick(8) * 0xA0, pick(4)}};
            if (r < 40) return {VTexture, {kData + 0x2600 + pick(4) * 0xA0, pick(4)}};
            if (r < 45) return {Attrib, {pick(4), 0x40 + pick(4) * 0x10, 16, kData + 0x4000 + pick(8) * 0x40}};
            if (r < 49) return {VShader, {kData + 0x3000 + pick(4) * 0x140}};
            if (r < 53) return {PShader, {kData + 0x3600 + pick(4) * 0x100}};
            if (r < 55) return {FShader, {kData + 0x3A00 + pick(4) * 0x20}};
            if (r < 60) return {Blend, {pick(8), pick(20), pick(20), pick(5), pick(2), pick(20), pick(20), pick(5)}};
            if (r < 63) return {ColorCtl, {pick(256), pick(2), pick(2), pick(2)}};
            if (r < 67) return {DepthStencil, {pick(2), pick(2), pick(8), pick(2), pick(2), pick(8), pick(8), pick(8)}};
            if (r < 70) return {PolyCtl, {pick(2), pick(2), pick(2), pick(2), pick(2), pick(2), pick(2), pick(2)}};
            if (r < 74) return {ViewportReg, {kData + 0x6000 + pick(4) * 0x40}};
            if (r < 77) return {Scissor, {pick(64), pick(64), 100 + pick(100), 100 + pick(100)}};
            if (r < 80) return {ChanMasks, {pick(16), pick(16), pick(16), pick(16), pick(16), pick(16), pick(16), pick(16)}};
            if (r < 84) return {Sampler, {kData + 0x5000 + pick(8) * 0x10, pick(18)}};
            if (r < 86) return {AlphaTest, {pick(2), pick(8)}};
            if (r < 89) return {VBlock, {pick(16), 0x40, kData + 0x4800 + pick(4) * 0x40}};
            if (r < 91) return {ShaderMode, {pick(2), pick(64), pick(64), pick(32), pick(32), pick(64), pick(64)}};
            if (r < 94) {
                if (!with_xor) continue;
                return {TestXor, {1u << pick(4)}};
            }
            if (r < 97) {
                if (!with_read) continue;
                return {TestRead, {kData + 0x7000 + pick(4) * 4}};
            }
            if (!with_clear || !body) continue;
            return {Clear, {0x40, kData + 0x4000, 0x100}};
        }
    }
};

struct World {
    std::vector<std::unique_ptr<Fixture>> fx;
    std::vector<std::string> tags;
    void all(const std::function<void(Fixture&)>& f) {
        for (auto& x : fx) f(*x);
    }
    void issue(uint32_t id, const std::vector<uint32_t>& a) {
        for (auto& x : fx) {
            CPUContext cpu;
            cpu.pc = 0xC0000000 + id * 4;
            cpu.lr = kReturn;
            cpu.gpr[1] = kStack + 0x8000;
            for (size_t i = 0; i < a.size(); ++i) cpu.gpr[3 + i] = a[i];
            const auto stop = x->executor->run(cpu, 1);
            if (cpu.pc != kReturn) std::printf("%s\n", stop.reason.c_str());
            if (cpu.pc != kReturn) std::printf("[%zu] command %s r3=%08X r4=%08X failed\n", static_cast<size_t>(&x - &fx[0]), kNames[id], a.empty() ? 0 : a[0], a.size() > 1 ? a[1] : 0);
            test::require(cpu.pc == kReturn, "command returns");
        }
    }
    void fill(uint32_t address, uint32_t bytes, uint32_t seed) {
        for (auto& x : fx)
            for (uint32_t i = 0; i < bytes; i += 4) x->image.memory.write32(address + i, seed * 2654435761u + i, 0);
    }
    // first runtime that differs from fx[0], or "" (all equal)
    std::string differs() {
        auto& ref = *fx[0];
        for (size_t m = 1; m < fx.size(); ++m) {
            auto& f = *fx[m];
            const std::string t = tags[m] + ": ";
            if (f.events != ref.events) return t + "event stream";
            if (!(Access::state(f.gx2()) == Access::state(ref.gx2()))) return t + "state";
            for (const uint32_t list : kLists) {
                if (Access::known(f.gx2(), list) != Access::known(ref.gx2(), list)) return t + "lists";
                if (Access::block(f.gx2(), list) != Access::block(ref.gx2(), list)) return t + "block";
                if (Access::payload(f.gx2(), list) != Access::payload(ref.gx2(), list)) return t + "block bytes";
            }
            for (uint32_t w = 0; w < 8; ++w)
                if (f.image.memory.read32(kScratch + 4 * w, 0) != ref.image.memory.read32(kScratch + 4 * w, 0))
                    return t + "stack scratch";
        }
        return "";
    }
};

World make_world(bool controls_only = false) {
    World w;
    const std::array<std::pair<const char*, const char*>, 4> modes{
        std::pair{"1", nullptr}, {"1", "1"}, {"1", "verify"}, {"check", "verify"}};
    const std::array<const char*, 4> tags{"off", "xfer=1", "xfer=verify", "memo=check xfer=verify"};
    for (size_t m = 0; m < (controls_only ? 3 : 4); ++m) {
        w.fx.push_back(std::make_unique<Fixture>(modes[m].first, modes[m].second));
        w.tags.push_back(tags[m]);
    }
    return w;
}

struct Totals {
    uint64_t fast{}, built{}, verified{}, fail_dep{}, bad{}, skipped{};
};

// One schedule. stale = negative control: after a re-record, carry the old memo over (in the xfer runtimes).
// Returns the first difference ("" = none) and adds counters.
std::string schedule(uint32_t seed, Gen& g, int steps, Totals& tot, bool stale = false, bool controls_only = false) {
    World w = make_world(controls_only);
    for (size_t m = 0; m < w.fx.size(); ++m) w.fx[m]->lag = (seed & 2) != 0;
    std::array<uint32_t, 4> sizes{};
    std::array<std::vector<std::pair<uint32_t, std::vector<uint32_t>>>, 4> bodies;
    w.fill(kData, 0x8000, seed);
    w.fill(kStack + 0x8000, 0x100, seed ^ 0x77);
    const auto record = [&](uint32_t i, const std::vector<std::pair<uint32_t, std::vector<uint32_t>>>& body) {
        w.fill(kStack + 0x8000, 0x40, g.u());  // stack-argument words of DepthStencil / PolygonControl
        w.issue(Begin, {kLists[i], 0x800, 0});
        for (const auto& [id, a] : body) w.issue(id, a);
        uint32_t size = 0;
        for (auto& x : w.fx) {
            CPUContext cpu;
            cpu.pc = 0xC0000000 + End * 4;
            cpu.lr = kReturn;
            cpu.gpr[3] = kLists[i];
            x->executor->run(cpu, 1);
            size = cpu.gpr[3];
        }
        sizes[i] = size;
        bodies[i] = body;
    };
    for (int step = 0; step < steps; ++step) {
        const uint32_t i = g.pick(4), op = g.pick(24);
        if (op < 3 || sizes[i] == 0) {
            std::vector<std::pair<uint32_t, std::vector<uint32_t>>> body;
            const uint32_t n = 1 + g.pick(14);
            for (uint32_t k = 0; k < n; ++k) body.push_back(g.command(true));
            record(i, body);
        } else if (op < 4) {
            // re-record with the same commands, other arguments (same count: the memo's own size check passes)
            std::vector<std::shared_ptr<const lx::Memo>> old;
            for (auto& x : w.fx) old.push_back(Access::memo(x->gx2(), kLists[i]));
            auto body = bodies[i];
            for (auto& [id, a] : body) {
                (void)id;
                if (!a.empty()) a[0] ^= 1;  // a different unit / target / value
            }
            record(i, body);
            if (stale)
                for (size_t m = 1; m < w.fx.size(); ++m)
                    if (old[m]) Access::inject(w.fx[m]->gx2(), kLists[i], old[m]);
        } else if (op < 14) {
            w.issue(Call, {kLists[i], sizes[i]});
        } else if (op < 17) {
            const auto [id, a] = g.command(false);  // the caller binds / sets uniforms / draws between calls
            w.issue(id, a);
        } else if (op < 18) {
            w.fill(kData + 0x2000, 0x6000, g.u());  // descriptors, shaders, samplers, ... (not the payloads)
        } else if (op < 19) {
            const uint32_t j = (i + 1 + g.pick(3)) % 4;
            w.all([&](Fixture& f) { f.gx2().on_guest_copy(kLists[j], kLists[i], sizes[i]); });
            for (size_t k = 0; k < 4; ++k)
                if (!Access::known(w.fx[0]->gx2(), kLists[k])) sizes[k] = 0;
            if (Access::known(w.fx[0]->gx2(), kLists[j])) sizes[j] = sizes[i], bodies[j] = bodies[i];
        } else if (op < 20) {
            const uint32_t jump = 100 + g.pick(900);
            w.all([&](Fixture& f) {
                Access::set_swap(f.gx2(), Access::swap(f.gx2()) + jump);
                if (jump & 1) Access::retire(f.gx2());
                else Access::pressure(f.gx2());
            });
            for (size_t k = 0; k < 4; ++k)
                if (!Access::known(w.fx[0]->gx2(), kLists[k])) sizes[k] = 0;
        } else if (op < 21) {
            // save-state round trip of the GX2 runtime (memos are not saved: rebuilt after the load)
            w.all([](Fixture& f) {
                state::Archive out;
                f.gx2().state_io(out);
                state::Archive in(out.buffer());
                f.gx2().state_io(in);
            });
        } else if (op < 22) {
            w.all([](Fixture& f) { f.executed += (f.submitted - f.executed + 1) / 2; });
        } else {
            w.issue(Call, {kLists[i], sizes[i]});
            w.issue(Call, {kLists[i], sizes[i]});
        }
        const std::string d = w.differs();
        if (!d.empty()) return "seed " + std::to_string(seed) + " step " + std::to_string(step) + ": " + d;
    }
    const auto& s1 = Access::stats(w.fx[1]->gx2());
    const auto& s2 = Access::stats(w.fx[2]->gx2());
    tot.fast += s1.fast, tot.built += s1.built, tot.fail_dep += s1.fail_dep, tot.skipped += s1.skipped;
    tot.verified += s2.verified, tot.bad += s2.bad;
    if (!controls_only) tot.bad += Access::stats(w.fx[3]->gx2()).bad;
    if (s2.bad != 0) return "seed " + std::to_string(seed) + ": verify bad=" + std::to_string(s2.bad);
    return "";
}

void test_words() {
    Fixture off("1", nullptr);
    test::require(Access::mode(off.gx2()) == 0, "off by default");
    Fixture fast("1", "1");
    test::require(Access::mode(fast.gx2()) == 1, "XFER=1");
    Fixture verify("check", "verify");
    test::require(Access::mode(verify.gx2()) == 2, "XFER=verify");
    Fixture refused(nullptr, "1");
    test::require(Access::mode(refused.gx2()) == 0, "refused without DL_MEMO");
    Fixture memo_verify("verify", "1");
    test::require(Access::mode(memo_verify.gx2()) == 0, "refused with DL_MEMO=verify (it never skips)");
}

// The memo's life on one list: built at the 2nd call (first DL memo hit), taken from the 3rd; the caller's own
// binds between calls do not matter (the setters write constants); re-record = new entry = no memo.
void test_basic() {
    Fixture f("1", "1");
    Fixture ref("1", nullptr);
    const auto both = [&](uint32_t id, std::initializer_list<uint32_t> a) {
        f.issue(id, a);
        ref.issue(id, a);
    };
    for (auto* x : {&f, &ref}) {
        for (uint32_t i = 0; i < 0x8000; i += 4) x->image.memory.write32(kData + i, i * 7, 0);
    }
    const auto rec = [&](uint32_t blend_target) {
        both(Begin, {kList, 0x800, 0});
        both(PTexture, {kData + 0x2000, 1});
        both(Blend, {blend_target, 1, 2, 0, 1, 1, 2, 0});
        both(VUniform, {0, 4, kData + 0x400});
        both(DrawEx, {4, 3, 0, 1});
        both(Attrib, {0, 0x40, 16, kData + 0x4000});
        both(DrawEx, {4, 6, 0, 1});
        uint32_t size = f.issue(End, {kList});
        ref.issue(End, {kList});
        return size;
    };
    const uint32_t size = rec(0);
    const auto& st = Access::stats(f.gx2());
    both(Call, {kList, size});
    test::require(st.built == 0 && st.fast == 0, "1st call: walk (no block yet)");
    both(Call, {kList, size});
    test::require(st.built == 1 && st.fast == 0, "2nd call: walk + build");
    const auto memo = Access::memo(f.gx2(), kList);
    test::require(memo && memo->steps.size() == 3 && memo->ncmds == 6, "3 run steps (uniform, 2 draws) of 6");
    both(Call, {kList, size});
    test::require(st.fast == 1 && st.skipped == 3 && st.ran == 3, "3rd call: fast, 3 setters skipped");
    both(PTexture, {kData + 0x2140, 1});  // the caller rebinds unit 1 and blend target 3
    both(Blend, {3, 4, 4, 1, 0, 4, 4, 1});
    both(Call, {kList, size});
    test::require(st.fast == 2, "still fast after caller binds (constant writes)");
    test::require(f.events == ref.events && Access::state(f.gx2()) == Access::state(ref.gx2()),
                  "same events and state as the walk");
    test::require((Access::state(f.gx2()).cb_blend_set & 0x9) == 0x9, "OR'd blend bits of caller and list both set");
    const uint32_t size2 = rec(2);
    test::require(!Access::memo(f.gx2(), kList), "a new recording has no memo");
    for (int k = 0; k < 3; ++k) both(Call, {kList, size2});
    test::require(st.fast == 3 && st.built == 2, "rebuilt, then fast");
    test::require(f.events == ref.events && Access::state(f.gx2()) == Access::state(ref.gx2()), "still the same");
    // truncated call: walk
    both(Call, {kList, 4});
    test::require(st.fast == 3, "a truncated call walks");
    // entry-dependent setter: refused
    both(Begin, {kList + 0x1000, 0x800, 0});
    both(TestXor, {2});
    both(DrawEx, {4, 3, 0, 1});
    const uint32_t s3 = f.issue(End, {kList + 0x1000});
    ref.issue(End, {kList + 0x1000});
    for (int k = 0; k < 4; ++k) both(Call, {kList + 0x1000, s3});
    test::require(st.fail_dep == 1 && !Access::memo(f.gx2(), kList + 0x1000), "XOR setter: no memo");
    test::require(f.events == ref.events && Access::state(f.gx2()) == Access::state(ref.gx2()), "same with XOR");
    Access::report(f.gx2());
}

void test_equivalence_random() {
    Totals tot;
    for (uint32_t seed = 1; seed <= 60; ++seed) {
        Gen g{std::mt19937(seed * 7919)};
        g.with_xor = true;
        g.with_clear = (seed % 3) == 0;
        const std::string d = schedule(seed, g, 160, tot);
        test::require(d.empty(), "equivalence: " + d);
    }
    std::printf("equivalence: 60 schedules x 160 steps: fast=%llu built=%llu skipped_cmds=%llu fail_dep=%llu "
                "verified=%llu bad=%llu\n",
                static_cast<unsigned long long>(tot.fast), static_cast<unsigned long long>(tot.built),
                static_cast<unsigned long long>(tot.skipped), static_cast<unsigned long long>(tot.fail_dep),
                static_cast<unsigned long long>(tot.verified), static_cast<unsigned long long>(tot.bad));
    test::require(tot.fast > 1000 && tot.built > 200 && tot.verified > 1000 && tot.fail_dep > 20 && tot.bad == 0,
                  "the schedules exercised the memo");
}

// Each control must be caught (a difference against the walk, or verify bad > 0) in some schedule.
void test_negative_controls() {
    const auto caught = [](const char* what, auto setup, bool stale) {
        int hits = 0;
        for (uint32_t seed = 1; seed <= 12; ++seed) {
            Gen g{std::mt19937(seed * 104729)};
            setup(g);
            Totals tot;
            hits += !schedule(seed, g, 120, tot, stale, true).empty();
        }
        std::printf("control %s: caught in %d of 12 schedules\n", what, hits);
        test::require(hits > 0, std::string("negative control caught: ") + what);
    };
    lx::dependence_check_disabled_for_test() = true;
    caught("dependence check off (XOR setter)", [](Gen& g) { g.with_xor = true; }, false);
    lx::dependence_check_disabled_for_test() = false;
    caught("stale memo over a re-record", [](Gen&) {}, true);
    caught("hidden guest input (synthetic setter)", [](Gen& g) { g.with_read = true; }, false);
}

// nxcapdiet NWIIU_NX_DL_FASTLANE=profile (step 0): counters only. Same events and state as the word off over the
// random schedules' kind of traffic; hits = the xfer fast calls; every sampled hit has a timing; 1|verify refused.
void test_fastlane_profile() {
    {
        setenv("NWIIU_NX_DL_FASTLANE", "1", 1);
        Fixture refused("1", "1");
        test::require(Access::dlfast_mode(refused.gx2()) == 0, "DL_FASTLANE=1 not built yet: refused (off)");
        setenv("NWIIU_NX_DL_FASTLANE", "verify", 1);
        Fixture refused2("1", "1");
        test::require(Access::dlfast_mode(refused2.gx2()) == 0, "DL_FASTLANE=verify not built yet: refused (off)");
    }
    setenv("NWIIU_NX_DL_FASTLANE", "profile", 1);
    Fixture f("1", "1");
    unsetenv("NWIIU_NX_DL_FASTLANE");
    Fixture ref("1", "1");
    test::require(Access::dlfast_mode(f.gx2()) == 1, "DL_FASTLANE=profile");
    test::require(Access::dlfast_mode(ref.gx2()) == 0, "off by default");
    Access::dlfast_sample_every_call(f.gx2());
    const auto both = [&](uint32_t id, std::initializer_list<uint32_t> a) {
        f.issue(id, a);
        ref.issue(id, a);
    };
    for (auto* x : {&f, &ref})
        for (uint32_t i = 0; i < 0x8000; i += 4) x->image.memory.write32(kData + i, i * 7, 0);
    both(Begin, {kList, 0x800, 0});
    both(PTexture, {kData + 0x2000, 1});
    both(Blend, {0, 1, 2, 0, 1, 1, 2, 0});
    both(VUniform, {0, 4, kData + 0x400});
    both(DrawEx, {4, 3, 0, 1});
    both(Attrib, {0, 0x40, 16, kData + 0x4000});
    both(DrawEx, {4, 6, 0, 1});
    const uint32_t size = f.issue(End, {kList});
    ref.issue(End, {kList});
    for (int k = 0; k < 10; ++k) {
        both(Call, {kList, size});
        if (k == 5) both(PTexture, {kData + 0x2140, 1});  // caller binds between calls
    }
    const auto& p = Access::dlfast(f.gx2());
    const auto& xs = Access::stats(f.gx2());
    test::require(f.events == ref.events && Access::state(f.gx2()) == Access::state(ref.gx2()),
                  "profile: same events and state as off");
    test::require(p.lists == 10 && xs.lists == 10, "every call counted");
    test::require(p.hits == xs.fast && p.hits == 8, "hits = xfer fast calls (3rd call on)");
    test::require(p.sampled == p.hits, "sample mask 0: every hit timed");
    test::require(p.ran == 8 * 3 && p.runs == xs.runs, "residual commands and patch runs counted on hits");
    test::require(p.pre_ticks + p.patch_ticks + p.post_ticks > 0 || !nwii::runtime::fastclock::kRaw,
                  "timings taken");
    const std::string line = dlfast::line(p, 300, 10);
    test::require(line.find("dlfast: swap=300 mode=profile lists/f=1.0 hit/f=0.8") == 0, "line: " + line);
    Access::dlfast_report(f.gx2());
    test::require(Access::dlfast(f.gx2()).lists == 0, "report resets the window");
}

void test_fastlane_pure() {
    bool refused = false;
    test::require(dlfast::parse_mode(nullptr) == dlfast::Mode::off, "unset off");
    test::require(dlfast::parse_mode("profile") == dlfast::Mode::profile, "profile");
    test::require(dlfast::parse_mode("1", &refused) == dlfast::Mode::off && refused, "1 refused");
    test::require(dlfast::parse_mode("x", &refused) == dlfast::Mode::off && !refused, "unknown: off, not refused");
    dlfast::Profile p;
    p.hits = 600;
    p.sampled = 10;
    // 10 sampled hits, 2000 ns pre + post each, in ticks of this host
    const uint64_t f = nwii::runtime::fastclock::frequency();
    p.pre_ticks = f * 15 / 1000000;   // 10 x 1.5 us
    p.post_ticks = f * 5 / 1000000;   // 10 x 0.5 us
    const double est = dlfast::est_saved_ms_per_frame(p, 1.0);
    test::require(est > 1.19 && est < 1.21, "est_saved = 600 hits x 2 us = 1.2 ms/f");
    test::require(nwii::runtime::fastclock::tick_ns(19200000ull) == 1000000000ull ||
                      nwii::runtime::fastclock::frequency() != 19200000ull,
                  "Switch scale exact");
}
}  // namespace

// NWIIU_XFER_BENCH=1: host ns per call of a typical leaf list (10 setters, a uniform upload, a draw), walk vs memo.
// Direction only (no render thread work, host CPU).
void bench() {
    for (const char* xfer : {static_cast<const char*>(nullptr), "1"}) {
        Fixture f("1", xfer);
        f.digest = false;
        for (uint32_t i = 0; i < 0x8000; i += 4) f.image.memory.write32(kData + i, i * 7, 0);
        f.issue(Begin, {kList, 0x800, 0});
        f.issue(VShader, {kData + 0x3000});
        f.issue(PShader, {kData + 0x3600});
        f.issue(FShader, {kData + 0x3A00});
        f.issue(PTexture, {kData + 0x2000, 0});
        f.issue(PTexture, {kData + 0x20A0, 1});
        f.issue(Sampler, {kData + 0x5000, 0});
        f.issue(Sampler, {kData + 0x5010, 1});
        f.issue(Attrib, {0, 0x40, 16, kData + 0x4000});
        f.issue(Blend, {0, 1, 2, 0, 1, 1, 2, 0});
        f.issue(VBlock, {0, 0x40, kData + 0x4800});
        f.issue(VUniform, {0, 16, kData + 0x400});
        f.issue(DrawIndexed, {4, 6, 0, kData + 0xC00, 0, 1});
        const uint32_t size = f.issue(End, {kList});
        constexpr int kCalls = 200000;
        for (int k = 0; k < 3; ++k) f.issue(Call, {kList, size});
        const auto t0 = std::chrono::steady_clock::now();
        for (int k = 0; k < kCalls; ++k) f.issue(Call, {kList, size});
        const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
        std::printf("bench xfer=%s: %.0f ns/call (fast=%llu)\n", xfer ? xfer : "off", ns / kCalls,
                    static_cast<unsigned long long>(Access::stats(f.gx2()).fast));
    }
}

int main() {
    if (std::getenv("NWIIU_XFER_BENCH") != nullptr) {
        bench();
        return 0;
    }
    test_layout();
    test_patches_random();
    test_words();
    test_basic();
    test_equivalence_random();
    test_negative_controls();
    test_fastlane_pure();
    test_fastlane_profile();
    std::printf("gx2_dl_xfer_test: ok\n");
    return 0;
}
