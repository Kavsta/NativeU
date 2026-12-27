// nxdeltatex (draw_delta_tex.h) NWIIU_NX_DRAW_DELTA_TEX: texture + sampler units kept per stage slot.
//  - textures: two renderer-shaped rigs (the draw_packet_test model of gpu_sampled_texture's dependencies: colour
//    targets / surface-cache entries with a validity flag / depth targets by image, layered textures for dim != 1,
//    an RT_MIP sampler, the decoded-texture map with content refresh) run the same random stream in lockstep: rig A
//    through State::texture keyed by stage slot, rig B through today's path. Draws reuse units of the previous draw
//    most of the time (like the HW stream: tex_skip 67-75 %); guest writes, notified content writes, target / depth /
//    surface changes (as non-draw commands = resets) and evictions land between draws. Every result (handle,
//    uploaded version, source) must match, in fast and verify mode.
//  - samplers: memo vs today's decode (device cache by state, null when the device refuses) over random sampler
//    words, level counts, LOD bias and device changes; torn bytes are not stored.
//  - negative controls that must fail: descriptor bytes, epoch, image shared, dim, no refresh on hit (textures);
//    no reset + no epoch (a surface op turning a bound texture into a target); sampler bytes, level count.
#include "runtime/draw_delta_tex.h"
#include "test_support.h"

#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace nwii::runtime;
using namespace nwii::runtime::drawdeltatex;

namespace {

struct MTex {
    int handle{};
    uint32_t version{};
    bool operator==(const MTex&) const = default;
};
enum class MSrc : uint8_t { none, stat, rt, depth, layered };
struct MValue {
    uint32_t image{}, format{};
};
using MKey = std::pair<uint32_t, uint32_t>;
using MEntry = drawpkt::TexEntry<MTex, MKey, MValue, MSrc>;
using MProbe = drawpkt::TexProbe<MTex, MKey, MValue, MSrc>;

struct Rig {
    std::vector<uint8_t> ram = std::vector<uint8_t>(1u << 16);
    drawpkt::CountedMap<std::map<uint32_t, int>> targets, depth;
    drawpkt::CountedMap<std::map<uint32_t, bool>> surf;
    drawpkt::CountedMap<std::map<MKey, MTex>> textures;
    std::map<uint32_t, uint32_t> content;
    std::map<uint32_t, int> layered;
    std::map<uint32_t, bool> array_flag;
    int next_handle{1};
    uint32_t depth_image{}, swap_no{1};
    bool refuse{}, refresh_on_hit{true};
    MSrc last{};
    uint64_t mismatches{}, slow_calls{};
    uint32_t be32(uint32_t a) const {
        return uint32_t{ram[a]} << 24 | uint32_t{ram[a + 1]} << 16 | uint32_t{ram[a + 2]} << 8 | ram[a + 3];
    }
    void w32(uint32_t a, uint32_t v) {
        ram[a] = uint8_t(v >> 24), ram[a + 1] = uint8_t(v >> 16), ram[a + 2] = uint8_t(v >> 8), ram[a + 3] = uint8_t(v);
    }
    bool need_sampler(uint32_t a) const { return a != 0; }  // RT_MIP on (Yoshi)
    uint64_t tex_epoch() const { return targets.inserts() + depth.inserts() + surf.inserts() + textures.erases(); }
    bool image_shared(uint32_t image) const {
        return targets.count(image) != 0 || surf.count(image) != 0 || depth.count(image) != 0;
    }
    void refresh(MTex& t, uint32_t image) {
        const uint32_t v = content[image];
        if (t.version != v) t.version = v;
    }
    MTex slow(uint32_t d, uint32_t sampler, MProbe& probe) {
        ++slow_calls;
        const uint32_t dim = be32(d);
        MValue v{be32(d + 4), be32(d + 8)};
        if (dim != 1 && array_flag[v.image]) {
            last = MSrc::layered;
            auto [it, fresh] = layered.try_emplace(v.image, next_handle);
            next_handle += fresh;
            return {it->second, content[v.image]};
        }
        if (const auto t = targets.find(v.image); t != targets.end()) {
            last = MSrc::rt;
            return {1000 + t->second, 0};
        }
        if (const auto t = surf.find(v.image); t != surf.end() && t->second) {
            last = MSrc::rt;
            return {2000, 0};
        }
        if (const auto t = depth.find(v.image); t != depth.end()) {
            last = MSrc::depth;
            return {3000 + t->second, 0};
        }
        if (need_sampler(sampler) && (ram[sampler] & 1) != 0) {
            if (const auto t = targets.find(v.image + 0x1000); t != targets.end()) {
                last = MSrc::rt;
                return {4000 + t->second, 0};
            }
        }
        last = MSrc::stat;
        const MKey key{v.image, v.format};
        if (const auto t = textures.find(key); t != textures.end()) {
            probe = {true, &t->second, key, v, MSrc::stat};
            refresh(t->second, v.image);
            return t->second;
        }
        return textures.emplace(key, MTex{next_handle++, content[v.image]}).first->second;
    }
};
struct RigSide {
    Rig& r;
    const uint8_t* desc_bytes(uint32_t d) const { return r.refuse ? nullptr : r.ram.data() + d; }
    const uint8_t* sampler_bytes(uint32_t a) const { return r.ram.data() + a; }
    bool need_sampler(uint32_t a) const { return r.need_sampler(a); }
    uint64_t tex_epoch() const { return r.tex_epoch(); }
    uint32_t depth_image() const { return r.depth_image; }
    uint32_t image_of(const MValue& v) const { return v.image; }
    bool image_shared(uint32_t i, bool = false) const { return r.image_shared(i); }
    uint64_t swap() const { return r.swap_no; }
    MSrc last_src() const { return r.last; }
    static bool same(const MTex& a, const MTex& b) { return a == b; }
    void mismatch(uint32_t, uint32_t, bool) { ++r.mismatches; }
    MTex slow(uint32_t d, uint32_t s, MProbe& p) { return r.slow(d, s, p); }
    MTex hit(MEntry& e) {
        e.stamp = r.swap_no;
        if (r.refresh_on_hit) r.refresh(*e.tex, e.value.image);
        r.last = e.src;
        return *e.tex;
    }
};

// Draws of 3 pixel units + 1 vertex unit; each unit keeps the previous draw's descriptor most of the time.
struct TexModel {
    Rig a, b;  // a = kept units, b = today's path
    std::mt19937 rng;
    State<MEntry> units;
    bool verify;
    uint64_t stale{}, lookups{};
    static constexpr uint32_t kDescs = 6, kDesc0 = 0x100, kSampler0 = 0x2000, kUnits = 4;
    static constexpr uint32_t kImages[] = {0x10000, 0x20000, 0x30000, 0x40000, 0x50000, 0x60000, 0x70000, 0x80000};
    std::array<uint32_t, kUnits> desc{}, samp{};
    bool evict = true;  // texture evictions (render-thread budget sweeps; only the epoch covers them)
    TexModel(uint32_t seed, uint32_t faults, bool v, bool refresh = true, bool ev = true)
        : rng(seed), units(faults), verify(v), evict(ev) {
        a.refresh_on_hit = refresh;
        for (uint32_t i = 0; i < kDescs; ++i) {
            const uint32_t d = kDesc0 + i * 0x100;
            both([&](Rig& r) {
                r.w32(d, 1);
                r.w32(d + 4, kImages[i + 2]);
                r.w32(d + 8, 0x1A);
                for (uint32_t o = 12; o < drawpkt::kTexDescBytes; o += 4) r.w32(d + o, i * 977 + o);
            });
        }
        for (uint32_t u = 0; u < kUnits; ++u) desc[u] = kDesc0 + u * 0x100, samp[u] = u == 3 ? 0 : kSampler0 + u * 16;
    }
    template <class F>
    void both(F&& f) {
        f(a);
        f(b);
    }
    uint32_t pick(uint32_t n) { return static_cast<uint32_t>(rng() % n); }
    void command() {  // a non-draw command: the kept units are dropped
        units.reset();
    }
    void act() {
        both([](Rig& r) { r.refuse = false; });
        const uint32_t d = kDesc0 + pick(kDescs) * 0x100;
        const uint32_t image = kImages[pick(8)];
        const uint32_t shared = kImages[pick(3)];
        const uint32_t x = static_cast<uint32_t>(rng());
        switch (pick(30)) {
        case 0: both([&](Rig& r) { r.w32(d + 4, image); }); break;          // descriptor re-pointed, same address
        case 1: both([&](Rig& r) { r.w32(d + 0x40, x); }); break;           // other descriptor word
        case 2: both([&](Rig& r) { r.w32(d, x % 3 == 0 ? 2 : 1); }); break;  // dim
        case 3: both([&](Rig& r) { ++r.content[image]; }); break;            // notified content write (no command)
        case 4: command(); both([&](Rig& r) { r.targets.try_emplace(shared, int(x % 7)); }); break;  // surface op
        case 5: command(); both([&](Rig& r) { r.targets.erase(shared); }); break;
        case 6: command(); both([&](Rig& r) { r.surf.try_emplace(shared, false); }); break;
        case 7: both([&](Rig& r) { if (auto it = r.surf.find(shared); it != r.surf.end()) it->second = !it->second; }); break;
        case 8: command(); both([&](Rig& r) { r.depth.try_emplace(shared, int(x % 5)); }); break;
        case 9: command(); both([&](Rig& r) { r.depth.erase(shared); }); break;
        case 10:  // texture evicted (budget sweep on the render thread)
            if (evict) both([&](Rig& r) {
                for (auto it = r.textures.begin(); it != r.textures.end(); ++it)
                    if (it->first.first == image) { r.textures.erase(it); break; }
            });
            break;
        case 11: both([&](Rig& r) { r.ram[kSampler0 + (x % 4) * 16] ^= 1; }); break;  // sampler LOD bit
        case 12: command(); both([&](Rig& r) { r.targets.try_emplace(shared + 0x1000, 1); }); break;
        case 13: both([&](Rig& r) { r.depth_image = x % 2 ? shared : 0; }); break;  // this draw's depth target
        case 14: both([&](Rig& r) { r.refuse = true; }); break;
        case 15: command(); both([&](Rig& r) { ++r.swap_no; }); break;  // swap
        case 16: command(); both([&](Rig& r) { r.surf.erase(shared); }); break;
        case 17: both([&](Rig& r) { r.array_flag[image] = !r.array_flag[image]; }); break;
        case 18: case 19: desc[pick(kUnits)] = d; break;  // the draw binds another descriptor on one unit
        case 20: samp[pick(3)] = kSampler0 + pick(4) * 16; break;
        default: break;
        }
    }
    void draw() {
        for (uint32_t u = 0; u < kUnits; ++u) {
            const uint32_t slot = u == 3 ? 0 : 32 + u;  // vertex unit 0, pixel units 0-2
            RigSide side{a};
            ++lookups;
            const MTex got = units.texture<RigSide, MProbe>(side, slot, desc[u], samp[u], verify);
            const MSrc got_src = a.last;
            MProbe ignore;
            const MTex ref = b.slow(desc[u], samp[u], ignore);
            stale += !(got == ref) || got_src != b.last;
        }
    }
    void run(uint32_t steps) {
        for (uint32_t i = 0; i < steps; ++i) {
            act();
            draw();
            draw();
        }
    }
};

void tex_lockstep() {
    Stats total;
    uint64_t slow_a = 0, slow_b = 0;
    for (uint32_t seed = 1; seed <= 30; ++seed)
        for (const bool verify : {false, true}) {
            TexModel m(seed, 0, verify);
            m.run(500);
            test::require(m.stale == 0, "kept texture units match today's path");
            test::require(m.units.bad() == 0 && m.a.mismatches == 0, "verify finds nothing");
            if (verify) test::require(m.units.checked() > 0, "verify checks hits");
            const Stats s = m.units.take();
            total.tex.lookups += s.tex.lookups, total.tex.hit += s.tex.hit, total.tex.miss_key += s.tex.miss_key;
            total.tex.miss_epoch += s.tex.miss_epoch, total.tex.uncache += s.tex.uncache;
            total.tex.miss_new += s.tex.miss_new, total.resets += s.resets;
            if (!verify) slow_a += m.a.slow_calls, slow_b += m.b.slow_calls;
        }
    std::printf("tex units: lookups=%llu hit=%llu new=%llu key=%llu epoch=%llu uncache=%llu resets=%llu "
                "slow calls kept/today=%llu/%llu\n",
                static_cast<unsigned long long>(total.tex.lookups), static_cast<unsigned long long>(total.tex.hit),
                static_cast<unsigned long long>(total.tex.miss_new), static_cast<unsigned long long>(total.tex.miss_key),
                static_cast<unsigned long long>(total.tex.miss_epoch), static_cast<unsigned long long>(total.tex.uncache),
                static_cast<unsigned long long>(total.resets), static_cast<unsigned long long>(slow_a),
                static_cast<unsigned long long>(slow_b));
    test::require(total.tex.hit > total.tex.lookups / 3 && total.tex.miss_epoch > 0 && total.tex.miss_key > 0 &&
                      total.tex.uncache > 0 && total.resets > 0,
                  "the model exercises hits, resets and every miss reason");
    test::require(slow_a < slow_b, "hits skip today's lookup");
}

void tex_negative_controls() {
    const struct {
        uint32_t fault;
        bool refresh;
        const char* name;
        bool evict = true;  // without the epoch an eviction leaves a dangling result (ASan): surface ops only
    } controls[] = {{drawpkt::kTexFaultDesc, true, "descriptor bytes"},
                    {drawpkt::kTexFaultShared, true, "image shared"},
                    {drawpkt::kTexFaultDim, true, "dim"},
                    {kFaultNoRefresh, false, "no refresh on hit"},
                    {kFaultNoReset | uint32_t{drawpkt::kTexFaultEpoch}, true, "no reset and no epoch", false}};
    for (const auto& c : controls) {
        uint64_t stale = 0;
        for (uint32_t seed = 1; seed <= 20 && stale == 0; ++seed) {
            TexModel m(seed, c.fault, false, c.refresh, c.evict);
            m.run(500);
            stale += m.stale;
        }
        std::printf("tex control %-22s stale=%llu\n", c.name, static_cast<unsigned long long>(stale));
        test::require(stale > 0, std::string("negative control caught: ") + c.name);
    }
    // target / depth / surface changes are surface ops: the reset alone covers them (no evictions in that stream:
    // only the epoch covers those), and the epoch alone covers them and evictions without the reset
    for (const uint32_t f : {uint32_t{kFaultNoReset}, uint32_t{drawpkt::kTexFaultEpoch}}) {
        uint64_t stale = 0;
        for (uint32_t seed = 1; seed <= 10; ++seed) {
            TexModel m(seed, f, false, true, f == kFaultNoReset);
            m.run(500);
            stale += m.stale;
        }
        test::require(stale == 0, "reset and epoch each cover the surface ops");
    }
}

// Sampler memo vs today's decode. The "device" caches host samplers by decoded state (map, stable pointers) and
// refuses some states (null, never cached).
struct SampModel {
    std::mt19937 rng;
    State<MEntry> units;
    bool verify;
    std::vector<uint8_t> ram = std::vector<uint8_t>(0x1000);
    std::map<uint64_t, int> device_a, device_b;  // two devices (a device change must not reuse a pointer)
    int which = 0;
    uint32_t bias_bits = 0;
    bool torn_next = false;
    uint32_t revert_at = 0;  // the guest writes the torn byte back at the next step
    uint64_t stale{}, full_calls{};
    SampModel(uint32_t seed, uint32_t faults, bool v) : rng(seed), units(faults), verify(v) {
        for (auto& b : ram) b = static_cast<uint8_t>(rng());
    }
    uint32_t be32(uint32_t a) const {
        return uint32_t{ram[a]} << 24 | uint32_t{ram[a + 1]} << 16 | uint32_t{ram[a + 2]} << 8 | ram[a + 3];
    }
    std::pair<uint32_t, int*> decode(uint32_t at, uint32_t levels, std::map<uint64_t, int>& dev) {
        const uint32_t w0 = be32(at), w1 = be32(at + 4), w2 = be32(at + 8);
        uint64_t key = (uint64_t{w0 & 0xFFFF} << 32) ^ (uint64_t{w1 % 7} << 20) ^ (w2 & 0xFF) ^
                       (uint64_t{std::min<uint32_t>(levels, (w1 >> 8) & 15)} << 48) ^ (uint64_t{bias_bits} << 52);
        if ((w0 & 0xFF) == 0x5A) return {w0, nullptr};  // the device refuses this state
        auto [it, fresh] = dev.try_emplace(key, 0);
        return {w0, &it->second};
    }
    void step() {
        if (revert_at != 0) ram[std::exchange(revert_at, 0)] ^= 0x10;
        const uint32_t at = 0x100 + (rng() % 6) * 16;
        switch (rng() % 12) {
        case 0: ram[at + rng() % 12] ^= static_cast<uint8_t>(1u << (rng() % 8)); break;
        case 1: bias_bits = rng() % 3; break;
        case 2: which ^= 1; break;
        case 3: torn_next = !verify; break;  // (a verify hit would see the guest's write as a mismatch)
        case 4: units.reset(); break;
        default: break;
        }
    }
    void draw() {
        for (uint32_t slot = 0; slot < 3; ++slot) {
            const uint32_t at = 0x100 + ((slot + (rng() % 4 == 0 ? 1 : 0)) % 6) * 16;
            const uint32_t levels = 1 + (rng() % 8 == 0 ? rng() % 10 : slot);
            auto& dev = which ? device_b : device_a;
            const auto bytes = [&](uint32_t a) -> const uint8_t* { return ram.data() + a; };
            const auto full = [&](uint32_t a) {
                ++full_calls;
                if (torn_next) {  // the guest rewrites the sampler while today's path runs (written back later)
                    ram[a + 5] ^= 0x10;
                    revert_at = a + 5;
                    torn_next = false;
                }
                return decode(a, levels, dev);
            };
            const auto got = units.sampler<int>(slot, at, levels, bias_bits, &dev, bytes, full, verify);
            const auto ref = decode(at, levels, dev);
            stale += got != ref;
        }
    }
    void run(uint32_t steps) {
        for (uint32_t i = 0; i < steps; ++i) {
            step();
            draw();
            draw();
        }
    }
};

void samp_lockstep() {
    uint64_t hits = 0, looks = 0, unc = 0;
    for (uint32_t seed = 1; seed <= 30; ++seed)
        for (const bool verify : {false, true}) {
            SampModel m(seed, 0, verify);
            m.run(500);
            test::require(m.stale == 0, "kept samplers match today's decode");
            test::require(m.units.bad() == 0, "sampler verify finds nothing");
            const Stats s = m.units.take();
            hits += s.samp.hit, looks += s.samp.lookups, unc += s.samp.uncache;
        }
    std::printf("samp units: lookups=%llu hit=%llu uncache=%llu\n", static_cast<unsigned long long>(looks),
                static_cast<unsigned long long>(hits), static_cast<unsigned long long>(unc));
    test::require(hits > looks / 3 && unc > 0, "the sampler model exercises hits and uncached results");
}

void samp_negative_controls() {
    for (const auto& [fault, name] : {std::pair{uint32_t{kFaultSampBytes}, "sampler bytes"},
                                      std::pair{uint32_t{kFaultSampLevels}, "level count"},
                                      std::pair{uint32_t{kFaultSampTorn}, "torn bytes"}}) {
        uint64_t stale = 0;
        for (uint32_t seed = 1; seed <= 20 && stale == 0; ++seed) {
            SampModel m(seed, fault, false);
            m.run(500);
            stale += m.stale;
        }
        std::printf("samp control %-14s stale=%llu\n", name, static_cast<unsigned long long>(stale));
        test::require(stale > 0, std::string("sampler negative control caught: ") + name);
    }
    // verify catches the bytes control and returns today's result
    SampModel v(3, kFaultSampBytes, true);
    v.run(500);
    test::require(v.stale == 0 && v.units.bad() > 0, "verify: control counted bad, draws use today's sampler");
}

void parse_and_line() {
    test::require(parse(nullptr) == Mode::off && parse("0") == Mode::off && parse("1") == Mode::on &&
                      parse("verify") == Mode::verify && parse("profile") == Mode::off,
                  "word values");
    test::require(parse_faults("desc,norefresh,noreset") ==
                      (uint32_t{drawpkt::kTexFaultDesc} | kFaultNoRefresh | kFaultNoReset) &&
                      parse_faults(nullptr) == 0 && parse_faults("samp") == kFaultSampBytes,
                  "fault list");
    Stats s;
    s.tex.lookups = 900, s.tex.hit = 600, s.tex.miss_new = 30, s.tex.miss_key = 150, s.tex.miss_epoch = 3;
    s.tex.uncache = 117, s.samp.lookups = 600, s.samp.hit = 450, s.samp.uncache = 6, s.resets = 30;
    const std::string line = State<MEntry>::format(s, 300, 300.0, Mode::verify, 12, 0);
    std::printf("%s\n", line.c_str());
    test::require(line == "dtex: swap=300 mode=verify tex look/f=3.0 hit/f=2.0 hit%=66.7 miss/f(new=0.1 key=0.5 "
                          "epoch=0.0) uncache/f=0.4 | samp look/f=2.0 hit/f=1.5 hit%=75.0 uncache/f=0.0 | "
                          "resets/f=0.1 checked=12 bad=0",
                  "line format");
}

}  // namespace

int main() {
    parse_and_line();
    tex_lockstep();
    tex_negative_controls();
    samp_lockstep();
    samp_negative_controls();
    std::puts("draw_delta_tex_test OK");
    return 0;
}
