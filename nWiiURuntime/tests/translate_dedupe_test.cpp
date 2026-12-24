// inltrans2: NWIIU_SHADER_ASYNC_DEDUPE (one async translate job per shader
// content, fanned out to every descriptor address). Synthetic inputs only.
#include "runtime/shader_async.h"
#include "runtime/translate_dedupe.h"

#include <atomic>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

using namespace nwii::runtime;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace {

// Stand-in for OwnedShaderInput: program bytes only, no address.
struct Input {
    std::vector<uint32_t> regs;
    std::vector<uint8_t> bytes;
    bool operator==(const Input&) const = default;
};
// Stand-in for the translator: a pure function of the input bytes.
struct Result {
    std::string text;
};
Result translate(const Input& in) {
    std::string t = "r";
    for (auto r : in.regs) t += std::to_string(r) + ",";
    for (auto b : in.bytes) t += std::to_string(b) + ";";
    return {t};
}
Input program(uint32_t id) {
    return {{id, id * 3u}, {static_cast<uint8_t>(id), static_cast<uint8_t>(id >> 8), 7}};
}
uint64_t hash_of(uint32_t id) { return 0x1000u + id; }

using Table = transdedupe::Table<Input, Result>;

}  // namespace

int main() {
    {  // job keys: one key per content with the word, one per address without
        const auto a = transdedupe::job_key(shader_async::kKindTranslate, true, 0x100, 0x200, 0x300, 42);
        const auto b = transdedupe::job_key(shader_async::kKindTranslate, true, 0x900, 0x800, 0x700, 42);
        const auto c = transdedupe::job_key(shader_async::kKindTranslate, true, 0x100, 0x200, 0x300, 43);
        CHECK(a == b);
        CHECK(a != c);
        const auto la = transdedupe::job_key(shader_async::kKindTranslate, false, 0x100, 0x200, 0x300, 42);
        const auto lb = transdedupe::job_key(shader_async::kKindTranslate, false, 0x900, 0x800, 0x700, 42);
        CHECK(la != lb);
        CHECK(la != a);  // a deduped key never aliases a legacy key
        // legacy layout unchanged (vs | ps << 32, fs, content, 0)
        CHECK(la[1] == (0x100ull | 0x200ull << 32) && la[2] == 0x300 && la[3] == 42 && la[4] == 0);
        CHECK(!transdedupe::flag_on(nullptr) && !transdedupe::flag_on("") && !transdedupe::flag_on("0"));
        CHECK(transdedupe::flag_on("1"));
    }
    {  // publish / find: match shares the result, unknown is none
        Table t;
        auto in = std::make_shared<const Input>(program(1));
        auto r = std::make_shared<const Result>(translate(*in));
        CHECK(!t.ready(hash_of(1)));
        CHECK(t.find(hash_of(1), program(1)).what == transdedupe::Find::none);
        t.publish(hash_of(1), in, r);
        CHECK(t.ready(hash_of(1)));
        const auto h = t.find(hash_of(1), program(1));
        CHECK(h.what == transdedupe::Find::match && h.result == r);
        CHECK(t.fanned() == 1);
    }
    {  // exactness: same hash, different bytes = collision, never the other result
        Table t;
        t.publish(hash_of(5), std::make_shared<const Input>(program(5)),
                  std::make_shared<const Result>(translate(program(5))));
        Input other = program(5);
        other.bytes.back() ^= 1;
        const auto h = t.find(hash_of(5), other);
        CHECK(h.what == transdedupe::Find::collision && h.result == nullptr);
        CHECK(t.collided(hash_of(5)) && t.collisions() == 1);
        // the original bytes still match (the entry stays for them)
        CHECK(t.find(hash_of(5), program(5)).what == transdedupe::Find::match);
        // registers count too (cube mask / regs are part of the input)
        Input regs = program(5);
        regs.regs[0] ^= 0x80;
        CHECK(t.find(hash_of(5), regs).what == transdedupe::Find::collision);
    }
    {  // cap: oldest content evicted first
        Table t(3);
        for (uint32_t i = 0; i < 5; ++i)
            t.publish(hash_of(i), std::make_shared<const Input>(program(i)),
                      std::make_shared<const Result>(translate(program(i))));
        CHECK(t.size() == 3 && t.evicted() == 2);
        CHECK(!t.ready(hash_of(0)) && !t.ready(hash_of(1)) && t.ready(hash_of(4)));
        // republishing an existing content does not grow or evict
        t.publish(hash_of(4), std::make_shared<const Input>(program(4)),
                  std::make_shared<const Result>(translate(program(4))));
        CHECK(t.size() == 3 && t.evicted() == 2);
    }
    // Yoshi-like cold load: 100 programs, each bound at 7 descriptor addresses,
    // all requested in the same frame (ia_cf8: 698 jobs, queue 542).
    for (const bool dedupe : {false, true}) {
        shader_async::Config cfg;
        cfg.threads = 4;
        cfg.log = false;
        cfg.max_skip_ms = 600000;
        shader_async::Queue q(cfg);
        Table table;
        std::mutex legacy_m;
        std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint64_t>, Result> legacy;
        std::atomic<int> translations{0};
        constexpr uint32_t kPrograms = 100, kCopies = 7;
        const auto addr = [](uint32_t p, uint32_t c, uint32_t base) { return base + p * 0x1000 + c * 0x40; };
        const auto request = [&](uint32_t p, uint32_t c) {
            const uint32_t vs = addr(p, c, 0x10000000), ps = addr(p, c, 0x20000000), fs = addr(p, c, 0x30000000);
            const uint64_t content = hash_of(p);
            auto owned = std::make_shared<const Input>(program(p));
            const auto key = std::tuple{vs, ps, fs, content};
            std::function<void()> job;
            if (dedupe) {
                job = [&, content, owned] {
                    ++translations;
                    table.publish(content, owned, std::make_shared<const Result>(translate(*owned)));
                };
            } else {
                job = [&, key, owned] {
                    ++translations;
                    std::lock_guard l(legacy_m);
                    legacy.emplace(key, translate(*owned));
                };
            }
            const auto probe = [&] {
                if (dedupe) return table.ready(content);
                std::lock_guard l(legacy_m);
                return legacy.count(key) != 0;
            };
            return q.request(transdedupe::job_key(shader_async::kKindTranslate, dedupe, vs, ps, fs, content),
                             std::move(job), probe);
        };
        for (uint32_t c = 0; c < kCopies; ++c)
            for (uint32_t p = 0; p < kPrograms; ++p)
                CHECK(request(p, c) != shader_async::Verdict::inline_build);
        q.drain();
        const auto s = q.stats();
        if (dedupe) {
            CHECK(s.queued == kPrograms);
            CHECK(translations.load() == static_cast<int>(kPrograms));
            CHECK(s.max_queue <= kPrograms);
            // fan-out: every address adopts the content's one result, equal to its own translation
            for (uint32_t p = 0; p < kPrograms; ++p) {
                std::shared_ptr<const Result> first;
                for (uint32_t c = 0; c < kCopies; ++c) {
                    CHECK(request(p, c) == shader_async::Verdict::ready);
                    const auto h = table.find(hash_of(p), program(p));
                    CHECK(h.what == transdedupe::Find::match);
                    CHECK(h.result && h.result->text == translate(program(p)).text);
                    if (c == 0) first = h.result;
                    CHECK(h.result == first);
                }
            }
            CHECK(table.collisions() == 0);
        } else {
            CHECK(s.queued == kPrograms * kCopies);
            CHECK(translations.load() == static_cast<int>(kPrograms * kCopies));
        }
        q.shutdown();
    }
    {  // workers publish while the render thread looks up (no torn reads)
        Table t(64);
        std::atomic<bool> stop{false};
        std::thread w([&] {
            for (uint32_t i = 0; i < 2000; ++i)
                t.publish(hash_of(i % 200), std::make_shared<const Input>(program(i % 200)),
                          std::make_shared<const Result>(translate(program(i % 200))));
            stop = true;
        });
        uint64_t bad = 0;
        while (!stop) {
            for (uint32_t i = 0; i < 200; ++i) {
                const auto h = t.find(hash_of(i), program(i));
                if (h.what == transdedupe::Find::collision) ++bad;
                if (h.what == transdedupe::Find::match && h.result->text != translate(program(i)).text) ++bad;
            }
        }
        w.join();
        CHECK(bad == 0);
        CHECK(t.size() <= 64);
    }
    if (fails == 0) std::printf("translate_dedupe_test: all passed\n");
    return fails == 0 ? 0 : 1;
}
