#pragma once

// lock60c (2026-12-22) NWIIU_HLE_LEAF_INDEX=1|verify (default off; needs NWIIU_HLE_LEAF=1): an exact
// shadow index of an expanded-heap free list for the ExpHeapFitLoop / ExpHeapAddrLoop leaf hooks
// (runtime/leaf_hooks.h). The 1-4 respawn bursts spend 18-24 ms per frame in native walks of a long
// free list; with the index a walk is answered in O(n / 64) bucket steps over host memory instead of one
// guest cache line per node.
//
// Model. The free list is address ordered (insertion by address; an allocation replaces a node by a
// node inside its own block, or unlinks it). A walk reads only size (+4) and next (+0xC). The index keeps
// (addr, size, next) per node in address-ordered buckets with a per-bucket max size. The guest mutates
// the list only right after a walk, at the node the walk returned (alloc: split / unlink of the found
// node; free: insert / merge next to the node the address walk stopped at). So every walk first repairs
// the previous walk's site on that heap: it re-reads the real chain from the site's predecessor up to the
// first node past the site whose header is unchanged and splices that range. Then the real head (address
// and header) must equal the index's first node, else the index is rebuilt from the head (covers heap
// init / clear / insertion into an empty list, which happen without a walk). A start node that is not in
// the index, an unordered or cyclic chain, a fault or an over-long repair rebuilds or declines (the plain
// walk runs). The results are the plain walk's results bit for bit: registers, CR0, pc, instruction
// count and the budget stop (partial) point. NWIIU_HLE_LEAF_INDEX=verify runs both and counts mismatches
// (the walk result is applied). Pure guest-memory reads; backend independent.

#include "runtime/cpu_context.h"
#include "runtime/leaf_hooks.h"
#include "runtime/memory.h"

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace nwii::runtime::leaf::heapidx {

struct Node {
    uint32_t addr = 0, size = 0, next = 0;
};

struct Stats {
    uint64_t queries = 0, rebuilds = 0, rebuild_nodes = 0, repairs = 0, repair_nodes = 0,
             fallbacks = 0, verified = 0, mismatches = 0, skipped_nodes = 0;
};

// One heap's index.
class FreeList {
public:
    static constexpr size_t kBucket = 64;       // split at 2 * kBucket
    static constexpr size_t kMaxNodes = 1u << 20;
    static constexpr size_t kMaxRepair = 256;   // nodes re-read by one repair before rebuilding

    // Walks from `head` (0 = empty list). False: fault, cycle, unordered or too long (index empty).
    bool build(uint32_t head, const GuestMemory& m, uint32_t hook);
    // Repairs the range around `site` (a node address the previous walk returned). `head_ptr` = address
    // of the heap's free-list head word. False: the index could not be repaired (caller rebuilds).
    bool repair(uint32_t site, uint32_t head_ptr, const GuestMemory& m, uint32_t hook, uint64_t& nodes);
    // The real head (address + header) equals the first index node (both empty counts as equal).
    bool head_matches(uint32_t head_ptr, const GuestMemory& m, uint32_t hook) const;

    // Exact equivalents of leaf::run for Kind::fit / Kind::addr starting at `start` (must be a node).
    // nullopt: start not in the index.
    std::optional<Outcome> fit(const Params& p, const CPUContext& cpu, uint32_t start, uint32_t hook,
                               uint64_t limit, uint64_t& skipped) const;
    std::optional<Outcome> addr(const Params& p, const CPUContext& cpu, uint32_t start, uint32_t hook,
                                uint64_t limit, uint64_t& skipped) const;

    size_t size() const { return count_; }
    bool valid() const { return valid_; }
    void invalidate() { buckets_.clear(); maxes_.clear(); count_ = 0; valid_ = false; }
    std::vector<Node> nodes() const;  // tests

private:
    struct Pos {
        size_t b = 0, i = 0;
    };
    std::optional<Pos> find(uint32_t addr) const;
    const Node& at(Pos p) const { return buckets_[p.b][p.i]; }
    bool next_pos(Pos& p) const;
    void assign(std::vector<Node> all);
    void fix_bucket(size_t b);

    std::vector<std::vector<Node>> buckets_;
    std::vector<uint32_t> maxes_;
    size_t count_ = 0;
    bool valid_ = false;
};

// NWIIU_HLE_LEAF_INDEX at first use: 0 off, 1 index, 2 verify.
int mode();
int parse_mode(const char* v);

// Per-heap indexes + the pending repair site. Not thread safe (callers serialise).
class Registry {
public:
    // The fit / addr hook result for heap `heap` (free-list head word at heap + head_off). nullopt =
    // index unusable for this call (the caller runs the plain walk).
    std::optional<Outcome> run(const Params& p, const CPUContext& cpu, const GuestMemory& m,
                               uint32_t hook, uint64_t limit, uint32_t heap, uint32_t head_off);
    // Every applied result (index or walk) of a fit/addr hook on `heap` names the node where the guest
    // may mutate the list next: the node register of the result (0 = end: the last node, kept as is).
    void note_result(uint32_t heap, uint32_t site);
    // Any walk the index did not see (declined hook, guest-run loop): forget everything.
    void invalidate_all();
    Stats stats() const { return stats_; }
    void count_verify(bool mismatch) {
        ++stats_.verified;
        if (mismatch) ++stats_.mismatches;
    }

private:
    struct Heap {
        FreeList list;
        uint32_t pending = 0;  // site of the previous walk (0 = none)
        uint32_t last = 0;     // last node seen (end-of-list site)
    };
    std::map<uint32_t, Heap> heaps_;
    Stats stats_;
};

// Outcome equality used by verify mode and tests (every field the hook applies).
bool same(const Outcome& a, const Outcome& b);

}  // namespace nwii::runtime::leaf::heapidx
