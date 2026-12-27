// nxdrawpkt NWIIU_NX_DRAW_PACKET=1|verify (runtime/draw_packet.h), synthetic data:
//  - the packet table (claim, sweep at the cap) and CountedMap (the epochs of slot 2);
//  - sites: the guest publishes {recording, command index} per replayed command, 0 outside a replay, restored
//    after a nested call, a new recording gets a new id;
//  - slot 1 (shader): ShaderMemo handles against the uncached hash and a plain memo in a random model (notified
//    program writes, un-notified descriptor / fetch rewrites, invalidates, unknown generations, refused spans),
//    every draw compared with what the same memo returns without packets,
//    and one negative control per check of handle_hit (each must produce a stale result the model catches);
//  - slot 2 (textures): drawpkt::tex_slot against a renderer-shaped model of gpu_sampled_texture in lockstep
//    (fast and verify), and one negative control per rule (descriptor bytes, epoch, shared image, torn copy,
//    dim, refresh on hit);
//  - slot 3 (geometry): drawpkt::geom_slot against a model of prep_lookup (content key, blacklist, admission table,
//    records with span signatures, renderer reads the bytes captured at the command's generation epoch) in
//    lockstep, fast and verify; one negative control per rule (image, index generation, span generations, table
//    epoch, record serial, generation known for the command, torn inputs);
//  - slot 4 (pipeline): drawpkt::pipe_slot against an only-growing pipeline map, its key control, and the contract
//    control (a map that replaces a value breaks it).
//  - nxdrawalloc NWIIU_NX_RENDER_ARENA=1: geom_slot with GeomReuse gives the same results, counters and stored
//    packets as without over the random geometry model (fast and verify), and allocates less per draw; the table
//    with payload recycling claims / finds / sweeps exactly like without, a recycled payload equals Payload{} in
//    value, and the recycling pool never holds more than the capacity.
// Allocation counting: this binary replaces the global operator new and counts calls per thread.
#undef NDEBUG
#include "runtime/cafe_runtime.h"
#include "runtime/draw_packet.h"
#include "runtime/execution_image.h"
#include "runtime/gx2_draw_prep.h"
#include "runtime/gx2_runtime.h"
#include "runtime/write_gen.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <deque>
#include <map>
#include <memory>
#include <new>
#include <tuple>
#include <random>
#include <set>
#include <unordered_map>
#include <span>
#include <string>
#include <vector>

namespace {
thread_local uint64_t t_news = 0;
}
void* operator new(std::size_t n) {
    ++t_news;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {
using namespace nwii::runtime;
using namespace nwii::runtime::drawprep;

// ---- table ------------------------------------------------------------------------------------------------------
struct P {
    int v{};
};

void table() {
    drawpkt::Table<P> t;
    bool fresh = false;
    test::require(t.find_or_claim(5, 1, fresh) == nullptr, "unconfigured = off");
    t.configure(16);
    test::require(t.capacity() == 16 && t.find_or_claim(0, 1, fresh) == nullptr, "key 0 is no site");
    for (uint64_t k = 1; k <= 16; ++k) {
        auto* e = t.find_or_claim(k << 24, 1, fresh);
        test::require(e != nullptr && fresh && e->p.v == 0, "claim");
        e->p.v = static_cast<int>(k);
    }
    auto* again = t.find_or_claim(3u << 24, 1, fresh);
    test::require(again != nullptr && !fresh && again->p.v == 3, "found again, payload kept");
    // full; a new key at swap 5 sweeps everything older than 2 swaps
    auto* e = t.find_or_claim(99, 5, fresh);
    test::require(e != nullptr && fresh && t.size() == 1 && t.sweeps() == 1, "sweep frees old entries");
    for (uint64_t k = 1; k < 16; ++k) t.find_or_claim(k << 24, 10, fresh);
    t.find_or_claim(99, 10, fresh);
    test::require(t.size() == 16, "full of recent entries");
    e = t.find_or_claim(1234, 10, fresh);
    test::require(e != nullptr && fresh && t.size() == 1 && t.sweeps() == 2, "nothing old: cleared");
    t.clear();
    test::require(t.size() == 0 && t.find_or_claim(1234, 11, fresh) != nullptr && fresh, "clear");

    drawpkt::Site a{7, 3, true}, b{7, 4, false}, c{8, 3, false}, none{0, 3, false};
    test::require(a.key() != b.key() && a.key() != c.key() && none.key() == 0 && a.key() != 0, "site keys");
    test::require(drawpkt::parse_mode("1") == drawpkt::Mode::fast &&
                      drawpkt::parse_mode("verify") == drawpkt::Mode::verify &&
                      drawpkt::parse_mode("profile") == drawpkt::Mode::off &&
                      drawpkt::parse_mode(nullptr) == drawpkt::Mode::off && drawpkt::parse_mode("0") == drawpkt::Mode::off,
                  "modes");
    drawpkt::Stats now, last;
    now.draws = 600, now.site = 300, now.shader.lookups = 300, now.shader.hit = 150, now.tex.bad = 2;
    const std::string line = drawpkt::report(now, last, 300, 300, 5, 4096, 0);
    test::require(line.find("pkt: swap=300 draws/f=2.0 site/f=1.0") == 0 && line.find("hit%=50.0") != std::string::npos &&
                      line.find("bad=2") != std::string::npos,
                  "report line");
}

void counted_map() {
    drawpkt::CountedMap<std::map<int, int>> m;
    m.emplace(1, 1);
    m.emplace(1, 2);
    m.try_emplace(2, 2);
    m.try_emplace(2, 3);
    m[3] = 3;
    m[3] = 4;
    m.insert({4, 4});
    m.insert({4, 5});
    test::require(m.inserts() == 4 && m.erases() == 0 && m.size() == 4 && m.at(1) == 1 && m.at(3) == 4, "inserts");
    m.erase(1);
    m.erase(m.find(2));
    test::require(m.erases() == 2 && m.inserts() == 4, "erases");
    const std::map<int, int>& base = m;  // still a std::map for code that takes one
    test::require(base.size() == 2, "is-a std::map");
    m.clear();
    test::require(m.erases() == 3 && m.inserts() == 5 && m.empty(), "clear counts both");
}

// ---- sites --------------------------------------------------------------------------------------------------------
enum : uint32_t { Begin, End, Call, PixelTexture, DrawEx, UniformReg };
constexpr std::array<const char*, 6> kNames{"GX2BeginDisplayListEx", "GX2EndDisplayList", "GX2CallDisplayList",
                                            "GX2SetPixelTexture", "GX2DrawEx", "GX2SetVertexUniformReg"};
constexpr uint32_t kReturn = 0x02000000, kData = 0x10000000, kList = 0x30000000;

struct Fixture {
    ExecutionImage image;
    std::unique_ptr<CafeRuntime> runtime;
    std::unique_ptr<Executor> executor;
    std::vector<drawpkt::Site> sites;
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
            if (event == Gx2Event::draw) static_cast<Fixture*>(context)->sites.push_back(drawpkt::t_site);
        });
    }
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
    uint32_t record(uint32_t list, std::initializer_list<uint32_t> body, uint32_t nested = kList) {
        issue(Begin, {list, 0x1000, 0});
        for (const uint32_t id : body) {
            if (id == UniformReg) issue(UniformReg, {0, 4, kData + 0x400});
            else if (id == DrawEx) issue(DrawEx, {4, 3, 0, 1});
            else if (id == Call) issue(Call, {nested, 0x1000});
            else issue(id, {kData, 0});
        }
        return issue(End, {list});  // the list's size
    }
    void call(uint32_t list) { issue(Call, {list, 0x1000}); }
};

void sites() {
    Fixture f;
    f.record(kList, {UniformReg, DrawEx, UniformReg, DrawEx});
    f.call(kList);
    f.call(kList);
    test::require(f.sites.size() == 4, "4 draws");
    test::require(f.sites[0].rec_id != 0 && f.sites[0].index == 1 && f.sites[1].index == 3 &&
                      f.sites[0].rec_id == f.sites[1].rec_id,
                  "site = recording + command index");
    test::require(f.sites[2].key() == f.sites[0].key() && f.sites[3].key() == f.sites[1].key(), "same site per call");
    test::require(f.sites[3].stable, "second replay of an unchanged list took the memo skip");
    test::require(drawpkt::t_site.key() == 0, "no site outside a replay");
    f.issue(DrawEx, {4, 3, 0, 1});
    test::require(f.sites.back().key() == 0, "an immediate draw has no site");
    // re-recorded: a new identity
    const uint64_t old = f.sites[0].rec_id;
    f.record(kList, {UniformReg, DrawEx, UniformReg, DrawEx});
    f.call(kList);
    test::require(f.sites.back().rec_id != old && f.sites.back().rec_id != 0, "a new recording, a new id");
    // nested: the parent's site comes back after the child's draws
    const uint64_t child = f.sites.back().rec_id;
    f.sites.clear();
    f.record(kList + 0x2000, {DrawEx, Call, DrawEx});
    f.call(kList + 0x2000);
    test::require(f.sites.size() == 4, "parent 2 + child 2 draws");
    const uint64_t parent = f.sites[0].rec_id;
    test::require(parent != child && f.sites[0].index == 0 && f.sites[1].rec_id == child &&
                      f.sites[2].rec_id == child && f.sites[3].rec_id == parent && f.sites[3].index == 2,
                  "nested call restores the parent's site");
    test::require(drawpkt::t_site.key() == 0, "restored to none at the end");
}

void sites_off() {
    ::unsetenv("NWIIU_NX_DRAW_PACKET");
    Fixture f;
    f.record(kList, {DrawEx});
    f.call(kList);
    test::require(f.sites.size() == 1 && f.sites[0].key() == 0, "off: no site published");
    ::setenv("NWIIU_NX_DRAW_PACKET", "1", 1);
}

// nxpktcache NWIIU_NX_PKT_STABLE=site: per-frame lists re-recorded at one address, or recorded into a rotating ring
// and copied onto a fixed address, keep their packet identity; other addresses keep theirs. A pipeline slot model
// (the result = a pure function of the draw's state, as every slot's contract) runs on the published keys: every
// result served by a packet equals the fresh one, byte for byte, in both modes; only the stable keys hit.
struct SiteRun {
    uint64_t draws{}, hits{}, wrong{};
    std::set<uint64_t> keys;
};
SiteRun site_frames(bool stable) {
    if (stable) ::setenv("NWIIU_NX_PKT_STABLE", "site", 1);
    else ::unsetenv("NWIIU_NX_PKT_STABLE");
    Fixture f;
    constexpr uint32_t kFixed = kList + 0x6000, kRing = kList + 0x1000;
    using Key = std::array<uint32_t, 2>;
    struct Pipe {
        Key key;
    };
    std::deque<Pipe> made;  // stable addresses, like the pipeline map
    std::map<Key, Pipe*> pipes;
    drawpkt::Table<drawpkt::PipeEntry<Key, Pipe>> table;
    table.configure(64);
    drawpkt::SlotStats st;
    SiteRun out;
    for (uint32_t frame = 0; frame < 24; ++frame) {
        f.sites.clear();
        // per-frame list at one address (scene), and one recorded in a 3-deep ring then copied onto kFixed (HUD)
        f.record(kList, {UniformReg, DrawEx, UniformReg, DrawEx});
        const uint32_t ring = kRing + (frame % 3) * 0x1000;
        const uint32_t size = f.record(ring, {DrawEx, DrawEx, DrawEx});
        test::require(size != 0, "End returns the list size");
        std::vector<uint8_t> bytes(size);
        f.image.memory.read_bytes(ring, bytes, 0);
        f.image.memory.write_bytes(kFixed, bytes, 0);
        f.runtime->gx2().on_guest_copy(kFixed, ring, size);
        f.call(kList);
        f.call(kFixed);
        test::require(f.sites.size() == 5, "5 draws per frame");
        for (size_t i = 0; i < f.sites.size(); ++i) {
            const auto& site = f.sites[i];
            // the draw's state: draw i of the frame, the HUD's last draw changes every 4th frame
            const Key k{static_cast<uint32_t>(i), i == 4 ? frame / 4 : 0u};
            const auto full = [&]() -> Pipe* {
                auto [it, fresh] = pipes.try_emplace(k, nullptr);
                if (fresh) it->second = &made.emplace_back(Pipe{k});
                return it->second;
            };
            bool claimed = false;
            auto* e = table.find_or_claim(site.key(), frame + 1, claimed);
            test::require(e != nullptr, "every replayed draw has a site");
            out.keys.insert(site.key());
            const uint64_t hits0 = st.hit;
            Pipe* got = drawpkt::pipe_slot(e->p, k, st, false, full, [] {}, [] {});
            out.hits += st.hit - hits0;
            out.wrong += got != full() || got->key != k;
            ++out.draws;
        }
    }
    ::unsetenv("NWIIU_NX_PKT_STABLE");
    return out;
}

void sites_stable() {
    const SiteRun old = site_frames(false), now = site_frames(true);
    std::printf("stable sites: old hits=%llu keys=%zu | stable hits=%llu keys=%zu (draws=%llu)\n",
                static_cast<unsigned long long>(old.hits), old.keys.size(), static_cast<unsigned long long>(now.hits),
                now.keys.size(), static_cast<unsigned long long>(now.draws));
    test::require(old.wrong == 0 && now.wrong == 0, "packets serve the fresh result in both modes");
    test::require(old.hits == 0 && old.keys.size() == 24 * 5, "today: a new identity per recording / copy");
    test::require(now.keys.size() == 5, "stable: one identity per (list address, command)");
    // misses: the first frame (5) + the HUD's changed state every 4th frame (5)
    test::require(now.hits == now.draws - 10, "stable: every unchanged draw hits");
    // a different address keeps its own identity; a nested call still restores the parent
    ::setenv("NWIIU_NX_PKT_STABLE", "1", 1);
    Fixture f;
    f.record(kList, {DrawEx});
    f.record(kList + 0x2000, {DrawEx});
    f.call(kList);
    f.call(kList + 0x2000);
    test::require(f.sites.size() == 2 && f.sites[0].key() != f.sites[1].key(), "other address, other identity");
    f.record(kList + 0x4000, {DrawEx, Call, DrawEx}, kList);
    f.sites.clear();
    f.call(kList + 0x4000);
    f.record(kList + 0x4000, {DrawEx, Call, DrawEx}, kList);
    f.call(kList + 0x4000);
    test::require(f.sites.size() == 6 && f.sites[0].key() == f.sites[3].key() && f.sites[1].key() == f.sites[4].key() &&
                      f.sites[2].key() == f.sites[5].key() && f.sites[2].key() != f.sites[1].key(),
                  "re-recorded parent keeps its sites, the child its own");
    ::unsetenv("NWIIU_NX_PKT_STABLE");
    test::require(drawpkt::parse_stable("1") == 3 && drawpkt::parse_stable("site") == drawpkt::kStableSite &&
                      drawpkt::parse_stable("shader") == drawpkt::kStableShader && drawpkt::parse_stable("0") == 0 &&
                      drawpkt::parse_stable(nullptr) == 0,
                  "word values");
}

// ---- slot 1: ShaderMemo handles --------------------------------------------------------------------------------
struct Mem {
    std::vector<uint8_t> ram = std::vector<uint8_t>(1u << 20);
    uint32_t refuse_lo{}, refuse_hi{};  // a captured piece / a page not fast-readable
    void read_bytes(uint32_t a, std::span<uint8_t> out, uint32_t) const {
        std::copy_n(ram.begin() + a, out.size(), out.begin());
    }
    const uint8_t* live_span(uint32_t a, uint64_t n) const {
        if (n == 0 || a + n > ram.size() || (a < refuse_hi && a + n > refuse_lo)) return nullptr;
        return ram.data() + a;
    }
    uint32_t read32(uint32_t a, uint32_t) const {
        return (uint32_t{ram[a]} << 24) | (uint32_t{ram[a + 1]} << 16) | (uint32_t{ram[a + 2]} << 8) | ram[a + 3];
    }
    void write32(uint32_t a, uint32_t v) {
        ram[a] = uint8_t(v >> 24), ram[a + 1] = uint8_t(v >> 16), ram[a + 2] = uint8_t(v >> 8), ram[a + 3] = uint8_t(v);
    }
    const uint8_t* shader_bytes(uint32_t, uint64_t) const { return nullptr; }
};

struct Program {
    uint32_t desc, data, bytes;
    const ShaderLayout* layout;
};

struct Model {
    Mem mem;
    wgen::Map map;
    wgen::KindCounters counters, counters2;
    ShaderMemo memo, plain;  // plain = the same memo without packets (reference)
    std::mt19937 rng;
    std::vector<Program> programs;
    std::vector<ShaderTriple> sites;
    struct Packet {
        bool valid{};
        ShaderTriple t{};
        ShaderMemo::Handle h;
        uint64_t combined{};
    };
    std::vector<Packet> packets;
    uint64_t hits{}, misses{}, stale{}, refills{}, steps{}, exact{};
    bool stable{};  // nxpktcache: handle_hit_stable
    bool churn{};   // nxpktcache: other programs come and go (inserts / rehashes of other entries)
    uint32_t churn_n{};
    explicit Model(uint32_t seed, uint32_t faults, bool stable_ = false, bool churn_ = false)
        : stable(stable_), churn(churn_), rng(seed) {
        memo.set_gen(&map, true, false, &counters);
        memo.set_bulk(true);
        plain.set_gen(&map, true, false, &counters2);
        plain.set_bulk(true);
        memo.set_handle_faults_for_test(faults);
        // 2 vs, 2 ps, 2 fs programs; data areas apart from descriptors
        const ShaderLayout* layouts[3] = {&vs_layout, &ps_layout, &fs_layout};
        for (uint32_t k = 0; k < 3; ++k)
            for (uint32_t i = 0; i < 2; ++i) {
                const uint32_t desc = 0x1000 + (k * 2 + i) * 0x200;
                const uint32_t data = 0x40000 + (k * 2 + i) * 0x8000;
                const uint32_t bytes = k == 2 ? 0x40 : 0x400 + 0x100 * i;
                programs.push_back({desc, data, bytes, layouts[k]});
                fill(programs.back());
            }
        sites = {{programs[0].desc, programs[2].desc, programs[4].desc},
                 {programs[0].desc, programs[3].desc, programs[4].desc},
                 {programs[1].desc, programs[2].desc, programs[5].desc}};
        packets.resize(sites.size());
    }
    void fill(const Program& p) {
        for (uint32_t i = 0; i < p.layout->regs_bytes; i += 4) mem.write32(p.desc + i, rng());
        mem.write32(p.desc + p.layout->size_offset, p.bytes);
        mem.write32(p.desc + p.layout->data_offset, p.data);
        for (uint32_t i = 0; i < p.bytes; i += 4) mem.write32(p.data + i, rng());
    }
    uint32_t pick(uint32_t n) { return static_cast<uint32_t>(rng() % n); }
    void churn_step(uint64_t swap) {
        // a vertex program at one of 32 other descriptors, freshly written: its entry is inserted or rehashed
        Program c{0xC0000 + (churn_n % 32) * 0x200, 0xD0000 + (churn_n % 32) * 0x800, 0x200, &vs_layout};
        ++churn_n;
        fill(c);
        map.bump(c.data, c.bytes, wgen::kSrcDcFlush);
        memo.set_gen_epoch(map.now());
        plain.set_gen_epoch(map.now());
        const ShaderTriple t{c.desc, programs[2].desc, programs[4].desc};
        memo.resolve(mem, t, swap);
        plain.resolve(mem, t, swap);
    }
    void act(bool allow_erase) {
        Program& p = programs[pick(static_cast<uint32_t>(programs.size()))];
        const bool fetch = p.layout == &fs_layout;
        switch (pick(16)) {  // 7 of 16 steps change nothing
        case 0:  // notified program write (vs / ps: DCFlush; fetch: bumped too, the byte memo needs none)
            mem.write32(p.data + 4 * pick(p.bytes / 4), rng());
            map.bump(p.data, p.bytes, wgen::kSrcDcFlush);
            break;
        case 1:  // un-notified descriptor register word
            if (p.layout->regs_bytes != 0) mem.write32(p.desc + 4 * pick(p.layout->regs_bytes / 4), rng());
            break;
        case 2:  // un-notified fetch program rewrite (GX2InitFetchShaderEx-style host writes)
            if (fetch) mem.write32(p.data + 4 * pick(p.bytes / 4), rng());
            break;
        case 3:
            if (!allow_erase) break;
            if (pick(2) == 0) {
                memo.invalidate_range(p.data, p.data + p.bytes);
                plain.invalidate_range(p.data, p.data + p.bytes);
            } else {
                memo.invalidate_all();
                plain.invalidate_all();
            }
            break;
        case 4: {  // a write captured after this command: generation not known for it
            map.bump(p.data, p.bytes, wgen::kSrcDcFlush);
            memo.set_gen_epoch(map.now() - 1);
            plain.set_gen_epoch(map.now() - 1);
            break;
        }
        case 5:
            memo.set_gen_epoch(map.now());
            plain.set_gen_epoch(map.now());
            break;
        case 6:  // a span refused over a program (captured piece / page not fast-readable), or not
            if (pick(2) == 0) mem.refuse_lo = p.data, mem.refuse_hi = p.data + 8;
            else mem.refuse_lo = mem.refuse_hi = 0;
            break;
        case 7: {  // descriptor re-pointed at a fresh program, no notification
            const uint32_t data = 0xA0000 + pick(8) * 0x2000;
            for (uint32_t i = 0; i < p.bytes; i += 4) mem.write32(data + i, rng());
            mem.write32(p.desc + p.layout->data_offset, data);
            p.data = data;
            break;
        }
        default:
            break;
        }
    }
    // One draw of site i through the packet; returns false on a stale result.
    bool draw(size_t i, uint64_t swap) {
        const ShaderTriple t = sites[i];
        Packet& pk = packets[i];
        uint64_t got;
        if (pk.valid && (stable ? memo.handle_hit_stable(mem, pk.h) : memo.handle_hit(mem, pk.h))) {
            got = pk.combined;
            ++hits;
        } else {
            ++misses;
            got = memo.resolve(mem, t, swap);
            uint64_t combined = 0;
            pk.valid = memo.make_handle(t, pk.h, combined);
            if (pk.valid) {
                test::require(combined == got, "a handle made right after resolve() names its hash");
                pk.combined = combined;
                ++refills;
            }
        }
        // The claim: a packet returns what today's memo returns. (The memo itself trusts the once-per-swap
        // fingerprint where a generation is unknown or a span is refused: that is today's contract, not the
        // packet's, so the reference is the plain memo and not the uncached hash.)
        const uint64_t ref = plain.resolve(mem, t, swap);
        exact += ref == shader_combined_hash(mem, t);
        return got == ref;
    }
    void run(uint32_t n, bool allow_erase) {
        for (uint32_t s = 0; s < n; ++s) {
            act(allow_erase);
            if (churn) churn_step(s / 8 + 1);
            for (size_t i = 0; i < sites.size(); ++i)
                for (int r = 0; r < 2; ++r) stale += !draw(i, s / 8 + 1);
            ++steps;
        }
    }
};

void shader_handles() {
    uint64_t hits = 0, misses = 0, refills = 0;
    for (uint32_t seed = 1; seed <= 30; ++seed) {
        Model m(seed, 0);
        m.run(400, true);
        test::require(m.stale == 0, "packets never serve a stale shader hash");
        hits += m.hits, misses += m.misses, refills += m.refills;
    }
    std::printf("shader handles: hits=%llu misses=%llu refills=%llu\n", static_cast<unsigned long long>(hits),
                static_cast<unsigned long long>(misses), static_cast<unsigned long long>(refills));
    test::require(hits > 10000 && refills > 1000, "the model exercises both paths");

    // direct cases
    Model m(77, 0);
    const ShaderTriple t = m.sites[0];
    const uint64_t first = m.memo.resolve(m.mem, t, 1);
    ShaderMemo::Handle h;
    uint64_t combined = 0;
    test::require(m.memo.make_handle(t, h, combined) && combined == first, "handle after resolve");
    test::require(m.memo.handle_hit(m.mem, h), "unchanged = hit");
    m.mem.write32(t.vs + 0x10, 0xDEADBEEF);
    test::require(!m.memo.handle_hit(m.mem, h), "un-notified descriptor rewrite = miss");
    m.memo.resolve(m.mem, t, 1);  // inside the swap the memo trusts its fingerprint (today's rule): no relabel
    test::require(!m.memo.handle_hit(m.mem, h), "still a miss: the stored descriptor copy differs");
    m.memo.resolve(m.mem, t, 2);  // next swap: rehash + relabel
    test::require(!m.memo.handle_hit(m.mem, h), "the rehash relabels: old handle stale (epoch)");
    test::require(m.memo.make_handle(t, h, combined) && m.memo.handle_hit(m.mem, h), "new handle");
    m.mem.write32(m.programs[4].data, 0x12345678);
    test::require(!m.memo.handle_hit(m.mem, h), "fetch program bytes compared");
    m.memo.resolve(m.mem, t, 3);
    test::require(m.memo.make_handle(t, h, combined) && m.memo.handle_hit(m.mem, h), "refilled");
    m.map.bump(m.programs[2].data, 4, wgen::kSrcDcFlush);
    test::require(!m.memo.handle_hit(m.mem, h), "notified program write = miss");
    m.memo.resolve(m.mem, t, 4);
    test::require(m.memo.make_handle(t, h, combined), "labelled again");
    m.memo.set_gen_epoch(m.map.now());
    m.map.bump(0x80000, 4, wgen::kSrcDcFlush);  // unrelated write: the clock moves past this command
    test::require(m.memo.handle_hit(m.mem, h), "unrelated write: still a hit");
    ShaderMemo verify;
    verify.set_gen(&m.map, true, true, &m.counters);
    verify.set_bulk(true);
    verify.resolve(m.mem, t, 1);
    test::require(!verify.make_handle(t, h, combined), "no handles under NX_GEN_VERIFY");
    ShaderMemo nobulk;
    nobulk.set_gen(&m.map, true, false, &m.counters);
    nobulk.resolve(m.mem, t, 1);
    test::require(!nobulk.make_handle(t, h, combined), "no handles without NX_SHADER_BULK");
}

// nxpktcache: handle_hit_stable in the same random model, with and without other programs churning. Never stale;
// with churn the map-wide epoch makes today's handles miss while the stable ones keep hitting.
void shader_stable() {
    uint64_t h_epoch = 0, h_stable = 0, h_stable_quiet = 0;
    for (uint32_t seed = 1; seed <= 30; ++seed) {
        Model a(seed, 0, false, true), b(seed, 0, true, true), c(seed, 0, true, false);
        a.run(400, true);
        b.run(400, true);
        c.run(400, true);
        test::require(a.stale == 0 && b.stale == 0 && c.stale == 0, "stable handles never serve a stale hash");
        h_epoch += a.hits, h_stable += b.hits, h_stable_quiet += c.hits;
    }
    std::printf("shader stable: churn epoch hits=%llu stable hits=%llu | quiet stable hits=%llu\n",
                static_cast<unsigned long long>(h_epoch), static_cast<unsigned long long>(h_stable),
                static_cast<unsigned long long>(h_stable_quiet));
    test::require(2 * h_stable > 3 * h_epoch && h_stable > 10000, "churn: stable handles keep hitting");
    // direct: another entry's insert keeps a stable handle, a rewrite of its own entry does not
    Model m(91, 0);
    const ShaderTriple t = m.sites[0];
    const uint64_t first = m.memo.resolve(m.mem, t, 1);
    ShaderMemo::Handle h;
    uint64_t combined = 0;
    test::require(m.memo.make_handle(t, h, combined) && combined == first, "handle");
    m.churn_step(1);
    test::require(!m.memo.handle_hit(m.mem, h), "today: another program's insert stales the handle");
    test::require(m.memo.handle_hit_stable(m.mem, h) && m.memo.resolve(m.mem, t, 1) == combined,
                  "stable: still a hit, and it is what resolve() returns");
    m.mem.write32(m.programs[0].data, 0x1234);
    m.map.bump(m.programs[0].data, 4, wgen::kSrcDcFlush);
    m.memo.set_gen_epoch(m.map.now());
    m.memo.resolve(m.mem, t, 2);  // rehash + relabel of its own vs entry, in place (no erase)
    test::require(!m.memo.handle_hit_stable(m.mem, h), "own entry rewritten: miss (serial)");
    test::require(m.memo.make_handle(t, h, combined) && m.memo.handle_hit_stable(m.mem, h), "refilled");
    m.memo.invalidate_range(0xC0000, 0xC0200);  // erase of another entry: conservative miss
    test::require(!m.memo.handle_hit_stable(m.mem, h), "erase anywhere: miss (structure epoch)");
    // negative control: without the serial check an in-place rewrite of its own entry goes stale
    uint64_t stale = 0;
    for (uint32_t seed = 1; seed <= 12 && stale == 0; ++seed) {
        Model n(seed, ShaderMemo::kFaultSerial, true, true);
        n.run(400, true);
        stale += n.stale;
    }
    std::printf("negative control serial: stale=%llu\n", static_cast<unsigned long long>(stale));
    test::require(stale > 0, "a skipped serial check is caught by the model");
}

// Each check of handle_hit, skipped, must let a stale hash through in the model (the model can see it).
void shader_negative_controls() {
    const struct {
        uint32_t fault;
        const char* name;
        bool erase;
    } controls[] = {{ShaderMemo::kFaultEpoch, "epoch", false},
                    {ShaderMemo::kFaultGen, "generation", true},
                    {ShaderMemo::kFaultDesc, "descriptor bytes", true},
                    {ShaderMemo::kFaultFetch, "fetch bytes", true}};
    for (const auto& c : controls) {
        uint64_t stale = 0;
        for (uint32_t seed = 1; seed <= 12 && stale == 0; ++seed) {
            Model m(seed, c.fault);
            // the epoch control may not erase entries: a handle would point at freed memory
            m.run(400, c.erase);
            stale += m.stale;
        }
        std::printf("negative control %s: stale=%llu\n", c.name, static_cast<unsigned long long>(stale));
        test::require(stale > 0, "a skipped check is caught by the model");
    }
}
// ---- slot 2: texture slot model ----------------------------------------------------------------------------------
// A renderer-shaped model of gpu_sampled_texture's dependencies: colour targets / surface-cache entries (with a
// validity flag that flips without an insert) / depth targets by image, layered textures for dim != 1, an RT_MIP
// sampler, and the decoded-texture map with content refresh. Two rigs run the same events in lockstep: A through
// drawpkt::tex_slot, B through today's path. Every result (handle, uploaded version, source) must match.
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

// nxtexkey: a GPU depth target (handle 3000 + v); a pending clear is applied by the first sample (slow or hit) and
// shows in the result's version (clears), so a hit that skips it is a wrong result the model sees.
struct MDepth {
    int v{};
    uint32_t pending{}, clears{};
    MTex tex{};  // the target's texture object as last sampled (the stored pointer of a depth outcome)
    MDepth(int x) : v(x) {}
    MTex& sample(bool clear) {
        if (pending != 0 && clear) pending = 0, ++clears;
        tex = {3000 + v, clears};
        return tex;
    }
};
struct Rig {
    std::vector<uint8_t> ram = std::vector<uint8_t>(1u << 16);
    drawpkt::CountedMap<std::map<uint32_t, int>> targets;
    drawpkt::CountedMap<std::map<uint32_t, MDepth>> depth;
    drawpkt::CountedMap<std::map<uint32_t, bool>> surf;  // value = gpu_valid
    drawpkt::CountedMap<std::map<MKey, MTex>> textures;
    std::map<uint32_t, uint32_t> content;  // image -> guest content version
    std::map<uint32_t, int> layered;
    std::map<uint32_t, bool> array_flag;
    int next_handle{1};
    uint32_t depth_image{}, swap_no{1};
    bool rt_mip{true}, refuse{}, refresh_on_hit{true};
    uint32_t torn_image{};  // != 0: the next slow lookup sees the image word rewritten (guest write in between)
    uint32_t torn_desc{};
    MSrc last{};
    uint64_t mismatches{};
    // nxtexkey: offer sampled-depth outcomes to the slot (the renderer does with the word on + depth fix);
    // addr_dependent = negative control, the static path keys on the descriptor ADDRESS (the byte key's premise
    // broken); depth_hit_no_clear = negative control, a depth hit skips the pending clear
    bool offer_depth{}, addr_dependent{}, depth_hit_no_clear{};
    uint64_t slow_calls{};
    uint32_t be32(uint32_t a) const {
        return uint32_t{ram[a]} << 24 | uint32_t{ram[a + 1]} << 16 | uint32_t{ram[a + 2]} << 8 | ram[a + 3];
    }
    void w32(uint32_t a, uint32_t v) {
        ram[a] = uint8_t(v >> 24), ram[a + 1] = uint8_t(v >> 16), ram[a + 2] = uint8_t(v >> 8), ram[a + 3] = uint8_t(v);
    }
    // R interface
    const uint8_t* desc_bytes(uint32_t d) const { return refuse ? nullptr : ram.data() + d; }
    const uint8_t* sampler_bytes(uint32_t a) const { return ram.data() + a; }
    bool need_sampler(uint32_t a) const { return rt_mip && a != 0; }
    uint64_t tex_epoch() const {
        return targets.inserts() + depth.inserts() + depth.erases() + surf.inserts() + textures.erases();
    }
    uint32_t depth_image_now() const { return depth_image; }
    uint32_t image_of(const MValue& v) const { return v.image; }
    bool image_shared(uint32_t image, bool depth_kind = false) const {
        return targets.count(image) != 0 || surf.count(image) != 0 || (!depth_kind && depth.count(image) != 0);
    }
    uint64_t swap() const { return swap_no; }
    MSrc last_src() const { return last; }
    static bool same(const MTex& a, const MTex& b) { return a == b; }
    void mismatch(uint32_t, uint32_t, bool) { ++mismatches; }
    void refresh(MTex& t, uint32_t image) {
        const uint32_t v = content[image];
        if (t.version != v) t.version = v;  // re-upload in place
    }
    MTex slow(uint32_t d, uint32_t sampler, MProbe& probe) {
        ++slow_calls;
        if (torn_image != 0 && d == torn_desc) {  // the guest rewrites the descriptor while the lookup runs
            w32(d + 4, torn_image);
            torn_image = 0;
        }
        const uint32_t dim = be32(d);
        MValue v{be32(d + 4), be32(d + 8)};
        // dim != 1 takes the layered path only while a per-image flag says so (like the depth-array sources'
        // "written" state, which changes without any insert); otherwise it falls through to the plain path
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
            MDepth& de = t->second;
            const MTex out = de.sample(true);
            if (offer_depth && v.image != depth_image) probe = {true, &de.tex, {}, v, MSrc::depth, true, &de};
            return out;
        }
        if (need_sampler(sampler) && (ram[sampler] & 1) != 0) {
            if (const auto t = targets.find(v.image + 0x1000); t != targets.end()) {
                last = MSrc::rt;
                return {4000 + t->second, 0};
            }
        }
        last = MSrc::stat;
        const MKey key{v.image, addr_dependent ? v.format ^ d : v.format};
        if (const auto t = textures.find(key); t != textures.end()) {
            probe = {true, &t->second, key, v, MSrc::stat};
            refresh(t->second, v.image);
            return t->second;
        }
        auto& created = textures.emplace(key, MTex{next_handle++, content[v.image]}).first->second;
        return created;
    }
    MTex hit(MEntry& e) {
        if (e.depth) {
            last = MSrc::depth;
            return static_cast<MDepth*>(e.aux)->sample(!depth_hit_no_clear);
        }
        e.stamp = swap_no;
        if (refresh_on_hit) refresh(*e.tex, e.value.image);
        last = e.src;
        return *e.tex;
    }
};
// R adapter (Rig names its depth accessor apart from the field)
struct RigSide {
    Rig& r;
    const uint8_t* desc_bytes(uint32_t d) const { return r.desc_bytes(d); }
    const uint8_t* sampler_bytes(uint32_t a) const { return r.sampler_bytes(a); }
    bool need_sampler(uint32_t a) const { return r.need_sampler(a); }
    uint64_t tex_epoch() const { return r.tex_epoch(); }
    uint32_t depth_image() const { return r.depth_image_now(); }
    uint32_t image_of(const MValue& v) const { return v.image; }
    bool image_shared(uint32_t i, bool depth_kind) const { return r.image_shared(i, depth_kind); }
    uint64_t swap() const { return r.swap(); }
    MSrc last_src() const { return r.last_src(); }
    static bool same(const MTex& a, const MTex& b) { return a == b; }
    void mismatch(uint32_t d, uint32_t s, bool t) { r.mismatch(d, s, t); }
    MTex slow(uint32_t d, uint32_t s, MProbe& p) { return r.slow(d, s, p); }
    MTex hit(MEntry& e) { return r.hit(e); }
};

struct TexModel {
    Rig a, b;  // a = packets, b = today's path
    std::mt19937 rng;
    std::vector<std::vector<MEntry>> packets;
    drawpkt::SlotStats st;
    uint32_t faults;
    bool verify;
    uint64_t stale{};
    // nxtexkey: the byte key mode of rig A, and per descriptor / sampler whether draws read it at its alias address
    // (the guest copied it to a new address: the bytes the copy took, later writes go to the original only)
    drawpkt::ByteKey bytekey{drawpkt::ByteKey::off};
    std::array<bool, 6> desc_alias{};
    std::array<bool, 4> samp_alias{};
    static constexpr uint32_t kDescs = 6, kDesc0 = 0x100, kSampler0 = 0x2000, kAlias0 = 0x8000, kSampAlias0 = 0x3000;
    // images 0-2 may become targets / surface-cache entries / depth targets, 3-7 stay plain textures
    static constexpr uint32_t kImages[] = {0x10000, 0x20000, 0x30000, 0x40000, 0x50000, 0x60000, 0x70000, 0x80000};
    TexModel(uint32_t seed, uint32_t f, bool v, bool refresh = true, drawpkt::ByteKey bk = drawpkt::ByteKey::off)
        : rng(seed), faults(f), verify(v), bytekey(bk) {
        a.refresh_on_hit = refresh;
        a.offer_depth = bk != drawpkt::ByteKey::off;
        for (uint32_t i = 0; i < kDescs; ++i) {
            const uint32_t d = kDesc0 + i * 0x100;
            both([&](Rig& r) {
                r.w32(d, 1);
                r.w32(d + 4, kImages[i + 2]);
                r.w32(d + 8, 0x1A);
                for (uint32_t o = 12; o < drawpkt::kTexDescBytes; o += 4) r.w32(d + o, i * 977 + o);
            });
        }
        packets.resize(4);
    }
    template <class F>
    void both(F&& f) {
        f(a);
        f(b);
    }
    uint32_t pick(uint32_t n) { return static_cast<uint32_t>(rng() % n); }
    void act() {  // every random draw happens here, outside both(): the rigs see the same event
        both([](Rig& r) { r.refuse = false; });
        const uint32_t d = kDesc0 + pick(kDescs) * 0x100;
        const uint32_t image = kImages[pick(8)];
        const uint32_t shared = kImages[pick(3)];
        const uint32_t x = static_cast<uint32_t>(rng());
        switch (pick(bytekey != drawpkt::ByteKey::off || a.addr_dependent ? 26 : 24)) {
        case 0: both([&](Rig& r) { r.w32(d + 4, image); }); break;               // descriptor re-pointed (no notify)
        case 1: both([&](Rig& r) { r.w32(d + 0x40, x); }); break;                // other descriptor word
        case 2: both([&](Rig& r) { r.w32(d, x % 3 == 0 ? 2 : 1); }); break;       // dim
        case 3: both([&](Rig& r) { ++r.content[image]; }); break;                 // notified content write
        case 4: both([&](Rig& r) { r.targets.try_emplace(shared, int(x % 7)); }); break;  // a render target appears
        case 5: both([&](Rig& r) { r.targets.erase(shared); }); break;
        case 6: both([&](Rig& r) { r.surf.try_emplace(shared, false); }); break;  // surface-cache entry, not valid
        case 7: both([&](Rig& r) { if (auto it = r.surf.find(shared); it != r.surf.end()) it->second = !it->second; }); break;
        case 8: both([&](Rig& r) { r.depth.try_emplace(shared, int(x % 5)); }); break;
        case 9: both([&](Rig& r) { r.depth.erase(shared); }); break;
        case 10: both([&](Rig& r) {  // texture evicted (budget sweep)
            for (auto it = r.textures.begin(); it != r.textures.end(); ++it)
                if (it->first.first == image) { r.textures.erase(it); break; }
        }); break;
        case 11: both([&](Rig& r) { r.ram[kSampler0 + (x % 4) * 16] ^= 1; }); break;  // sampler LOD bit
        case 12: both([&](Rig& r) { r.targets.try_emplace(shared + 0x1000, 1); }); break;  // a mip level target
        case 13: both([&](Rig& r) { r.depth_image = x % 2 ? shared : 0; }); break;
        case 14: both([&](Rig& r) { r.refuse = true; }); break;  // for this step only
        case 16: both([&](Rig& r) { ++r.swap_no; }); break;
        case 17: both([&](Rig& r) { r.surf.erase(shared); }); break;
        case 18: both([&](Rig& r) { r.array_flag[image] = !r.array_flag[image]; }); break;
        // nxtexkey events (inert unless the byte key / depth offer is on: rig B reads the same addresses)
        case 19: both([&](Rig& r) {  // a pending clear on a depth target (no insert)
            if (auto it = r.depth.find(shared); it != r.depth.end()) it->second.pending = 1;
        }); break;
        case 20: {  // descriptor copied to its alias address (equal bytes, new address), or back to the original
            const uint32_t i = (d - kDesc0) / 0x100;
            desc_alias[i] = !desc_alias[i];
            if (desc_alias[i])
                both([&](Rig& r) { std::memcpy(&r.ram[kAlias0 + i * 0x100], &r.ram[d], drawpkt::kTexDescBytes); });
            break;
        }
        case 21: both([&](Rig& r) { r.w32(kAlias0 + ((d - kDesc0) / 0x100) * 0x100 + 4, image); }); break;  // alias re-pointed
        case 22: {  // sampler copied to its alias address, or back
            const uint32_t j = x % 4;
            samp_alias[j] = !samp_alias[j];
            if (samp_alias[j]) both([&](Rig& r) { std::memcpy(&r.ram[kSampAlias0 + j * 16], &r.ram[kSampler0 + j * 16], 8); });
            break;
        }
        case 23: both([&](Rig& r) { r.ram[kSampAlias0 + (x % 4) * 16] ^= 1; }); break;  // alias sampler LOD bit
        default: break;
        }
    }
    void draw() {
        for (uint32_t site = 0; site < packets.size(); ++site)
            for (uint32_t slot = 0; slot < 3; ++slot) {
                const uint32_t i = (site + slot) % kDescs, j = (site + slot) % 4;
                const uint32_t d = desc_alias[i] ? kAlias0 + i * 0x100 : kDesc0 + i * 0x100;
                const uint32_t sampler = slot == 2 ? 0 : samp_alias[j] ? kSampAlias0 + j * 16 : kSampler0 + j * 16;
                RigSide side{a};
                const MTex got = drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packets[site], 32 + slot, d, sampler,
                                                                            st, verify, faults, bytekey);
                MProbe ignore;
                const MTex ref = b.slow(d, sampler, ignore);
                stale += !(got == ref) || a.last != b.last;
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

void tex_slots() {
    drawpkt::SlotStats total;
    for (uint32_t seed = 1; seed <= 30; ++seed)
        for (const bool verify : {false, true}) {
            TexModel m(seed, 0, verify);
            m.run(400);
            test::require(m.stale == 0, "texture packets match today's path");
            test::require(m.st.bad == 0 && m.a.mismatches == 0, "verify finds nothing");
            total.lookups += m.st.lookups, total.hit += m.st.hit, total.miss_key += m.st.miss_key;
            total.miss_epoch += m.st.miss_epoch, total.uncache += m.st.uncache, total.checked += m.st.checked;
        }
    std::printf("tex slots: lookups=%llu hit=%llu miss_key=%llu miss_epoch=%llu uncache=%llu checked=%llu\n",
                static_cast<unsigned long long>(total.lookups), static_cast<unsigned long long>(total.hit),
                static_cast<unsigned long long>(total.miss_key), static_cast<unsigned long long>(total.miss_epoch),
                static_cast<unsigned long long>(total.uncache), static_cast<unsigned long long>(total.checked));
    test::require(total.hit > total.lookups / 3 && total.miss_epoch > 0 && total.miss_key > 0 && total.uncache > 0,
                  "the model exercises hits and every miss reason");
}

// A guest write between the "before" copy and the lookup's own read (live descriptor): not stored. The write
// timing is per rig, so this one is a fixed schedule instead of the lockstep model.
void tex_torn() {
    for (const uint32_t faults : {0u, uint32_t{drawpkt::kTexFaultTorn}}) {
        Rig r;
        RigSide side{r};
        std::vector<MEntry> packet;
        drawpkt::SlotStats st;
        const uint32_t d = 0x100;
        r.w32(d, 1);
        r.w32(d + 4, 0x10000);
        r.w32(d + 8, 0x1A);
        MProbe ignore;
        r.slow(d, 0, ignore);  // both textures exist (the found path is the only stored one)
        r.w32(d + 4, 0x20000);
        r.slow(d, 0, ignore);
        r.w32(d + 4, 0x10000);
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d, 0, st, false, faults);  // stored for 0x10000
        r.torn_image = 0x20000, r.torn_desc = d;
        packet[0].valid = false;  // force the next draw through the slow path
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d, 0, st, false, faults);  // reads 0x20000
        r.w32(d + 4, 0x10000);  // the guest writes the old bytes back
        const MTex got = drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d, 0, st, false, faults);
        const MTex want = r.slow(d, 0, ignore);
        std::printf("tex torn faults=%u: %s\n", faults, got == want ? "ok" : "stale");
        test::require((got == want) == (faults == 0), "torn copy: not stored (control: stale)");
    }
}

// nxsofast step 0: uncache(probe) counted by the slow path's source; key(addr) misses with equal bytes counted.
void tex_step0_counters() {
    Rig r;
    RigSide side{r};
    std::vector<MEntry> packet;
    drawpkt::SlotStats st;
    const uint32_t d1 = 0x100, d2 = 0x300, d3 = 0x500;
    for (const uint32_t d : {d1, d2, d3}) {
        r.w32(d, 1);
        r.w32(d + 4, 0x10000);
        r.w32(d + 8, 0x1A);
        for (uint32_t o = 12; o < drawpkt::kTexDescBytes; o += 4) r.w32(d + o, o * 3);
    }
    r.w32(d3 + 0x40, 0xABCD);  // d3: same image, other bytes
    MProbe ignore;
    r.slow(d1, 0, ignore);  // the texture exists: the found path stores it
    drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d1, 0, st, false);  // stored (d1)
    drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d2, 0, st, false);  // key(addr), same bytes
    drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d3, 0, st, false);  // key(addr), bytes differ
    test::require(st.key_why[drawpkt::kTexKeyAddr] == 2, "two address misses");
    test::require(st.addr_same == 1, "addr_same counts only the equal-bytes address miss");
    // a render target: the slow path gives rt without a probe
    r.targets.try_emplace(0x10000, 3);
    const uint64_t un0 = st.un_why[drawpkt::kTexUnProbe];
    drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 33, d1, 0, st, false);
    test::require(st.un_why[drawpkt::kTexUnProbe] == un0 + 1, "rt lookup is an uncache(probe)");
    test::require(st.probe_src[static_cast<uint32_t>(MSrc::rt)] == 1, "probe_src counts it under the rt source");
    uint64_t sum = 0;
    for (const auto v : st.probe_src) sum += v;
    test::require(sum == st.un_why[drawpkt::kTexUnProbe], "probe_src sums to uncache(probe)");
    const std::string line = drawpkt::report(drawpkt::Stats{.tex = st}, drawpkt::Stats{}, 300, 1, 0, 0, 0);
    test::require(line.find("addrsame/f=1.0") != std::string::npos && line.find("texprobe[") != std::string::npos,
                  "the pkt line carries the new counters");
    std::printf("tex step0 counters: ok\n");
}

// nxtexkey NWIIU_NX_TEX_BYTEKEY=1|verify: the lockstep model with descriptors / samplers that move to alias addresses
// (equal bytes, then diverging writes), pending depth clears and sampled-depth outcomes. Every result equals
// today's path, verify finds nothing, and the byte key / depth store actually fire.
void tex_bytekey_model() {
    drawpkt::SlotStats total;
    for (const auto bk : {drawpkt::ByteKey::on, drawpkt::ByteKey::verify})
        for (uint32_t seed = 1; seed <= 30; ++seed)
            for (const bool verify : {false, true}) {
                TexModel m(seed, 0, verify, true, bk);
                m.run(400);
                test::require(m.stale == 0, "byte-key texture packets match today's path");
                test::require(m.st.bad == 0 && m.st.bk_bad == 0 && m.a.mismatches == 0, "verify finds nothing");
                if (bk == drawpkt::ByteKey::verify && !verify)
                    test::require(m.st.bk_checked >= std::max(m.st.bk_hit, m.st.depth_hit) &&
                                      m.st.bk_checked <= m.st.bk_hit + m.st.depth_hit,
                                  "verify checks every byte-key / depth hit");
                total.lookups += m.st.lookups, total.hit += m.st.hit, total.bk_hit += m.st.bk_hit;
                total.bk_checked += m.st.bk_checked, total.depth_store += m.st.depth_store;
                total.depth_hit += m.st.depth_hit, total.addr_same += m.st.addr_same;
                total.key_why[drawpkt::kTexKeyAddr] += m.st.key_why[drawpkt::kTexKeyAddr];
            }
    std::printf("tex bytekey model: lookups=%llu hit=%llu bk_hit=%llu bk_checked=%llu addr_same=%llu addr_miss=%llu "
                "depth_store=%llu depth_hit=%llu\n",
                static_cast<unsigned long long>(total.lookups), static_cast<unsigned long long>(total.hit),
                static_cast<unsigned long long>(total.bk_hit), static_cast<unsigned long long>(total.bk_checked),
                static_cast<unsigned long long>(total.addr_same),
                static_cast<unsigned long long>(total.key_why[drawpkt::kTexKeyAddr]),
                static_cast<unsigned long long>(total.depth_store), static_cast<unsigned long long>(total.depth_hit));
    test::require(total.bk_hit > 0 && total.bk_checked > 0, "the model exercises byte-key hits");
    test::require(total.key_why[drawpkt::kTexKeyAddr] > 0, "moved descriptors with other bytes still miss");
    test::require(total.depth_store > 0 && total.depth_hit > 0, "the model stores and hits sampled depth");
    // word off: same model events, never a byte-key hit or depth store, still exact
    for (uint32_t seed = 1; seed <= 10; ++seed) {
        TexModel m(seed, 0, false, true, drawpkt::ByteKey::off);
        m.a.addr_dependent = m.b.addr_dependent = true;  // off must not care about the premise
        m.run(400);
        test::require(m.stale == 0 && m.st.bk_hit == 0 && m.st.depth_store == 0, "word off: address key only");
    }
}

// Fixed schedules: same bytes at a new address = hit without today's path; other bytes / a write at the new
// address / an upload; sampled depth stored, its pending clear applied on hit, invalidated by a new depth target
// and not stored while it is the draw's depth attachment.
void tex_bytekey_cases() {
    const auto setup = [](Rig& r, uint32_t d, uint32_t image) {
        r.w32(d, 1);
        r.w32(d + 4, image);
        r.w32(d + 8, 0x1A);
        for (uint32_t o = 12; o < drawpkt::kTexDescBytes; o += 4) r.w32(d + o, o * 5);
    };
    const auto copy = [](Rig& r, uint32_t from, uint32_t to) {
        std::memcpy(&r.ram[to], &r.ram[from], drawpkt::kTexDescBytes);
    };
    using drawpkt::ByteKey;
    {  // static texture, address moves
        Rig r;
        r.rt_mip = false;
        RigSide side{r};
        std::vector<MEntry> packet;
        drawpkt::SlotStats st;
        const uint32_t d1 = 0x100, d2 = 0x300;
        setup(r, d1, 0x10000);
        MProbe ignore;
        r.slow(d1, 0, ignore);  // the texture exists
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d1, 0x2000, st, false, 0, ByteKey::on);  // stored
        copy(r, d1, d2);
        uint64_t calls = r.slow_calls;
        MTex got = drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d2, 0x2010, st, false, 0, ByteKey::on);
        test::require(st.bk_hit == 1 && st.hit == 1 && r.slow_calls == calls, "same bytes, new address: hit, no slow path");
        test::require(got == r.slow(d1, 0, ignore), "and the same texture");
        // back to the old address: still a hit (the entry follows, bytes equal)
        calls = r.slow_calls;
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d1, 0, st, false, 0, ByteKey::on);
        test::require(st.bk_hit == 2 && r.slow_calls == calls, "A -> B -> A: hit");
        // content upload of the image: a hit serves the refreshed version
        ++r.content[0x10000];
        got = drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d2, 0, st, false, 0, ByteKey::on);
        test::require(got.version == r.content[0x10000], "upload: the hit refreshes the content");
        // a write at the new address (another image): miss and today's result
        r.slow(d1, 0, ignore);
        setup(r, d2, 0x20000);
        r.slow(d2, 0, ignore);  // that texture exists too
        const uint64_t addr_miss = st.key_why[drawpkt::kTexKeyAddr];
        got = drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d1, 0, st, false, 0, ByteKey::on);
        got = drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, d2, 0, st, false, 0, ByteKey::on);
        test::require(st.key_why[drawpkt::kTexKeyAddr] == addr_miss + 1, "other bytes at the new address: address miss");
        test::require(got == r.slow(d2, 0, ignore), "and today's texture");
        // word off: the same move is an address miss (addr_same counted)
        std::vector<MEntry> p2;
        drawpkt::SlotStats s2;
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, p2, 32, d1, 0, s2, false);
        copy(r, d1, 0x500);
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, p2, 32, 0x500, 0, s2, false);
        test::require(s2.bk_hit == 0 && s2.addr_same == 1 && s2.key_why[drawpkt::kTexKeyAddr] == 1, "word off: address miss");
    }
    {  // RT_MIP reads the sampler: a moved sampler with other bytes misses
        Rig r;
        RigSide side{r};
        std::vector<MEntry> packet;
        drawpkt::SlotStats st;
        setup(r, 0x100, 0x10000);
        MProbe ignore;
        r.slow(0x100, 0x2000, ignore);
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, 0x100, 0x2000, st, false, 0, ByteKey::on);
        r.ram[0x2010] = r.ram[0x2000] ^ 0x80;
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, 0x100, 0x2010, st, false, 0, ByteKey::on);
        test::require(st.bk_hit == 0 && st.key_why[drawpkt::kTexKeyAddr] == 1, "moved sampler, other bytes: miss");
        r.ram[0x2020] = r.ram[0x2010];  // the bytes the entry now holds (refilled at 0x2010)
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, 0x100, 0x2020, st, false, 0, ByteKey::on);
        test::require(st.bk_hit == 1, "moved sampler, same bytes: hit");
    }
    {  // sampled depth
        Rig r;
        r.offer_depth = true;
        RigSide side{r};
        std::vector<MEntry> packet;
        drawpkt::SlotStats st;
        setup(r, 0x100, 0x30000);
        r.depth.try_emplace(0x30000, 2);
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, 0x100, 0, st, false, 0, ByteKey::on);
        test::require(st.depth_store == 1, "sampled depth stored");
        uint64_t calls = r.slow_calls;
        MTex got = drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, 0x100, 0, st, false, 0, ByteKey::on);
        test::require(st.depth_hit == 1 && r.slow_calls == calls && got.handle == 3002, "depth hit without the walk");
        r.depth.find(0x30000)->second.pending = 1;
        got = drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, 0x100, 0, st, false, 0, ByteKey::on);
        test::require(got.version == 1 && r.depth.find(0x30000)->second.pending == 0, "the hit applies the pending clear");
        r.depth.try_emplace(0x40000, 1);  // another depth target: epoch
        const uint64_t ep = st.miss_epoch;
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, 0x100, 0, st, false, 0, ByteKey::on);
        test::require(st.miss_epoch == ep + 1, "a new depth target invalidates");
        r.depth_image = 0x30000;  // now this draw's depth attachment
        const uint64_t store = st.depth_store, dk = st.key_why[drawpkt::kTexKeyDepth];
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, 0x100, 0, st, false, 0, ByteKey::on);
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, 0x100, 0, st, false, 0, ByteKey::on);
        test::require(st.key_why[drawpkt::kTexKeyDepth] == dk + 1 && st.depth_store == store,
                      "the draw's own depth attachment: miss, not stored");
        r.depth_image = 0;
        r.targets.try_emplace(0x30000, 1);  // a colour target names the image: not a depth outcome any more
        got = drawpkt::tex_slot<RigSide, MEntry, MProbe>(side, packet, 32, 0x100, 0, st, false, 0, ByteKey::on);
        test::require(got.handle == 1001, "colour target wins");
        // verify mode never serves a depth hit
        Rig v;
        v.offer_depth = true;
        RigSide vs{v};
        std::vector<MEntry> vp;
        drawpkt::SlotStats vst;
        setup(v, 0x100, 0x30000);
        v.depth.try_emplace(0x30000, 2);
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(vs, vp, 32, 0x100, 0, vst, false, 0, ByteKey::verify);
        calls = v.slow_calls;
        drawpkt::tex_slot<RigSide, MEntry, MProbe>(vs, vp, 32, 0x100, 0, vst, false, 0, ByteKey::verify);
        test::require(vst.depth_hit == 1 && vst.bk_checked == 1 && vst.bk_bad == 0 && v.slow_calls == calls + 1,
                      "verify: depth hit checked through today's path");
    }
    std::printf("tex bytekey cases: ok\n");
}

// The byte key's premise broken (the static path keys on the descriptor address) and a depth hit without its
// pending clear: the fast word serves stale results the model catches; verify serves the fresh result and counts.
void tex_bytekey_negative_controls() {
    for (const int c : {0, 1}) {
        uint64_t stale = 0, bad = 0, vstale = 0;
        for (uint32_t seed = 1; seed <= 20 && (stale == 0 || bad == 0); ++seed)
            for (const auto bk : {drawpkt::ByteKey::on, drawpkt::ByteKey::verify}) {
                TexModel m(seed, 0, false, true, bk);
                if (c == 0) m.a.addr_dependent = m.b.addr_dependent = true;
                else m.a.depth_hit_no_clear = true;
                m.run(400);
                if (bk == drawpkt::ByteKey::on) stale += m.stale;
                else vstale += m.stale, bad += m.st.bk_bad;
            }
        std::printf("tex bytekey negative control %s: stale=%llu verify_stale=%llu bk_bad=%llu\n",
                    c == 0 ? "address-keyed lookup" : "depth hit without clear", static_cast<unsigned long long>(stale),
                    static_cast<unsigned long long>(vstale), static_cast<unsigned long long>(bad));
        test::require(stale > 0, "the broken rule is caught by the model");
        test::require(vstale == 0, "verify serves the fresh result");
        test::require(c == 1 || bad > 0, "verify counts the address-keyed diffs");
    }
}

void tex_negative_controls() {
    const struct {
        uint32_t fault;
        bool refresh;
        const char* name;
    } controls[] = {{drawpkt::kTexFaultDesc, true, "descriptor bytes"},
                    {drawpkt::kTexFaultEpoch, true, "epoch"},
                    {drawpkt::kTexFaultShared, true, "image shared"},
                    {drawpkt::kTexFaultDim, true, "dim"},
                    {0, false, "no refresh on hit"}};
    for (const auto& c : controls) {
        uint64_t stale = 0, bad = 0;
        for (uint32_t seed = 1; seed <= 20 && stale == 0; ++seed) {
            TexModel m(seed, c.fault, false, c.refresh);
            m.run(400);
            stale += m.stale;
        }
        // the same fault in verify mode: counted as bad, never served (verify returns the fresh result)
        for (uint32_t seed = 1; seed <= 20 && bad == 0 && c.refresh; ++seed) {
            TexModel m(seed, c.fault, true);
            m.run(400);
            test::require(m.stale == 0, "verify serves the fresh result");
            bad += m.st.bad;
        }
        std::printf("tex negative control %s: stale=%llu verify_bad=%llu\n", c.name,
                    static_cast<unsigned long long>(stale), static_cast<unsigned long long>(bad));
        test::require(stale > 0, "a dropped rule is caught by the model");
        test::require(!c.refresh || bad > 0, "verify counts it");
    }
}
// ---- slot 3, geometry -----------------------------------------------------------------------------------------------
// A model of prep_lookup: key = hash(image words + index bytes), blacklist after 3 stales, admission on the second
// sighting, records built after the draw with one vertex span and its signature, table erasures (eviction) that keep
// the entry object alive (a stale pointer is then a wrong result the model sees, not a crash). The render thread
// reads `view` (the bytes captured at the command, generation epoch `epoch`); a late write after the capture moves
// the live generation without changing the view.
struct GRec {
    bool built{};
    uint64_t serial{};
    uint32_t addr{}, size{};
    uint64_t sig{};
};
struct GTEntry {
    uint64_t key{};
    uint64_t last_used{};
    bool dead{};
    GRec payload;
};
struct GLook {
    GTEntry* entry{};
    GRec* rec{};
    bool build{};
};
struct GSite {
    uint32_t index_addr{}, count{}, vb_addr{}, vb_size{}, desc{}, mode{};
};
struct GRig {
    static constexpr uint32_t kRam = 1u << 14, kPage = 256;
    std::vector<uint8_t> ram = std::vector<uint8_t>(kRam), view = std::vector<uint8_t>(kRam);
    std::vector<uint32_t> page_gen = std::vector<uint32_t>(kRam / kPage, 1);
    uint32_t clock{1}, epoch{1};
    std::deque<GTEntry> pool;
    std::unordered_map<uint64_t, GTEntry*> table;
    std::set<uint64_t> seen, blacklist;
    std::map<uint64_t, int> stale_counts;
    uint64_t erases{}, bl_epoch{}, serial{}, swap{1}, hits{};
    uint64_t torn_at{};  // != 0: the next slow lookup sees this descriptor word rewritten first (un-notified)
    void write(uint32_t a, uint32_t n, uint32_t seed, bool notified = true) {
        for (uint32_t i = 0; i < n; ++i) ram[a + i] = static_cast<uint8_t>(seed * 131 + i * 7);
        if (!notified) return;
        ++clock;
        for (uint32_t p = a / kPage; p <= (a + n - 1) / kPage; ++p) page_gen[p] = clock;
    }
    void capture() {
        view = ram;
        epoch = clock;
    }
    uint32_t range_gen(uint32_t a, uint32_t n) const {
        uint32_t g = 0;
        for (uint32_t p = a / kPage; p <= (a + n - 1) / kPage; ++p) g = std::max(g, page_gen[p]);
        return g;
    }
    uint32_t r32(uint32_t a) const { return uint32_t{view[a]} << 24 | uint32_t{view[a + 1]} << 16 | uint32_t{view[a + 2]} << 8 | view[a + 3]; }
    uint64_t hash(uint32_t a, uint32_t n) const {
        uint64_t h = 1469598103934665603ull;
        for (uint32_t i = 0; i < n; ++i) h = (h ^ view[a + i]) * 1099511628211ull;
        return h;
    }
    bool image(const GSite& s, std::vector<uint64_t>& out, drawpkt::GeomSpan& index) const {
        out.push_back(s.mode);
        out.push_back(s.count);
        out.push_back(uint64_t{s.vb_addr} << 32 | s.vb_size);
        out.push_back(s.desc);
        out.push_back(r32(s.desc + 4));
        out.push_back(r32(s.desc + 8));
        index = {s.index_addr, s.count * 2, 0};
        return true;
    }
    uint64_t key(const GSite& s) const {
        std::vector<uint64_t> w;
        drawpkt::GeomSpan idx;
        image(s, w, idx);
        uint64_t h = hash(idx.addr, idx.size);
        for (const uint64_t v : w) h = (h ^ v) * 0x100000001B3ull + (h >> 29);
        return h;
    }
    GLook slow(const GSite& s) {
        if (torn_at != 0) {
            write(static_cast<uint32_t>(torn_at), 4, 77, false);
            view = ram;  // the live descriptor read by the lookup itself
            torn_at = 0;
        }
        GLook out;
        const uint64_t k = key(s);
        if (blacklist.count(k) != 0) return out;
        GTEntry* e = nullptr;
        if (const auto it = table.find(k); it != table.end()) {
            e = it->second;
            e->last_used = swap;
            ++hits;
        } else if (!seen.insert(k).second) {
            pool.push_back({k, swap, false, {}});
            e = &pool.back();
            table[k] = e;
        } else {
            return out;
        }
        out.entry = e;
        if (e->payload.built) {
            if (hash(e->payload.addr, e->payload.size) == e->payload.sig) {
                out.rec = &e->payload;
            } else {
                if (++stale_counts[k] >= 3) {
                    blacklist.insert(k);
                    ++bl_epoch;
                }
                e->payload = {};
                out.build = true;
            }
        } else {
            out.build = true;
        }
        return out;
    }
    void after(const GSite& s, const GLook& l) {  // the build at the end of the draw
        if (l.build && l.entry != nullptr && !l.entry->payload.built)
            l.entry->payload = {true, ++serial, s.vb_addr, s.vb_size, hash(s.vb_addr, s.vb_size)};
    }
    void erase_key(uint64_t k) {
        if (const auto it = table.find(k); it != table.end()) {
            it->second->dead = true;  // object kept: a stale pointer stays readable
            table.erase(it);
            ++erases;
        }
    }
};
using GEntry = drawpkt::GeomEntry<GTEntry>;
struct GSide {
    GRig& r;
    const GSite& s;
    bool mode() const { return true; }
    bool image(std::vector<uint64_t>& out, drawpkt::GeomSpan& index) const { return r.image(s, out, index); }
    uint32_t range_gen(uint32_t a, uint32_t n) const { return r.range_gen(a, n); }
    uint32_t gen_epoch() const { return r.epoch; }
    uint64_t epoch() const { return r.erases + r.bl_epoch; }
    GLook slow(drawpkt::GeomProbe<GTEntry>& probe) {
        const GLook l = r.slow(s);
        if (l.rec != nullptr) {
            probe.ok = true;
            probe.entry = l.entry;
            probe.serial = l.rec->serial;
            probe.spans_ok = true;
            probe.spans.push_back({l.rec->addr, l.rec->size, 0});
        }
        return l;
    }
    static bool alive(const GEntry& e) { return e.entry->payload.built && e.entry->payload.serial == e.serial; }
    static GLook stored(const GEntry& e) { return {e.entry, &e.entry->payload, false}; }
    GLook hit(GEntry& e) {
        e.entry->last_used = r.swap;
        ++r.hits;
        return stored(e);
    }
    static bool same(const GLook& a, const GLook& b) { return a.entry == b.entry && a.rec == b.rec && a.build == b.build; }
    uint64_t mismatches{};
    void mismatch(const char*) { ++mismatches; }
};
// Results of the two rigs compared by value (the rigs own separate objects).
bool same_look(const GLook& a, const GLook& b) {
    const auto id = [](const GLook& l) {
        return std::tuple{l.entry ? l.entry->key : 0, l.entry ? l.entry->dead : false, l.rec != nullptr,
                          l.rec ? l.rec->serial : 0, l.rec ? l.rec->built : false, l.build};
    };
    return id(a) == id(b);
}
struct GeomModel {
    GRig a, b;  // a = packets, b = today's path
    std::mt19937 rng;
    std::vector<GSite> sites;
    std::vector<GEntry> packets;
    std::vector<uint64_t> scratch;
    drawpkt::SlotStats st;
    uint32_t faults;
    bool verify;
    uint64_t stale{}, bad_logged{};
    drawpkt::GeomReuse* reuse{};  // nxdrawalloc: null = today's temporaries
    std::vector<std::tuple<uint64_t, bool, bool, uint64_t, bool, bool>> trace;  // every result by value
    uint64_t slot_news{}, slot_calls{};  // operator new inside geom_slot
    GeomModel(uint32_t seed, uint32_t f, bool v) : rng(seed), faults(f), verify(v) {
        // index buffers 0x0000-0x0FFF, vertex buffers 0x1000-0x2FFF, descriptors 0x3000-0x30FF
        for (uint32_t i = 0; i < 5; ++i)
            sites.push_back({i * 0x200, 32 + i * 8, 0x1000 + i * 0x300, 0x180, 0x3000 + (i % 3) * 0x20, 4});
        sites.push_back(sites[0]);  // two sites with the same content share a table entry
        both([&](GRig& r) {
            for (uint32_t a0 = 0; a0 < 0x3100; a0 += 0x80) r.write(a0, 0x80, a0);
            r.capture();
        });
        packets.resize(sites.size());
    }
    template <class F>
    void both(F&& f) {
        f(a);
        f(b);
    }
    uint32_t pick(uint32_t n) { return static_cast<uint32_t>(rng() % n); }
    void act() {
        const uint32_t i = pick(static_cast<uint32_t>(sites.size()));
        GSite& s = sites[i];
        const uint32_t x = static_cast<uint32_t>(rng());
        bool late = false;
        switch (pick(20)) {
        case 0: both([&](GRig& r) { r.write(s.index_addr + (x % 16) * 2, 2, x); }); break;   // index bytes
        case 1: both([&](GRig& r) { r.write(s.vb_addr + x % 0x100, 8, x); }); break;          // vertex bytes
        case 2: both([&](GRig& r) { r.write(s.desc + 4 + (x % 2) * 4, 4, x, false); }); break;  // descriptor (no notify)
        case 3: s.vb_addr = 0x1000 + (x % 6) * 0x300; break;                                  // attribute re-pointed
        case 4: s.count = 32 + (x % 4) * 8; break;
        case 5: both([&](GRig& r) {  // table eviction
            if (!r.table.empty()) {
                auto it = r.table.begin();
                std::advance(it, x % r.table.size());
                r.erase_key(it->first);
            }
        }); break;
        case 6: both([&](GRig& r) {  // a record dropped without an erase (PREP verify mismatch)
            if (!r.table.empty()) {
                auto it = r.table.begin();
                std::advance(it, x % r.table.size());
                it->second->payload = {};
            }
        }); break;
        case 7: late = true; break;  // a write after the capture (bytes seen by the render thread are older)
        case 8: both([](GRig& r) { ++r.swap; }); break;
        case 9: both([&](GRig& r) { r.write(s.vb_addr + x % 0x100, 8, x); r.write(s.vb_addr + x % 0x100, 8, x - 1); }); break;
        default: break;
        }
        both([](GRig& r) { r.capture(); });
        if (late) {
            const uint32_t which = pick(2);
            both([&](GRig& r) { r.write(which ? s.vb_addr + x % 0x100 : s.index_addr, 4, x ^ 0x55); });
        }
    }
    void draw() {
        for (size_t i = 0; i < sites.size(); ++i) {
            GSide side{a, sites[i]};
            const uint64_t n0 = t_news;
            const GLook got = drawpkt::geom_slot(side, packets[i], scratch, st, verify, faults, reuse);
            slot_news += t_news - n0;
            ++slot_calls;
            trace.emplace_back(got.entry ? got.entry->key : 0, got.entry ? got.entry->dead : false, got.rec != nullptr,
                               got.rec ? got.rec->serial : 0, got.rec ? got.rec->built : false, got.build);
            a.after(sites[i], got);
            const GLook ref = b.slow(sites[i]);
            b.after(sites[i], ref);
            stale += !same_look(got, ref);
            bad_logged += side.mismatches;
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

void geom_slots() {
    drawpkt::SlotStats total;
    for (uint32_t seed = 1; seed <= 30; ++seed)
        for (const bool verify : {false, true}) {
            GeomModel m(seed, 0, verify);
            m.run(400);
            test::require(m.stale == 0, "geometry packets match today's lookup");
            test::require(m.st.bad == 0 && m.bad_logged == 0, "verify finds nothing");
            test::require(m.a.hits == m.b.hits, "a packet hit counts as a table hit");
            total.lookups += m.st.lookups, total.hit += m.st.hit, total.miss_key += m.st.miss_key;
            total.miss_epoch += m.st.miss_epoch, total.miss_check += m.st.miss_check;
            total.uncache += m.st.uncache, total.checked += m.st.checked;
        }
    std::printf("geom slots: lookups=%llu hit=%llu miss_key=%llu miss_epoch=%llu miss_check=%llu uncache=%llu "
                "checked=%llu\n",
                static_cast<unsigned long long>(total.lookups), static_cast<unsigned long long>(total.hit),
                static_cast<unsigned long long>(total.miss_key), static_cast<unsigned long long>(total.miss_epoch),
                static_cast<unsigned long long>(total.miss_check), static_cast<unsigned long long>(total.uncache),
                static_cast<unsigned long long>(total.checked));
    test::require(total.hit > total.lookups / 4 && total.miss_key > 0 && total.miss_epoch > 0 &&
                      total.miss_check > 0 && total.uncache > 0,
                  "the model exercises hits and every miss reason");
}

// nxdrawalloc: GeomReuse changes no result, counter or stored packet; it only removes allocations.
bool same_stats(const drawpkt::SlotStats& a, const drawpkt::SlotStats& b) {
    return std::tie(a.lookups, a.hit, a.miss_new, a.miss_key, a.miss_epoch, a.miss_check, a.uncache, a.checked, a.bad) ==
           std::tie(b.lookups, b.hit, b.miss_new, b.miss_key, b.miss_epoch, b.miss_check, b.uncache, b.checked, b.bad);
}
bool same_packet(const GEntry& a, const GEntry& b) {
    if (a.valid != b.valid) return false;
    if (!a.valid) return true;  // an invalid packet's leftovers are never read
    if (a.image != b.image || a.index.addr != b.index.addr || a.index.size != b.index.size || a.index.gen != b.index.gen ||
        a.serial != b.serial || a.epoch != b.epoch || a.spans.size() != b.spans.size() ||
        (a.entry == nullptr) != (b.entry == nullptr) || (a.entry && a.entry->key != b.entry->key))
        return false;
    for (size_t i = 0; i < a.spans.size(); ++i)
        if (a.spans[i].addr != b.spans[i].addr || a.spans[i].size != b.spans[i].size || a.spans[i].gen != b.spans[i].gen)
            return false;
    return true;
}
void geom_reuse() {
    uint64_t news_off = 0, news_on = 0, calls = 0;
    for (uint32_t seed = 1; seed <= 30; ++seed)
        for (const bool verify : {false, true}) {
            GeomModel off(seed, 0, verify), on(seed, 0, verify);
            drawpkt::GeomReuse reuse;
            on.reuse = &reuse;
            off.run(400);
            on.run(400);
            test::require(off.trace == on.trace, "GeomReuse: every result the same");
            test::require(same_stats(off.st, on.st), "GeomReuse: same counters");
            test::require(on.stale == 0 && on.st.bad == 0, "GeomReuse: matches today's lookup");
            for (size_t i = 0; i < off.packets.size(); ++i)
                test::require(same_packet(off.packets[i], on.packets[i]), "GeomReuse: same stored packets");
            news_off += off.slot_news, news_on += on.slot_news, calls += off.slot_calls;
        }
    std::printf("geom reuse: geom_slot calls=%llu operator new off=%llu (%.3f/draw) on=%llu (%.3f/draw)\n",
                static_cast<unsigned long long>(calls), static_cast<unsigned long long>(news_off),
                double(news_off) / double(calls), static_cast<unsigned long long>(news_on), double(news_on) / double(calls));
    // the model's own lookup (key vectors, maps) allocates the same in both; the difference is the slot's temporaries
    test::require(news_on + calls / 4 < news_off, "GeomReuse: the slot's temporaries no longer allocate");
}

// nxdrawalloc: Table::set_recycle claims, finds and sweeps exactly like the plain table; a recycled payload is
// Payload{} in value with the buffers' capacity kept.
struct RP {
    int v{};
    std::vector<uint64_t> buf;
    std::string tag;
    void reset_keep() {
        auto b = std::move(buf);
        *this = RP{};
        b.clear();
        buf = std::move(b);
    }
};
void table_recycle() {
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        drawpkt::Table<RP> plain, rec;
        plain.configure(16 + seed % 5 * 8);
        rec.configure(16 + seed % 5 * 8);
        rec.set_recycle(true);
        std::mt19937 rng(seed);
        uint64_t swap = 1, news_plain = 0, news_rec = 0, recycled_claims = 0;
        for (int step = 0; step < 4000; ++step) {
            if (rng() % 13 == 0) ++swap;
            // mostly new keys (sites of fresh recordings), some repeats
            const uint64_t key = (rng() % 3 == 0 ? (rng() % 24) + 1 : uint64_t(step) + 100) << 24;
            bool fp = false, fr = false;
            uint64_t n0 = t_news;
            auto* ep = plain.find_or_claim(key, swap, fp);
            news_plain += t_news - n0;
            n0 = t_news;
            const uint64_t before = rec.recycled();
            auto* er = rec.find_or_claim(key, swap, fr);
            news_rec += t_news - n0;
            test::require(ep != nullptr && er != nullptr && fp == fr, "recycle: same claims");
            test::require(ep->key == er->key && ep->swap == er->swap, "recycle: same entry");
            test::require(ep->p.v == er->p.v && ep->p.buf == er->p.buf && ep->p.tag == er->p.tag, "recycle: same payload");
            if (fr && rec.recycled() != before) {
                ++recycled_claims;
                test::require(er->p.v == 0 && er->p.buf.empty() && er->p.tag.empty(), "recycled payload = Payload{}");
            }
            test::require(plain.size() == rec.size() && plain.sweeps() == rec.sweeps(), "recycle: same size / sweeps");
            test::require(rec.pooled() + rec.size() <= rec.capacity(), "recycle: live + kept <= capacity");
            // the draw fills the payload (a new site's tex list / image)
            const size_t n = 1 + rng() % 6;
            for (auto* e : {ep, er}) {
                n0 = t_news;
                if (e->p.buf.size() < n) e->p.buf.resize(n, key);
                e->p.v = static_cast<int>(key >> 24);
                (e == ep ? news_plain : news_rec) += t_news - n0;
            }
        }
        test::require(recycled_claims > 0 && rec.recycled() == recycled_claims, "recycling exercised");
        if (seed == 1)
            std::printf("table recycle: claims recycled=%llu dropped=%llu, claim + fill operator new plain=%llu recycle=%llu\n",
                        static_cast<unsigned long long>(rec.recycled()),
                        static_cast<unsigned long long>(rec.recycle_dropped()),
                        static_cast<unsigned long long>(news_plain), static_cast<unsigned long long>(news_rec));
        rec.clear();
        test::require(rec.size() == 0 && rec.pooled() <= rec.capacity(), "clear keeps at most the capacity");
        rec.set_recycle(false);
        test::require(rec.pooled() == 0, "recycle off frees the pool");
    }
}

// The descriptor rewritten while the slow lookup runs (live read): the stored image would name other bytes.
void geom_torn() {
    for (const uint32_t faults : {0u, uint32_t{drawpkt::kGeomFaultTorn}}) {
        GRig r;
        for (uint32_t a0 = 0; a0 < 0x3100; a0 += 0x80) r.write(a0, 0x80, a0);
        r.capture();
        GSite s{0x0, 32, 0x1000, 0x180, 0x3000, 4};
        GEntry e;
        std::vector<uint64_t> scratch;
        drawpkt::SlotStats st;
        const auto run = [&] {
            GSide side{r, s};
            const GLook l = drawpkt::geom_slot(side, e, scratch, st, false, faults);
            r.after(s, l);
            return l;
        };
        const uint32_t old_word = r.r32(0x3004);
        run();
        run();
        run();  // record built and current: stored
        // the record of the rewritten descriptor exists too
        r.write(0x3004, 4, 77, false);
        r.capture();
        run();
        run();
        run();
        r.ram[0x3004] = uint8_t(old_word >> 24), r.ram[0x3005] = uint8_t(old_word >> 16);
        r.ram[0x3006] = uint8_t(old_word >> 8), r.ram[0x3007] = uint8_t(old_word);
        r.capture();
        e.valid = false;  // next lookup goes slow, and the guest rewrites the descriptor during it
        r.torn_at = 0x3004;
        run();
        // the guest writes the old word back: the right record is the one of the old word
        r.ram[0x3004] = uint8_t(old_word >> 24), r.ram[0x3005] = uint8_t(old_word >> 16);
        r.ram[0x3006] = uint8_t(old_word >> 8), r.ram[0x3007] = uint8_t(old_word);
        r.capture();
        const GLook got = run();
        GRig ref = r;  // a copy evaluates today's path without disturbing r
        const GLook want_copy = ref.slow(s);
        const bool ok = got.rec != nullptr && want_copy.rec != nullptr && got.entry->key == want_copy.entry->key;
        std::printf("geom torn faults=%u: %s\n", faults, ok ? "ok" : "stale");
        test::require(ok == (faults == 0), "torn inputs: not stored (control: stale)");
    }
}

void geom_negative_controls() {
    const struct {
        uint32_t fault;
        const char* name;
    } controls[] = {{drawpkt::kGeomFaultImage, "image"},       {drawpkt::kGeomFaultIndex, "index generation"},
                    {drawpkt::kGeomFaultSpans, "span generations"}, {drawpkt::kGeomFaultEpoch, "table epoch"},
                    {drawpkt::kGeomFaultAlive, "record serial"}, {drawpkt::kGeomFaultKnown, "known generation"}};
    for (const auto& c : controls) {
        uint64_t stale = 0, bad = 0;
        for (uint32_t seed = 1; seed <= 20 && stale == 0; ++seed) {
            GeomModel m(seed, c.fault, false);
            m.run(400);
            stale += m.stale;
        }
        for (uint32_t seed = 1; seed <= 20 && bad == 0; ++seed) {
            GeomModel m(seed, c.fault, true);
            m.run(400);
            test::require(m.stale == 0, "verify serves the fresh result");
            bad += m.st.bad;
        }
        std::printf("geom negative control %s: stale=%llu verify_bad=%llu\n", c.name,
                    static_cast<unsigned long long>(stale), static_cast<unsigned long long>(bad));
        test::require(stale > 0, "a dropped rule is caught by the model");
        test::require(bad > 0, "verify counts it");
    }
}

// ---- slot 4, pipeline ---------------------------------------------------------------------------------------------
struct FakePipe {
    int id{};
};
using PKey = std::tuple<uint32_t, uint64_t, std::array<uint32_t, 2>>;
struct PipeMap {
    std::map<PKey, FakePipe*> map;
    std::deque<FakePipe> pool;
    bool replace{};  // contract control: a lookup that re-creates an existing key
    bool async_skip{};  // a key not in the map yet: build queued, null (a present key is always returned)
    uint64_t used{};
    FakePipe* lookup(const PKey& k) {
        auto it = map.find(k);
        if (it == map.end() && async_skip) return nullptr;
        if (it == map.end() || replace) {
            pool.push_back({static_cast<int>(pool.size()) + 1});
            if (it == map.end()) it = map.emplace(k, &pool.back()).first;
            else it->second = &pool.back();
        } else {
            ++used;
        }
        return it->second;
    }
};
uint64_t pipe_run(uint32_t seed, uint32_t faults, bool verify, bool replace, drawpkt::SlotStats& st) {
    std::mt19937 rng(seed);
    PipeMap a, b;
    std::vector<drawpkt::PipeEntry<PKey, FakePipe>> sites(6);
    std::vector<PKey> keys(6);
    uint64_t stale = 0;
    for (uint32_t step = 0; step < 600; ++step) {
        const uint32_t i = rng() % 6, x = rng();
        switch (rng() % 8) {
        case 0: std::get<0>(keys[i]) = x % 3; break;                  // shader
        case 1: std::get<1>(keys[i]) = x % 4; break;                  // raster key / formats
        case 2: std::get<2>(keys[i])[x % 2] = x % 3; break;           // MRT blend word
        case 3: a.replace = b.replace = replace && x % 4 == 0; break;  // (contract control only)
        case 4: a.async_skip = b.async_skip = x % 5 == 0; break;      // pending async compile: null, not kept
        default: break;
        }
        for (uint32_t s = 0; s < 6; ++s) {
            FakePipe* got = drawpkt::pipe_slot(
                sites[s], keys[s], st, verify, [&] { return a.lookup(keys[s]); }, [&] { ++a.used; }, [] {}, faults);
            FakePipe* ref = b.lookup(keys[s]);
            stale += (got == nullptr) != (ref == nullptr) || (got && got->id != ref->id);
        }
        test::require(replace || faults != 0 || a.used == b.used, "a hit notes the pipeline use, as a found lookup");
    }
    return stale;
}
void pipe_slots() {
    drawpkt::SlotStats st;
    for (uint32_t seed = 1; seed <= 30; ++seed)
        for (const bool verify : {false, true}) {
            drawpkt::SlotStats one;
            test::require(pipe_run(seed, 0, verify, false, one) == 0, "pipeline packets match the map lookup");
            test::require(one.bad == 0, "verify finds nothing");
            st.lookups += one.lookups, st.hit += one.hit, st.miss_key += one.miss_key, st.uncache += one.uncache;
        }
    std::printf("pipe slots: lookups=%llu hit=%llu miss_key=%llu uncache=%llu\n",
                static_cast<unsigned long long>(st.lookups), static_cast<unsigned long long>(st.hit),
                static_cast<unsigned long long>(st.miss_key), static_cast<unsigned long long>(st.uncache));
    test::require(st.hit > st.lookups / 3 && st.miss_key > 0 && st.uncache > 0, "hits and every miss reason");
    // negative control: key not compared
    uint64_t stale = 0, bad = 0;
    for (uint32_t seed = 1; seed <= 10; ++seed) {
        drawpkt::SlotStats one, two;
        stale += pipe_run(seed, drawpkt::kPipeFaultKey, false, false, one);
        test::require(pipe_run(seed, drawpkt::kPipeFaultKey, true, false, two) == 0, "verify serves the fresh result");
        bad += two.bad;
    }
    std::printf("pipe negative control key: stale=%llu verify_bad=%llu\n", static_cast<unsigned long long>(stale),
                static_cast<unsigned long long>(bad));
    test::require(stale > 0 && bad > 0, "key control caught, verify counts it");
    // contract control: the slot is only exact because the map never replaces a pipeline
    stale = 0;
    for (uint32_t seed = 1; seed <= 10; ++seed) {
        drawpkt::SlotStats one;
        stale += pipe_run(seed, 0, false, true, one);
    }
    std::printf("pipe contract control (map replaces values): stale=%llu\n", static_cast<unsigned long long>(stale));
    test::require(stale > 0, "a replacing map breaks the slot (why WiiUGpu's map is emplace-only)");
}
}  // namespace

int main() {
    ::setenv("NWIIU_NX_DL_MEMO", "1", 1);
    ::setenv("NWIIU_NX_DRAW_PACKET", "1", 1);
    table();
    counted_map();
    sites();
    sites_off();
    sites_stable();
    shader_handles();
    shader_stable();
    shader_negative_controls();
    tex_slots();
    tex_step0_counters();
    tex_torn();
    tex_negative_controls();
    tex_bytekey_model();
    tex_bytekey_cases();
    tex_bytekey_negative_controls();
    geom_slots();
    geom_torn();
    geom_negative_controls();
    geom_reuse();
    table_recycle();
    pipe_slots();
    std::printf("draw_packet_test: ok\n");
    return 0;
}
