#include "runtime/companion_blocks.h"

#include "runtime/patch_guard.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace nwii::runtime {
namespace {
bool env_is_one(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && std::string_view(value) == "1";
}

template<class Map>
bool any_in_range(const Map& entries, uint32_t start, uint64_t end) {
    const auto found = entries.lower_bound(start);
    return found != entries.end() && found->first < end;
}
}

std::span<const CompanionBlock>& companion_catalog() {
    static std::span<const CompanionBlock> catalog;
    return catalog;
}

bool companion_enabled() {
    static const bool on = env_is_one("NWIIU_COMPANION_NATIVE");
    return on;
}

bool companion_lockstep() {
    static const bool on = [] {
        const char* value = std::getenv("NWIIU_COMPANION_VERIFY");
        return value != nullptr && std::string_view(value) == "2";
    }();
    return on;
}

bool companion_verify() {
    static const bool on = env_is_one("NWIIU_COMPANION_VERIFY") || companion_lockstep();
    return on;
}

CompanionInstall install_companion_blocks(Executor& executor, ExecutionImage& image,
                                          std::span<const CompanionBlock> blocks, bool verify) {
    CompanionInstall result;
    result.offered = blocks.size();
    if (!image.memory.has_arena()) {
        result.blocked = blocks.size();
        return result;
    }
    for (const auto& block : blocks) {
        const uint64_t bytes = uint64_t{block.count} * 4;
        const uint64_t end = uint64_t{block.address} + bytes;
        if (block.thunk == nullptr || block.bytes == nullptr || block.count == 0 ||
            block.count > kCompanionMaxInstructions || (block.address & 3u) != 0 ||
            end > (uint64_t{1} << 32) || (verify && block.verify == nullptr)) {
            ++result.blocked;
            continue;
        }
        const auto size = static_cast<uint32_t>(bytes);
        const uint8_t* live = nullptr;
        bool mapped = true;
        try {
            live = image.memory.checked_span(block.address, size, block.address, MemoryAccess::execute);
        } catch (const GuestFault&) {
            mapped = false;
        }
        if (!mapped || live == nullptr) {
            ++result.blocked;
            continue;
        }
        // Text the guest can write is never baked: nothing would tell the block about a change.
        // Word by word: a range over two mappings is writable when either is.
        bool writable = false;
        for (uint32_t pc = block.address; !writable && pc < end; pc += 4) {
            try {
                static_cast<void>(image.memory.checked_span(pc, 4, pc, MemoryAccess::write));
                writable = true;
            } catch (const GuestFault&) {
            }
        }
        if (writable) {
            ++result.blocked;
            continue;
        }
        if (std::memcmp(live, block.bytes, size) != 0) {
            ++result.changed;
            continue;
        }
        // A loader-routed branch is fine only as the block's last instruction, and only with the
        // target the generator gave it: the loader leaves the code word alone, so the byte
        // compare above says nothing about where it goes. An import address, a host patch or
        // another native block anywhere in the range belongs to the dispatcher.
        const uint32_t last = block.address + size - 4;
        bool routed_inside = false;
        bool routed_last = false;
        uint32_t routed_target = 0;
        for (auto it = image.branch_overrides.lower_bound(block.address);
             it != image.branch_overrides.end() && it->first < end; ++it) {
            if (it->first != last) {
                routed_inside = true;
            } else {
                routed_last = true;
                routed_target = it->second;
            }
        }
        const bool routed_differs = routed_last != block.routed ||
                                    (routed_last && routed_target != block.routed_target);
        bool patched = range_has_patch(block.address, block.count);
        bool native = false;
        for (uint32_t pc = block.address; pc < end; pc += 4) {
            patched = patched || executor.is_patched(pc);
            native = native || executor.has_native(pc);
        }
        if (routed_inside || routed_differs || patched || native ||
            any_in_range(image.imports, block.address, end)) {
            ++result.blocked;
            continue;
        }
        executor.register_native(block.address, block.count, verify ? block.verify : block.thunk);
        ++result.installed;
    }
    return result;
}

void verify_companion_block(const CPUContext& cpu, GuestMemory& memory, const uint8_t* bytes,
                            uint32_t count) {
    const uint8_t* live = nullptr;
    try {
        live = memory.checked_span(cpu.pc, count * 4, cpu.pc, MemoryAccess::execute);
    } catch (const GuestFault&) {
    }
    if (live == nullptr || std::memcmp(live, bytes, size_t{count} * 4) != 0 ||
        range_has_patch(cpu.pc, count)) {
        std::fprintf(stderr, "COMPANION-VERIFY changed code under a native block pc=%08X count=%u\n",
                     cpu.pc, count);
        std::abort();
    }
}

namespace {
std::atomic<Executor*> g_lockstep_executor{nullptr};
struct LockstepCounters {
    std::atomic<uint64_t> blocks{}, mismatches{}, bails{}, left{}, unbounded{}, distinct{};
} g_lockstep;
std::mutex g_lockstep_seen_mutex;
std::unordered_set<uint32_t> g_lockstep_seen;  // block addresses compared at least once

struct StoredBytes {
    uint8_t* at;
    uint32_t address;
    uint32_t bytes;
    std::array<uint8_t, 128> before;
    std::array<uint8_t, 128> after;
};

void lockstep_report(uint32_t pc, uint32_t count, const char* what, uint64_t interpreter, uint64_t block) {
    if (g_lockstep.mismatches.fetch_add(1, std::memory_order_relaxed) < 32) {
        std::fprintf(stderr, "COMPANION-LOCKSTEP mismatch pc=%08X count=%u %s interpreter=%llX block=%llX\n",
                     pc, count, what, static_cast<unsigned long long>(interpreter),
                     static_cast<unsigned long long>(block));
    }
}

// False when the states differ (first difference reported).
bool lockstep_same(uint32_t pc, uint32_t count, const CPUContext& a, const CPUContext& b) {
    char name[24];
    for (size_t i = 0; i < a.gpr.size(); ++i) {
        if (a.gpr[i] != b.gpr[i]) {
            std::snprintf(name, sizeof name, "r%zu", i);
            lockstep_report(pc, count, name, a.gpr[i], b.gpr[i]);
            return false;
        }
    }
    for (size_t i = 0; i < a.fpr.size(); ++i) {
        for (size_t half = 0; half < 2; ++half) {
            if (a.fpr[i][half] != b.fpr[i][half]) {
                std::snprintf(name, sizeof name, "f%zu.%zu", i, half);
                lockstep_report(pc, count, name, a.fpr[i][half], b.fpr[i][half]);
                return false;
            }
        }
    }
    for (size_t i = 0; i < a.cr.size(); ++i) {
        if (a.cr[i] != b.cr[i]) {
            std::snprintf(name, sizeof name, "cr%zu", i);
            lockstep_report(pc, count, name, a.cr[i], b.cr[i]);
            return false;
        }
    }
    for (size_t i = 0; i < a.gqr.size(); ++i) {
        if (a.gqr[i] != b.gqr[i]) {
            std::snprintf(name, sizeof name, "gqr%zu", i);
            lockstep_report(pc, count, name, a.gqr[i], b.gqr[i]);
            return false;
        }
    }
    const struct { const char* name; uint64_t a, b; } scalars[] = {
        {"xer", a.xer, b.xer}, {"lr", a.lr, b.lr}, {"ctr", a.ctr, b.ctr}, {"pc", a.pc, b.pc},
        {"fpscr", a.fpscr, b.fpscr}, {"instruction_count", a.instruction_count, b.instruction_count},
        {"reservation_valid", a.reservation_valid, b.reservation_valid},
        {"reservation_address", a.reservation_valid ? a.reservation_address : 0,
         b.reservation_valid ? b.reservation_address : 0},
        {"reservation_value", a.reservation_valid ? a.reservation_value : 0,
         b.reservation_valid ? b.reservation_value : 0},
        {"running", a.running, b.running},
    };
    for (const auto& scalar : scalars) {
        if (scalar.a != scalar.b) {
            lockstep_report(pc, count, scalar.name, scalar.a, scalar.b);
            return false;
        }
    }
    return true;
}

void lockstep_block(Executor& executor, CPUContext& cpu, GuestMemory& memory, const uint8_t* bytes,
                    uint32_t count, NativeThunk thunk) {
    const CPUContext entry = cpu;
    const uint32_t start = cpu.pc;
    std::vector<StoredBytes> stores;
    bool bounded = true;
    bool left = false;
    for (uint32_t i = 0; i < count; ++i) {
        if (cpu.pc != start + i * 4 || !cpu.running) {
            left = true;  // an exception redirected the interpreter out of the block
            break;
        }
        const uint8_t* p = bytes + size_t{i} * 4;
        const uint32_t word = (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
        uint32_t address = 0, length = 0;
        bool known = true;
        if (companion_store_range(word, cpu, address, length, known)) {
            if (!known) {
                bounded = false;
            } else if (bounded) {
                StoredBytes stored{};
                try {
                    stored.at = memory.checked_span(address, length, cpu.pc, MemoryAccess::write);
                } catch (const GuestFault&) {
                    stored.at = nullptr;  // the step below faults the same way
                }
                if (stored.at != nullptr) {
                    stored.address = address;
                    stored.bytes = length;
                    std::memcpy(stored.before.data(), stored.at, length);
                    stores.push_back(stored);
                } else {
                    // The probe is the widest the store can be (a quantized store may write less):
                    // if the step below succeeds anyway, its bytes were not saved. Interpret only.
                    bounded = false;
                }
            }
        }
        try {
            executor.step(cpu);
        } catch (...) {
            // The interpreter's state stands (nothing was undone yet); nothing is compared.
            g_lockstep.left.fetch_add(1, std::memory_order_relaxed);
            throw;
        }
    }
    if (!bounded) {
        g_lockstep.unbounded.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (left) {
        g_lockstep.left.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    // Undo the interpreter's stores (newest first), run the block from the entry state, compare,
    // then put the interpreter's bytes back: its result is the one the guest keeps.
    for (auto& stored : stores) std::memcpy(stored.after.data(), stored.at, stored.bytes);
    for (auto it = stores.rbegin(); it != stores.rend(); ++it) std::memcpy(it->at, it->before.data(), it->bytes);
    CPUContext shadow = entry;
    bool faulted = false;
    try {
        thunk(shadow, memory);
    } catch (...) {
        faulted = true;  // reported below; the interpreter's bytes still go back
    }
    if (faulted) {
        lockstep_report(start, count, "block-fault", 0, 1);
    } else if (shadow.native_bail != 0) {
        g_lockstep.bails.fetch_add(1, std::memory_order_relaxed);
    } else {
        const uint64_t compared = g_lockstep.blocks.fetch_add(1, std::memory_order_relaxed) + 1;
        {
            const std::lock_guard lock(g_lockstep_seen_mutex);
            if (g_lockstep_seen.insert(start).second) g_lockstep.distinct.fetch_add(1, std::memory_order_relaxed);
        }
        if ((compared & ((uint64_t{1} << 22) - 1)) == 0) {  // progress: a killed run has no exit line
            std::fprintf(stderr, "COMPANION-LOCKSTEP progress blocks=%llu distinct=%llu mismatches=%llu bails=%llu left=%llu unbounded=%llu\n",
                         static_cast<unsigned long long>(compared),
                         static_cast<unsigned long long>(g_lockstep.distinct.load()),
                         static_cast<unsigned long long>(g_lockstep.mismatches.load()),
                         static_cast<unsigned long long>(g_lockstep.bails.load()),
                         static_cast<unsigned long long>(g_lockstep.left.load()),
                         static_cast<unsigned long long>(g_lockstep.unbounded.load()));
        }
        if (lockstep_same(start, count, cpu, shadow)) {
            for (const auto& stored : stores) {
                if (std::memcmp(stored.at, stored.after.data(), stored.bytes) != 0) {
                    uint64_t a = 0, b = 0;
                    for (uint32_t k = 0; k < stored.bytes && k < 8; ++k) {
                        a = (a << 8) | stored.after[k];
                        b = (b << 8) | stored.at[k];
                    }
                    char name[32];
                    std::snprintf(name, sizeof name, "store@%08X/%u", stored.address, stored.bytes);
                    lockstep_report(start, count, name, a, b);
                    break;
                }
            }
        }
    }
    for (const auto& stored : stores) std::memcpy(stored.at, stored.after.data(), stored.bytes);
}
} // namespace

bool companion_store_range(uint32_t word, const CPUContext& cpu, uint32_t& address, uint32_t& bytes,
                           bool& bounded) {
    const uint32_t opcode = word >> 26;
    const uint32_t rs = (word >> 21) & 31u;
    const uint32_t ra = (word >> 16) & 31u;
    const uint32_t rb = (word >> 11) & 31u;
    const uint32_t base = ra == 0 ? 0 : cpu.gpr[ra];
    const uint32_t displaced = base + static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(word & 0xFFFFu)));
    const uint32_t indexed = base + cpu.gpr[rb];
    bounded = true;
    switch (opcode) {
    case 36: case 37: case 52: case 53: address = displaced; bytes = 4; return true;  // stw(u) stfs(u)
    case 38: case 39: address = displaced; bytes = 1; return true;                    // stb(u)
    case 44: case 45: address = displaced; bytes = 2; return true;                    // sth(u)
    case 54: case 55: address = displaced; bytes = 8; return true;                    // stfd(u)
    case 47: address = displaced; bytes = (32 - rs) * 4; return true;                 // stmw
    case 60: case 61: {                                                               // psq_st(u)
        const uint32_t d = word & 0xFFFu;
        address = base + ((d & 0x800u) ? (d | 0xFFFFF000u) : d);
        bytes = 8;
        return true;
    }
    case 4: {
        const uint32_t xo6 = (word >> 1) & 0x3Fu;
        if (xo6 == 7 || xo6 == 39) { address = indexed; bytes = 8; return true; }     // psq_st(u)x
        if (((word >> 1) & 0x3FFu) == 1014) { address = indexed & ~31u; bytes = 32; return true; }  // dcbz_l
        return false;
    }
    case 31:
        switch ((word >> 1) & 0x3FFu) {
        case 151: case 183: case 662: case 663: case 695: case 983: case 150:        // stwx stwux stwbrx stfsx stfsux stfiwx stwcx.
            address = indexed; bytes = 4; return true;
        case 215: case 247: address = indexed; bytes = 1; return true;                // stbx stbux
        case 407: case 439: case 918: address = indexed; bytes = 2; return true;      // sthx sthux sthbrx
        case 727: case 759: address = indexed; bytes = 8; return true;                // stfdx stfdux
        case 1014: address = indexed & ~31u; bytes = 32; return true;                 // dcbz
        case 661: case 725: bounded = false; address = 0; bytes = 0; return true;     // stswx stswi
        default: return false;
        }
    default: return false;
    }
}

void set_companion_lockstep(Executor* executor) {
    g_lockstep_executor.store(executor, std::memory_order_release);
}

CompanionLockstep companion_lockstep_counts() {
    return {g_lockstep.blocks.load(), g_lockstep.mismatches.load(), g_lockstep.bails.load(),
            g_lockstep.left.load(), g_lockstep.unbounded.load(), g_lockstep.distinct.load()};
}

void run_companion_checked(CPUContext& cpu, GuestMemory& memory, const uint8_t* bytes, uint32_t count,
                           NativeThunk thunk) {
    verify_companion_block(cpu, memory, bytes, count);
    if (Executor* executor = g_lockstep_executor.load(std::memory_order_acquire)) {
        lockstep_block(*executor, cpu, memory, bytes, count, thunk);
        return;
    }
    thunk(cpu, memory);
}

} // namespace nwii::runtime
