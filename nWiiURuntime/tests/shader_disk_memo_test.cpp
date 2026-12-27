// nxshcache: the render thread's disk memo (disk_memo.h) in front of the shader disk cache. Synthetic inputs only.
//
// Reproduction (hw51, Yoshi on Switch hardware, steady level): the async disk-hit path read a translation back from
// the disk cache for every new descriptor ADDRESS of an already-loaded shader (ShaderCache::load_hit per address
// key). Here: one stored translation, 64 address keys of the same input. The legacy flow costs 64 disk reads; the
// memo flow (the renderer's memo_load_hit) must cost exactly one and return the same translation.
#include "runtime/disk_memo.h"
#include "runtime/shader_cache.h"
#include "test_support.h"

#include <cstdio>
#include <memory>
#include <vector>

using namespace nwii::runtime;
using namespace nwii::runtime::shcache;

namespace {

int g_translations = 0;
LatteTranslation stub_translate(const LatteShaderInput& in) {
    ++g_translations;
    LatteTranslation t;
    t.vertex_spirv = {0x07230203u, static_cast<uint32_t>(in.vs_program.size()), in.vs_regs.empty() ? 0u : in.vs_regs[0]};
    t.fragment_spirv = {0x07230203u, static_cast<uint32_t>(in.ps_program.size()), in.ps_regs.empty() ? 0u : in.ps_regs[0]};
    t.vs_sampler_slots = {4, 5};
    t.ps_sampler_slots = {6};
    t.vertex_uniform_blocks = {{1, 2}, {3, 4}};
    t.fragment_uniform_blocks = {{9, 8}};
    return t;
}

struct Fixture {
    std::vector<uint32_t> vs_regs{1, 2, 3}, ps_regs{4, 5};
    std::vector<uint8_t> vs{1, 2, 3, 4}, ps{5, 6, 7, 8, 9}, fs{10, 11};
    LatteShaderInput input() const { return {vs_regs, vs, ps_regs, ps, fs}; }
};

using Shared = std::shared_ptr<const LatteTranslation>;

// The renderer's memo_load_hit, minus the guest-memory read (wiiu_renderer.h).
Shared memo_load_hit(ShaderCache& cache, diskmemo::Memo<LatteTranslation>& memo, diskmemo::Census& census,
                     const LatteShaderInput& in) {
    const ShaderKey key = cache.key_of(in);
    const diskmemo::Key mk{key.lo, key.hi};
    return memo.get_or_load(mk, [&](const diskmemo::Key&) -> Shared {
        census.note_load(mk);
        LatteTranslation t;
        if (cache.disk().load(key, t) != ShaderDiskCache::Load::hit) return nullptr;
        return std::make_shared<const LatteTranslation>(std::move(t));
    });
}

void test_repeated_address_keys_read_disk_once() {
    test::TempDir tmp;
    Fixture f;
    {
        ShaderCache writer(tmp.path(), "s", &stub_translate);
        (void)writer.translate(f.input());  // stored on disk
    }
    ShaderCache cache(tmp.path(), "s", &stub_translate);
    constexpr int kAddresses = 64;

    // Legacy flow: one load_hit per new address key.
    const auto before_legacy = thread_disk_reads();
    LatteTranslation reference;
    for (int a = 0; a < kAddresses; ++a) {
        LatteTranslation t;
        test::require(cache.load_hit(f.input(), t), "legacy: stored entry is a hit");
        if (a == 0) reference = t;
    }
    const auto after_legacy = thread_disk_reads();
    test::require(after_legacy.probes - before_legacy.probes == kAddresses, "legacy: one disk read per address key");
    test::require(after_legacy.hits - before_legacy.hits == kAddresses, "legacy: every read a hit");
    test::require(after_legacy.bytes > before_legacy.bytes, "thread_disk_reads counts bytes");

    // Memo flow.
    diskmemo::Memo<LatteTranslation> memo;
    diskmemo::Census census;
    const auto before = thread_disk_reads();
    Shared first;
    for (int a = 0; a < kAddresses; ++a) {
        auto t = memo_load_hit(cache, memo, census, f.input());
        test::require(t != nullptr, "memo: hit");
        test::require(*t == reference, "memo: the same translation as load_hit");
        if (a == 0) first = t;
        test::require(t.get() == first.get(), "memo: one shared object for every address key");
    }
    const auto after = thread_disk_reads();
    test::require(after.probes - before.probes == 1, "memo: ONE disk read for 64 address keys");
    test::require(memo.stats().hits == kAddresses - 1 && memo.stats().loads == 1, "memo stats");
    test::require(census.repeated() == 0, "census: no key read twice");
    test::require(g_translations == 1, "nothing re-translated");
}

void test_negative_lookups_cached() {
    test::TempDir tmp;
    Fixture f;
    ShaderCache cache(tmp.path(), "s", &stub_translate);  // empty cache: every key a miss
    diskmemo::Memo<LatteTranslation> memo;
    diskmemo::Census census;
    const auto before = thread_disk_reads();
    for (int a = 0; a < 32; ++a) test::require(memo_load_hit(cache, memo, census, f.input()) == nullptr, "miss");
    test::require(thread_disk_reads().probes - before.probes == 1, "negative: one disk probe for 32 misses");
    test::require(memo.stats().neg_hits == 31, "negative hits counted");

    // The translation arrives another way (async job adopted): remember() replaces the negative entry.
    auto t = std::make_shared<const LatteTranslation>(cache.translate(f.input()));
    const ShaderKey key = cache.key_of(f.input());
    test::require(t->cache_key[0] == key.lo && t->cache_key[1] == key.hi, "translate() stamps the disk key");
    memo.remember({t->cache_key[0], t->cache_key[1]}, t);
    const auto mid = thread_disk_reads();
    test::require(memo_load_hit(cache, memo, census, f.input()).get() == t.get(), "remembered value served");
    test::require(thread_disk_reads().probes == mid.probes, "no disk read after remember");

    // forget_negatives(): a key stored on disk meanwhile is found on the next lookup.
    Fixture g;
    g.ps_regs = {7, 7};
    test::require(memo_load_hit(cache, memo, census, g.input()) == nullptr, "g miss");
    (void)cache.translate(g.input());  // a worker stores it (not adopted here)
    test::require(memo_load_hit(cache, memo, census, g.input()) == nullptr, "still negative before forget");
    memo.forget_negatives();
    test::require(memo_load_hit(cache, memo, census, g.input()) != nullptr, "found after forget_negatives");
}

void test_memo_pure() {
    diskmemo::Memo<int> m(2, 2);
    int loads = 0;
    const auto load = [&](const diskmemo::Key& k) -> std::shared_ptr<const int> {
        ++loads;
        return k.lo == 0 ? nullptr : std::make_shared<const int>(static_cast<int>(k.lo));
    };
    test::require(*m.get_or_load({1, 1}, load) == 1 && *m.get_or_load({1, 1}, load) == 1 && loads == 1, "hit");
    test::require(*m.get_or_load({2, 1}, load) == 2 && m.size() == 2, "second stored");
    test::require(*m.get_or_load({3, 1}, load) == 3 && m.size() == 2 && m.stats().full == 1, "cap: returned, not stored");
    test::require(*m.get_or_load({3, 1}, load) == 3 && loads == 4, "over cap: loads again");
    test::require(m.get_or_load({0, 1}, load) == nullptr && m.get_or_load({0, 1}, load) == nullptr && loads == 5,
                  "negative remembered");
    (void)m.get_or_load({0, 2}, load);
    (void)m.get_or_load({0, 3}, load);  // neg cap 2: cleared as a whole, then inserted
    test::require(m.negatives() == 1, "negative cap");
    m.remember({0, 0}, std::make_shared<const int>(9));
    test::require(m.size() == 2, "empty key never remembered");
    test::require(diskmemo::enabled_from(nullptr) && diskmemo::enabled_from("") && diskmemo::enabled_from("1") &&
                      !diskmemo::enabled_from("0"),
                  "word: default on, =0 off");

    diskmemo::Census c;
    for (int i = 0; i < 5; ++i) c.note_load({7, 7});
    c.note_load({8, 8});
    c.note_load({8, 8});
    c.note_load({9, 9});
    std::vector<std::pair<uint64_t, uint64_t>> top;
    c.top(3, [&](const diskmemo::Key& k, uint64_t n) { top.emplace_back(k.lo, n); });
    test::require(top.size() == 3 && top[0] == std::pair<uint64_t, uint64_t>{7, 5} &&
                      top[1] == std::pair<uint64_t, uint64_t>{8, 2} && top[2].second == 1,
                  "census top order");
    test::require(c.repeated() == 5, "census repeated = 4 + 1");
}

}  // namespace

int main() {
    test_memo_pure();
    test_repeated_address_keys_read_disk_once();
    test_negative_lookups_cached();
    std::printf("shader_disk_memo_test: OK\n");
    return 0;
}
