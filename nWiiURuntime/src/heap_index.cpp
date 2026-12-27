#include "runtime/heap_index.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace nwii::runtime::leaf::heapidx {
namespace {
inline uint8_t cr_unsigned(uint32_t a, uint32_t b, uint32_t xer) {
    return static_cast<uint8_t>((a < b ? 8u : a == b ? 2u : 4u) | (xer >> 31));
}
inline uint8_t cr_signed(int32_t a, int32_t b, uint32_t xer) {
    return static_cast<uint8_t>((a < b ? 8u : a == b ? 2u : 4u) | (xer >> 31));
}
inline void set(Outcome& o, uint32_t reg, uint32_t value) {
    o.gpr[reg] = value;
    o.gpr_mask |= uint32_t{1} << reg;
}
// Iterations of a loop of `per` instructions after which the budget check stops the walk: the walk
// stops after skip iteration K = ceil(limit / per) - 1 (0-based) when that iteration continues.
inline uint64_t budget_iteration(uint64_t limit, uint64_t per) {
    if (limit == 0) return 0;
    return (limit + per - 1) / per - 1;
}
}  // namespace

int parse_mode(const char* v) {
    if (v == nullptr || v[0] == '\0' || std::strcmp(v, "0") == 0) return 0;
    return std::strcmp(v, "verify") == 0 ? 2 : 1;
}
int mode() {
    static const int m = parse_mode(std::getenv("NWIIU_HLE_LEAF_INDEX"));
    return m;
}

bool same(const Outcome& a, const Outcome& b) {
    if (a.ok != b.ok) return false;
    if (!a.ok) return true;
    if (a.gpr_mask != b.gpr_mask || a.cr0_set != b.cr0_set || a.ca_clear != b.ca_clear ||
        a.lr_set != b.lr_set || a.pc != b.pc || a.count != b.count || a.partial != b.partial ||
        a.mem_n != b.mem_n)
        return false;
    for (uint32_t m = a.gpr_mask; m != 0; m &= m - 1) {
        const int i = __builtin_ctz(m);
        if (a.gpr[i] != b.gpr[i]) return false;
    }
    if (a.cr0_set && a.cr0 != b.cr0) return false;
    if (a.lr_set && a.lr != b.lr) return false;
    return true;
}

// ---- FreeList ----------------------------------------------------------------------------------

void FreeList::assign(std::vector<Node> all) {
    buckets_.clear();
    maxes_.clear();
    count_ = all.size();
    for (size_t i = 0; i < all.size(); i += kBucket) {
        const size_t e = std::min(all.size(), i + kBucket);
        buckets_.emplace_back(all.begin() + static_cast<std::ptrdiff_t>(i),
                              all.begin() + static_cast<std::ptrdiff_t>(e));
    }
    maxes_.resize(buckets_.size());
    for (size_t b = 0; b < buckets_.size(); ++b) fix_bucket(b);
    valid_ = true;
}

void FreeList::fix_bucket(size_t b) {
    uint32_t mx = 0;
    for (const Node& n : buckets_[b]) mx = std::max(mx, n.size);
    maxes_[b] = mx;
}

std::vector<Node> FreeList::nodes() const {
    std::vector<Node> out;
    for (const auto& b : buckets_) out.insert(out.end(), b.begin(), b.end());
    return out;
}

bool FreeList::build(uint32_t head, const GuestMemory& m, uint32_t hook) {
    invalidate();
    std::vector<Node> all;
    uint32_t cur = head;
    try {
        while (cur != 0) {
            if (all.size() >= kMaxNodes) return false;
            if (!all.empty() && cur <= all.back().addr) return false;  // unordered or cyclic
            Node n{cur, m.read32(cur + 4, hook), m.read32(cur + 0xC, hook)};
            all.push_back(n);
            cur = n.next;
        }
    } catch (const GuestFault&) {
        return false;
    }
    assign(std::move(all));
    return true;
}

std::optional<FreeList::Pos> FreeList::find(uint32_t a) const {
    if (buckets_.empty()) return std::nullopt;
    // last bucket whose first address <= a
    size_t lo = 0, hi = buckets_.size();
    while (hi - lo > 1) {
        const size_t mid = (lo + hi) / 2;
        if (buckets_[mid].front().addr <= a) lo = mid;
        else hi = mid;
    }
    const auto& bk = buckets_[lo];
    const auto it = std::lower_bound(bk.begin(), bk.end(), a,
                                     [](const Node& n, uint32_t v) { return n.addr < v; });
    if (it == bk.end() || it->addr != a) return std::nullopt;
    return Pos{lo, static_cast<size_t>(it - bk.begin())};
}

bool FreeList::next_pos(Pos& p) const {
    if (++p.i < buckets_[p.b].size()) return true;
    p.i = 0;
    return ++p.b < buckets_.size();
}

bool FreeList::head_matches(uint32_t head_ptr, const GuestMemory& m, uint32_t hook) const {
    try {
        const uint32_t head = m.read32(head_ptr, hook);
        if (count_ == 0) return head == 0;
        const Node& f = buckets_.front().front();
        if (head != f.addr) return false;
        return m.read32(head + 4, hook) == f.size && m.read32(head + 0xC, hook) == f.next;
    } catch (const GuestFault&) {
        return false;
    }
}

bool FreeList::repair(uint32_t site, uint32_t head_ptr, const GuestMemory& m, uint32_t hook,
                      uint64_t& nodes) {
    if (!valid_) return false;
    const auto sp = find(site);
    if (!sp) return false;
    // predecessor of the site (none: the site is the first node; the chain starts at the real head)
    std::optional<Pos> pred;
    if (sp->i > 0) pred = Pos{sp->b, sp->i - 1};
    else if (sp->b > 0) pred = Pos{sp->b - 1, buckets_[sp->b - 1].size() - 1};
    std::vector<Node> fresh;
    std::optional<Pos> stop;  // first unchanged index node past the site (nullopt: list end)
    try {
        uint32_t cur = pred ? at(*pred).addr : m.read32(head_ptr, hook);
        while (cur != 0) {
            if (fresh.size() >= kMaxRepair) return false;
            const Node n{cur, m.read32(cur + 4, hook), m.read32(cur + 0xC, hook)};
            ++nodes;
            if (cur > site) {
                if (const auto x = find(cur)) {
                    const Node& old = at(*x);
                    if (old.size == n.size && old.next == n.next) {
                        stop = x;
                        break;
                    }
                }
            }
            if (!fresh.empty() && cur <= fresh.back().addr) return false;
            fresh.push_back(n);
            cur = n.next;
        }
    } catch (const GuestFault&) {
        return false;
    }
    if (pred && (fresh.empty() || fresh.front().addr != at(*pred).addr)) return false;
    // splice: index range [first, stop) := fresh
    const Pos first = pred ? *pred : Pos{0, 0};
    const Pos end = stop ? *stop : Pos{buckets_.size() - 1, buckets_.back().size()};
    if (stop && !fresh.empty() && fresh.back().addr >= at(*stop).addr) return false;
    size_t removed = 0;
    if (first.b == end.b) {
        auto& bk = buckets_[first.b];
        removed = end.i - first.i;
        bk.erase(bk.begin() + static_cast<std::ptrdiff_t>(first.i),
                 bk.begin() + static_cast<std::ptrdiff_t>(end.i));
        bk.insert(bk.begin() + static_cast<std::ptrdiff_t>(first.i), fresh.begin(), fresh.end());
    } else {
        auto& fb = buckets_[first.b];
        removed += fb.size() - first.i;
        fb.erase(fb.begin() + static_cast<std::ptrdiff_t>(first.i), fb.end());
        fb.insert(fb.end(), fresh.begin(), fresh.end());
        for (size_t b = first.b + 1; b < end.b; ++b) {
            removed += buckets_[b].size();
            buckets_[b].clear();
        }
        auto& eb = buckets_[end.b];
        removed += end.i;
        eb.erase(eb.begin(), eb.begin() + static_cast<std::ptrdiff_t>(end.i));
    }
    count_ = count_ - removed + fresh.size();
    // maxes of the touched buckets (first grew or shrank, end only shrank), then split a large first
    fix_bucket(first.b);
    if (end.b != first.b && end.b < buckets_.size()) fix_bucket(end.b);
    for (size_t b = first.b; buckets_[b].size() > 2 * kBucket; ++b) {
        std::vector<Node> tail(buckets_[b].begin() + static_cast<std::ptrdiff_t>(kBucket), buckets_[b].end());
        buckets_[b].resize(kBucket);
        buckets_.insert(buckets_.begin() + static_cast<std::ptrdiff_t>(b) + 1, std::move(tail));
        maxes_.insert(maxes_.begin() + static_cast<std::ptrdiff_t>(b) + 1, 0);
        fix_bucket(b);
        fix_bucket(b + 1);
    }
    for (size_t b = buckets_.size(); b-- > 0;) {
        if (buckets_[b].empty()) {
            buckets_.erase(buckets_.begin() + static_cast<std::ptrdiff_t>(b));
            maxes_.erase(maxes_.begin() + static_cast<std::ptrdiff_t>(b));
        }
    }
    return true;
}

std::optional<Outcome> FreeList::fit(const Params& p, const CPUContext& cpu, uint32_t start,
                                     uint32_t hook, uint64_t limit, uint64_t& skipped) const {
    const auto sp = find(start);
    if (!sp) return std::nullopt;
    const uint32_t req = cpu.gpr[p.key];
    // target: relative index of the first node with size >= req (found) or of the last node (end)
    const uint64_t K = budget_iteration(limit, 6);
    Pos cur = *sp;
    uint64_t k = 0;
    bool found = false;
    Pos last = cur;
    // scan the rest of the start bucket, then whole buckets by their max, then inside the hit bucket
    for (;;) {
        const auto& bk = buckets_[cur.b];
        if (cur.i == 0 && maxes_[cur.b] < req && k + bk.size() <= K) {
            k += bk.size();
            last = Pos{cur.b, bk.size() - 1};
            if (cur.b + 1 >= buckets_.size()) {
                --k;  // k = relative index of the last node
                break;
            }
            cur = Pos{cur.b + 1, 0};
            continue;
        }
        last = cur;
        if (bk[cur.i].size >= req) {
            found = true;
            break;
        }
        if (k >= K) break;  // budget stop after this iteration (if it continues)
        Pos nx = cur;
        if (!next_pos(nx)) break;  // end: k = last node
        cur = nx;
        ++k;
    }
    Outcome o;
    const Node& n = at(last);
    bool at_end = false;
    if (!found) {
        Pos nx = last;
        at_end = !next_pos(nx);
    }
    if (found) {
        set(o, p.tmp, n.size);
        o.cr0 = cr_unsigned(n.size, req, cpu.xer);
        o.pc = p.exit_a;
        set(o, p.node, n.addr);
        o.count = 6 * k + 3;
    } else if (at_end) {
        set(o, p.tmp, n.size);
        o.cr0 = cr_signed(0, 0, cpu.xer);
        o.pc = p.exit_b;
        set(o, p.node, 0);
        o.count = 6 * (k + 1);
    } else {  // partial after iteration k == K
        Pos nx = last;
        next_pos(nx);
        const uint32_t na = at(nx).addr;
        set(o, p.tmp, n.size);
        o.cr0 = cr_signed(static_cast<int32_t>(na), 0, cpu.xer);
        o.pc = hook;
        o.partial = true;
        set(o, p.node, na);
        o.count = 6 * (k + 1);
    }
    skipped = k;
    o.cr0_set = true;
    o.ok = true;
    return o;
}

std::optional<Outcome> FreeList::addr(const Params& p, const CPUContext& cpu, uint32_t start,
                                      uint32_t hook, uint64_t limit, uint64_t& skipped) const {
    const auto sp = find(start);
    if (!sp) return std::nullopt;
    const uint32_t blk = cpu.gpr[p.key];
    const uint64_t K = budget_iteration(limit, 7);
    Pos cur = *sp;
    uint64_t k = 0;
    bool below = false;
    Pos last = cur;
    for (;;) {
        const auto& bk = buckets_[cur.b];
        if (cur.i == 0 && bk.back().addr <= blk && k + bk.size() <= K) {
            k += bk.size();
            last = Pos{cur.b, bk.size() - 1};
            if (cur.b + 1 >= buckets_.size()) {
                --k;
                break;
            }
            cur = Pos{cur.b + 1, 0};
            continue;
        }
        last = cur;
        if (blk < bk[cur.i].addr) {
            below = true;
            break;
        }
        if (k >= K) break;
        Pos nx = cur;
        if (!next_pos(nx)) break;
        cur = nx;
        ++k;
    }
    Outcome o;
    const Node& n = at(last);
    bool at_end = false;
    if (!below) {
        Pos nx = last;
        at_end = !next_pos(nx);
    }
    if (below) {
        if (k > 0) set(o, p.tmp, n.addr);
        o.cr0 = cr_unsigned(blk, n.addr, cpu.xer);
        o.pc = p.exit_a;
        set(o, p.node, n.addr);
        o.count = 7 * k + 2;
    } else if (at_end) {
        set(o, p.tmp, 0);
        o.cr0 = cr_signed(0, 0, cpu.xer);
        o.pc = p.exit_b;
        set(o, p.node, n.addr);
        o.count = 7 * k + 5;
    } else {
        Pos nx = last;
        next_pos(nx);
        const uint32_t na = at(nx).addr;
        set(o, p.tmp, na);
        o.cr0 = cr_signed(static_cast<int32_t>(na), 0, cpu.xer);
        o.pc = hook;
        o.partial = true;
        set(o, p.node, na);
        o.count = 7 * (k + 1);
    }
    skipped = k;
    o.cr0_set = true;
    o.ok = true;
    return o;
}

// ---- Registry ----------------------------------------------------------------------------------

std::optional<Outcome> Registry::run(const Params& p, const CPUContext& cpu, const GuestMemory& m,
                                     uint32_t hook, uint64_t limit, uint32_t heap, uint32_t head_off) {
    if (p.kind != Kind::fit && p.kind != Kind::addr) return std::nullopt;
    const uint32_t start = cpu.gpr[p.node];
    if (start == 0 || heap == 0) return std::nullopt;
    ++stats_.queries;
    Heap& h = heaps_[heap];
    const uint32_t head_ptr = heap + head_off;
    if (h.list.valid() && h.pending != 0) {
        uint64_t n = 0;
        const bool ok = h.list.repair(h.pending, head_ptr, m, hook, n);
        stats_.repair_nodes += n;
        ++stats_.repairs;
        if (!ok) h.list.invalidate();
    }
    h.pending = 0;
    std::optional<Outcome> out;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!h.list.valid() || !h.list.head_matches(head_ptr, m, hook)) {
            uint32_t head = 0;
            try {
                head = m.read32(head_ptr, hook);
            } catch (const GuestFault&) {
                ++stats_.fallbacks;
                return std::nullopt;
            }
            ++stats_.rebuilds;
            if (!h.list.build(head, m, hook)) {
                ++stats_.fallbacks;
                return std::nullopt;
            }
            stats_.rebuild_nodes += h.list.size();
        }
        uint64_t skipped = 0;
        out = p.kind == Kind::fit ? h.list.fit(p, cpu, start, hook, limit, skipped)
                                  : h.list.addr(p, cpu, start, hook, limit, skipped);
        if (out) {
            stats_.skipped_nodes += skipped;
            return out;
        }
        h.list.invalidate();  // start node unknown: rebuild once
    }
    ++stats_.fallbacks;
    return std::nullopt;
}

void Registry::note_result(uint32_t heap, uint32_t site) {
    const auto it = heaps_.find(heap);
    if (it == heaps_.end()) return;
    it->second.pending = site;
}

void Registry::invalidate_all() {
    for (auto& [heap, h] : heaps_) {
        h.list.invalidate();
        h.pending = 0;
    }
}

}  // namespace nwii::runtime::leaf::heapidx
