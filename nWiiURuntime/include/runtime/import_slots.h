#pragma once
// nximports (2026-12-25) NWIIU_NX_IMPORT_SLOTS=1|verify (default off): pre-bound import slots (fablecapture item 3).
//
// The lean import path finds an import through a hashed per-thread cache and then works out its class (leaf / copy /
// mutex / small copy / fast handler / AX) with a row of tests on every call. With the word on, every import of the
// image is bound once into a hash table keyed by pc (at most 1/4 full): target, handler, GX2 kind and a
// candidate mask of the special classes. A call whose mask meets no enabled word goes straight to gate + handler.
// Same handler, same gate class, same action handling and order. No shard regeneration: the guest pc is the key.
// (A hash, not a flat index: a title's import addresses span gigabytes.)
//
// verify: the call takes today's path (cache lookup) and the slot is compared with it, field by field; mismatches are
// counted and the first 8 printed. A line every 2^20 calls gives calls and mismatches.
//
// Needs NWIIU_LEAN_IMPORT and NWIIU_GX2_LEAN's import bit, like the other classes. A registration (imports,
// handlers or fast handlers grow) rebuilds the table on the next lookup; old tables stay alive (another host thread
// may still read one).

#include "runtime/import_cache.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

namespace nwii::runtime::importslots {

enum class Mode : int { off = 0, on = 1, verify = 2 };

// -1 = follow NWIIU_NX_IMPORT_SLOTS, else a Mode (tests).
inline std::atomic<int>& override_storage() {
    static std::atomic<int> v{-1};
    return v;
}
inline void set_override(int mode) { override_storage().store(mode, std::memory_order_relaxed); }
inline Mode mode() {
    const int forced = override_storage().load(std::memory_order_relaxed);
    if (forced >= 0) return static_cast<Mode>(forced);
    static const Mode m = [] {
        const char* v = std::getenv("NWIIU_NX_IMPORT_SLOTS");
        if (v == nullptr) return Mode::off;
        if (std::strcmp(v, "1") == 0) return Mode::on;
        if (std::strcmp(v, "verify") == 0) return Mode::verify;
        return Mode::off;
    }();
    return m;
}
// verify: slots that differ from the cache's binding (all threads).
inline std::atomic<uint64_t>& mismatches() {
    static std::atomic<uint64_t> v{0};
    return v;
}
// tests only (negative control of verify): tables built from now on carry a wrong GX2 kind.
inline std::atomic<bool>& corrupt_for_test() {
    static std::atomic<bool> v{false};
    return v;
}
// Imports found in a slot table on the calling thread (tests).
uint64_t hits();

struct Table {
    uint64_t owner{};
    size_t imports{}, handlers{}, fast{};
    uint32_t mask{}, shift{};           // index size - 1 (a power of two >= 4 x imports), 32 - log2(size)
    std::vector<uint32_t> index;        // open addressing: slot + 1, 0 = empty
    std::vector<ImportBinding> slots;

    bool current(uint64_t o, size_t i, size_t h, size_t f) const {
        return owner == o && imports == i && handlers == h && fast == f;
    }
    uint32_t home(uint32_t pc) const { return (pc * 0x9E3779B1u) >> shift; }
    const ImportBinding* find(uint32_t pc) const {
        for (uint32_t at = home(pc);; at = (at + 1) & mask) {
            const uint32_t slot = index[at];
            if (slot == 0) return nullptr;
            if (slots[slot - 1].pc == pc) return &slots[slot - 1];
        }
    }
};

// The current table of (owner, maps), building it when needed. Never null.
inline const Table* bind(uint64_t owner, const decltype(ExecutionImage::imports)& imports,
                         const std::map<uint32_t, HleHandler>& handlers,
                         const std::map<uint32_t, FastHleBinding>& fast) {
    static std::mutex mutex;
    static std::vector<std::unique_ptr<Table>> tables;
    const std::lock_guard<std::mutex> lock(mutex);
    for (const auto& t : tables)
        if (t->current(owner, imports.size(), handlers.size(), fast.size())) return t.get();
    auto table = std::make_unique<Table>();
    table->owner = owner;
    table->imports = imports.size();
    table->handlers = handlers.size();
    table->fast = fast.size();
    uint32_t bits = 4;
    while ((size_t{1} << bits) < imports.size() * 4) ++bits;
    table->mask = (1u << bits) - 1;
    table->shift = 32 - bits;
    table->index.assign(size_t{1} << bits, 0);
    table->slots.reserve(imports.size());
    for (const auto& [pc, target] : imports) {
        table->slots.push_back(make_import_binding(pc, target, handlers, &fast));
        if (corrupt_for_test().load(std::memory_order_relaxed)) table->slots.back().gx2 ^= 1;
        uint32_t at = table->home(pc);
        while (table->index[at] != 0) at = (at + 1) & table->mask;
        table->index[at] = static_cast<uint32_t>(table->slots.size());
    }
    static int reports = 0;
    if (reports < 4) {
        ++reports;
        std::fprintf(stderr, "nximport-slots: bound %zu of %zu imports, table %u entries\n", table->slots.size(),
                     imports.size(), table->mask + 1);
    }
    tables.push_back(std::move(table));
    return tables.back().get();
}

}  // namespace nwii::runtime::importslots
