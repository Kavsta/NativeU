#pragma once
// nxdrawfast (2026-12-26) NWIIU_NX_UNIFORM_REUSE=1|verify (default off): read-only uniform bytes reuse in the Switch
// SDL_GPU shim. A uniform push whose content hash + length equal a push already written into this command buffer's
// uniform ring binds that earlier ring slot instead of copying the bytes again. The ring is append-only between two
// acquires of the command buffer (slots are never rewritten while the buffer records; the zero ring re-zeroes only at
// acquire), so an earlier slot still holds exactly those bytes; the table is cleared at every acquire. Today's
// UNIFORM_SKIP only catches a push equal to the binding's previous push; this catches A B A B patterns (two materials
// alternating, the same image on vertex and fragment of different draws). verify = copy as before and compare the
// old slot with the new one (mismatch counter, must stay 0). Same 64-bit content-hash trust as UNIFORM_SKIP.
// Pure (host-testable): a 64-entry, 2-way table.
#include <array>
#include <cstdint>
#include <vector>

namespace nwii::nx::ureuse {

enum class Mode : uint8_t { off, on, verify };
inline Mode parse(const char* v) {
    if (v == nullptr || v[0] == '\0') return Mode::off;
    if (v[0] == '1') return Mode::on;
    if (v[0] == 'v') return Mode::verify;
    return Mode::off;
}

struct Entry {
    uint64_t hash{0};
    uint32_t length{0};
    uint32_t size{0};    // bound (aligned) size
    uint64_t gpu{0};
    uint8_t* cpu{nullptr};
    uint32_t gen{0};     // table generation it was written in (0 = never)
    uint32_t age{0};     // insertion stamp, the older way is replaced
};

class Table {
public:
    static constexpr uint32_t kSets = 32, kWays = 2;
    static constexpr uint32_t kWideSets = 512;  // nxdrawdirect NWIIU_NX_DD_REUSE
    explicit Table(bool wide = false) : sets_(wide ? kWideSets : kSets), nsets_(wide ? kWideSets : kSets) {}
    uint32_t sets() const { return nsets_; }
    const Entry* find(uint64_t hash, uint32_t length) const {
        const auto& set = sets_[index(hash)];
        for (const auto& e : set)
            if (e.gen == gen_ && e.hash == hash && e.length == length) return &e;
        return nullptr;
    }
    void put(uint64_t hash, uint32_t length, uint32_t size, uint64_t gpu, uint8_t* cpu) {
        auto& set = sets_[index(hash)];
        Entry* slot = nullptr;
        for (auto& e : set)
            if (e.gen == gen_ && e.hash == hash && e.length == length) slot = &e;  // refresh in place
        if (slot == nullptr) {
            for (auto& e : set)
                if (e.gen != gen_) { slot = &e; break; }
        }
        if (slot == nullptr) slot = set[0].age <= set[1].age ? &set[0] : &set[1];
        *slot = Entry{hash, length, size, gpu, cpu, gen_, ++stamp_};
    }
    // New command buffer recording: every entry is stale (O(1); wrap of the 32-bit generation clears for real).
    void clear() {
        if (++gen_ == 0) {
            for (auto& set : sets_) set = {};
            gen_ = 1;
        }
    }
    uint32_t generation() const { return gen_; }

private:
    uint32_t index(uint64_t h) const { return uint32_t((h ^ (h >> 29) ^ (h >> 47)) % nsets_); }
    std::vector<std::array<Entry, kWays>> sets_;
    uint32_t nsets_;
    uint32_t gen_{1};
    uint32_t stamp_{0};
};

}  // namespace nwii::nx::ureuse
