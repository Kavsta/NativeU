#include "runtime/thread_role.h"
#include "runtime/native_hooks.h"
#include "runtime/cheats.h"
#include "runtime/env_cache.h"
#include "runtime/leaf_hooks.h"
#include "runtime/heap_index.h"
#include "runtime/bpe_hook.h"
#include "runtime/task_wait.h"
#include "runtime/rewrites.h"
#include "runtime/executor.h"
#include "runtime/lz.h"
#include "runtime/patch_bypass.h"
#include "runtime/feat_registry.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace nwii::runtime {
namespace {
// Yaz0/SZS, decoded one byte at a time by the guest: interpreting it costs
// billions of guest instructions per boot. This mirrors the guest semantics
// exactly — r3 = destination, r4 = stream with the decoded size at +0x04 and
// the payload at +0x10, returns the decoded size in r3. When a back-reference
// would overrun the remaining output budget the guest exits without copying it;
// so do we.
void yaz0_decode(CPUContext& cpu, GuestMemory& memory) {
    if (NWII_CACHED_GETENV("NWIIU_YAZ0_TRACE") != nullptr) {
        std::fprintf(stderr, "YAZ0-HLE dst=%08X src=%08X\n", cpu.gpr[3],
                     cpu.gpr[4]);
    }
    const uint32_t pc = cpu.pc;
    uint32_t dst = cpu.gpr[3];
    uint32_t src = cpu.gpr[4];
    const uint32_t size = memory.read32(src + 4, pc);
    src += 0x10;
    int64_t remaining = size;
    uint32_t flags = 0;
    uint32_t flag_bits = 0;
    while (remaining > 0) {
        if (flag_bits == 0) {
            flags = memory.read8(src++, pc);
            flag_bits = 8;
        }
        if ((flags & 0x80u) != 0) {
            memory.write8(dst++, memory.read8(src++, pc), pc);
            --remaining;
        } else {
            const uint32_t first = memory.read8(src++, pc);
            const uint32_t second = memory.read8(src++, pc);
            const uint32_t distance = (((first & 0x0Fu) << 8) | second) + 1;
            uint32_t length = first >> 4;
            if (length == 0) {
                length = memory.read8(src++, pc) + 0x10u;
            }
            length += 2;
            remaining -= length;
            if (remaining < 0) {
                break;
            }
            for (uint32_t index = 0; index < length; ++index, ++dst) {
                memory.write8(dst, memory.read8(dst - distance, pc), pc);
            }
        }
        flags <<= 1;
        --flag_bits;
    }
    cpu.gpr[3] = size;
    cpu.instruction_count += 32 + size / 8;
    cpu.pc = cpu.lr;
}


// ---- LZ11 token loop (NWIIU_HLE_LZ11=1|verify) -----------------------------
// Replaces an inlined Nintendo LZ11 decode loop (flag byte MSB first, 1 =
// back-reference; length forms 0x11+ / 0x111+ / hi+1, 12-bit distance). The
// guest loop copies one byte per block dispatch, which made it the top
// main-thread cost of Color Splash scene loads. Parameters name the guest
// registers: src (stream start), skip (header bytes before the tokens), cur
// (register the guest advances through the stream), dst, len (bytes to
// produce, counted down to 0), and exit (guest address after the loop).
// On exit the hook leaves cur = end of consumed stream, dst = dst + len,
// len = 0, exactly what the guest loop leaves in those registers. It never
// writes guest memory outside [dst, dst+len).
//
// The hook declines (runs the guest loop instead) when an in-place stream
// would be overwritten before it is read, the source ends early, or a
// reference reaches before readable memory.
//
// verify: the native result is computed but not written; the guest loop
// runs, and a checkpoint patch at `exit` compares output bytes, the three
// registers and a 64-byte guard band after the output. Mismatches are logged.
struct Lz11Params {
    uint32_t src = 4, skip = 0, cur = 4, dst = 3, len = 5, exit = 0;
    int mode = 0;  // NWIIU_HLE_LZ11 at registration: 1 = native, 2 = verify
};


struct Lz11Counters {
    std::atomic<uint64_t> calls{}, native{}, declined{}, verified{},
        mismatches{}, bytes{};
};
Lz11Counters g_lz11;

constexpr uint32_t kLz11Guard = 64;
constexpr size_t kLz11History = 0x1000;

struct Lz11Pending {
    uint32_t dst = 0, len = 0, src_end = 0;
    std::vector<uint8_t> expected;
    std::vector<uint8_t> guard;  // bytes after the output before the guest ran
};
struct Lz11Job;
// NWIIU_HLE_LEAF=verify: the state the guest code must reach at an exit.
struct LeafPending {
    uint32_t hook = 0;
    uint64_t active_key = 0;
    std::array<uint32_t, 32> gpr{};
    std::array<uint8_t, 8> cr{};
    uint32_t xer = 0, lr = 0, ctr = 0, pc = 0;
    uint64_t count = 0;
    uint32_t mem_n = 0;
    std::array<uint32_t, 2> mem_at{}, mem_value{};
    uint32_t copy_dst = 0;           // U16CopyLoop: the halfwords the guest must have stored
    std::vector<uint16_t> copy;
    uint32_t copy32_dst = 0;         // BiquadS32Loop: the words the guest must have stored
    std::vector<uint32_t> copy32;
    std::array<std::array<uint64_t, 2>, 32> fpr{};  // every FPR (both lanes) at the exit
};
struct HookState {
    std::mutex mutex;
    std::map<uint32_t, Lz11Params> params;
    std::map<uint32_t, uint32_t> exit_of;
    std::map<uint64_t, Lz11Pending> pending;
    std::map<uint64_t, std::shared_ptr<Lz11Job>> jobs;
    std::map<uint32_t, cheats::RegEdit> cheat_regs;  // CheatReg rows (NWIIU_CHEATS)
    // Leaf hooks (runtime/leaf_hooks.h). Parameters are written at
    // registration only, before the guest runs.
    int leaf_mode = 0;
    std::map<uint32_t, leaf::Params> leaf_params;
    std::map<uint32_t, bpe::Params> bpe_params;  // BpeLoop rows (NWIIU_HLE_BPE)
    // TaskWait / TaskSignal rows (NWIIU_REWRITES, runtime/task_wait.h): hook address -> row.
    std::map<uint32_t, TaskRow> task_rows;
    std::map<uint32_t, uint32_t> leaf_exit_of;
    std::map<uint64_t, LeafPending> leaf_pending;
    std::set<uint64_t> leaf_active;
    int leaf_fast = 0;  // nxsched NWIIU_NX_LEAF_FAST at registration: 0 off, 1 on, 2 verify
    // Rewrite rows (NWIIU_REWRITES, runtime/rewrites.h): hook address -> matched params.
    std::map<uint32_t, rewrites::Params> rewrite_params;
    bool rewrite_verify = false;
    leaf::heapidx::Registry leaf_index;  // lock60c NWIIU_HLE_LEAF_INDEX
};
std::mutex g_hook_states_mutex;
std::map<GuestMemory*, std::weak_ptr<HookState>> g_hook_states;

std::shared_ptr<HookState> hook_state_for(GuestMemory& memory) {
    // Leaf hooks run ~10^5 times per second in heap-heavy frames: remember
    // the last session per host thread (a weak reference, so an expired
    // session is never used).
    thread_local GuestMemory* t_memory = nullptr;
    thread_local std::weak_ptr<HookState> t_state;
    if (t_memory == &memory) {
        if (auto cached = t_state.lock()) return cached;
    }
    std::lock_guard lock(g_hook_states_mutex);
    const auto it = g_hook_states.find(&memory);
    if (it == g_hook_states.end()) throw std::runtime_error("native hook has no owning session");
    auto state = it->second.lock();
    if (!state) throw std::runtime_error("native hook session has expired");
    t_memory = &memory;
    t_state = state;
    return state;
}

int lz11_mode() {
    // Read at hook registration (not a hot path), uncached so tests can vary it.
    const char* raw = std::getenv("NWIIU_HLE_LZ11");
    if (raw == nullptr || raw[0] == '\0' || std::strcmp(raw, "0") == 0) {
        return 0;
    }
    return std::strcmp(raw, "verify") == 0 ? 2 : 1;
}

Lz11Params lz11_params_at(HookState& state, uint32_t address) {
    std::lock_guard lock(state.mutex);
    const auto found = state.params.find(address);
    if (found == state.params.end()) {
        throw std::runtime_error("Lz11Loop: no parameters for hook address");
    }
    return found->second;
}

void lz11_log_summary(const char* why) {
    std::fprintf(stderr,
                 "LZ11-HLE %s calls=%llu native=%llu declined=%llu "
                 "verified=%llu mismatches=%llu bytes=%llu\n",
                 why, static_cast<unsigned long long>(g_lz11.calls.load()),
                 static_cast<unsigned long long>(g_lz11.native.load()),
                 static_cast<unsigned long long>(g_lz11.declined.load()),
                 static_cast<unsigned long long>(g_lz11.verified.load()),
                 static_cast<unsigned long long>(g_lz11.mismatches.load()),
                 static_cast<unsigned long long>(g_lz11.bytes.load()));
}

// Reads up to `size` guest bytes at `address`, stopping at the first
// unreadable page. Returns the number of bytes read.
size_t lz11_read_prefix(GuestMemory& memory, uint32_t address, size_t size,
                        uint8_t* out, uint32_t pc) {
    size_t done = 0;
    while (done < size) {
        const uint32_t at = address + static_cast<uint32_t>(done);
        const size_t page_left = 0x1000 - (at & 0xFFFu);
        const size_t chunk = std::min(size - done, page_left);
        try {
            memory.read_bytes(at, std::span<uint8_t>(out + done, chunk), pc);
        } catch (const GuestFault&) {
            break;
        }
        done += chunk;
    }
    return done;
}

void lz11_decline(CPUContext& cpu, const char* why, uint32_t dst, uint32_t len) {
    const uint64_t n = g_lz11.declined.fetch_add(1) + 1;
    if (n <= 8 || (n & (n - 1)) == 0) {
        std::fprintf(stderr, "LZ11-HLE declined #%llu (%s) at=%08X dst=%08X len=%u\n",
                     static_cast<unsigned long long>(n), why, cpu.pc, dst, len);
    }
    request_patch_bypass(cpu, cpu.pc);  // run the guest loop this time
}

// One decode of [src, ...) into a host buffer laid out as
// [history | len output bytes]. Reads guest memory only (no writes), so it can
// run on a worker thread while the guest thread waits.
struct Lz11Decode {
    std::vector<uint8_t> buffer;  // history_want bytes of history, then the output
    size_t history_want = 0;
    lz::Lz11BodyResult result;
    double ms = 0;
    const uint8_t* out() const { return buffer.data() + history_want; }
};

void lz11_decode(GuestMemory& memory, uint32_t src, uint32_t dst, uint32_t len,
                 uint32_t pc, Lz11Decode& d) {
    const auto start = std::chrono::steady_clock::now();
    // Worst case a stream spends 9 source bytes per 8 output bytes (literal
    // groups) plus a partial group; read that much where it is readable.
    const size_t src_bound = size_t{len} + len / 8 + 16;
    d.history_want = std::min<size_t>(kLz11History, dst);
    std::vector<uint8_t> source(src_bound);
    d.buffer.resize(d.history_want + len);
    const size_t src_avail = lz11_read_prefix(memory, src, src_bound, source.data(), pc);
    // History: the readable bytes right before dst (a back-reference may
    // reach them, as the guest's would). Whole window, else dst's own page.
    size_t history = 0;
    for (const size_t want :
         {d.history_want, std::min<size_t>(d.history_want, dst & 0xFFFu)}) {
        if (want != 0 &&
            lz11_read_prefix(memory, dst - static_cast<uint32_t>(want), want,
                             d.buffer.data() + (d.history_want - want), pc) == want) {
            history = want;
            break;
        }
    }
    // In-place streams (the stream inside the output buffer, as the loader
    // lays out large resources) are exact as long as the output never
    // overwrites a stream byte before the guest would read it; the decoder
    // checks every read against the bytes written so far.
    d.result = lz::lz11_decode_body(
        std::span<const uint8_t>(source.data(), src_avail),
        d.buffer.data() + d.history_want, len, history,
        int64_t{src} - int64_t{dst});
    d.ms = std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - start).count();
}

// Large decodes run on a worker thread. The guest thread stays at the hook
// and yields its slice (cooperative scheduling keeps running the other guest
// threads) until the worker is done; then the output is written in bounded
// chunks, one chunk per dispatch, so no single slice stalls the frame. A
// one-shot decode of a 56 MB resource made a 100 ms frame (A/B 2026-11-30).
struct Lz11Job {
    uint32_t src = 0, dst = 0, len = 0;
    std::atomic<bool> done{false};
    Lz11Decode decode;
    uint32_t written = 0;
    std::thread worker;
    ~Lz11Job() { if (worker.joinable()) worker.join(); }
};

size_t lz11_async_min() {
    const char* raw = std::getenv("NWIIU_HLE_LZ11_ASYNC_MIN");  // once per decode
    return raw == nullptr ? size_t{256} << 10 : std::strtoull(raw, nullptr, 0);
}
size_t lz11_write_chunk() {
    const char* raw = std::getenv("NWIIU_HLE_LZ11_CHUNK");
    const size_t v = raw == nullptr ? size_t{2} << 20 : std::strtoull(raw, nullptr, 0);
    return v == 0 ? size_t{2} << 20 : v;
}

void lz11_yield(CPUContext& cpu) {
    // End this slice without moving the guest: the scheduler runs the other
    // guest threads and comes back to the hook later.
    if (cpu.instruction_count < cpu.native_instruction_endpoint) {
        cpu.instruction_count = cpu.native_instruction_endpoint;
    }
}

void lz11_finish(CPUContext& cpu, const Lz11Params& p, uint32_t src, uint32_t dst,
                 uint32_t len, size_t consumed) {
    cpu.gpr[p.cur] = src + static_cast<uint32_t>(consumed);
    cpu.gpr[p.dst] = dst + len;
    cpu.gpr[p.len] = 0;
    cpu.instruction_count += 32 + len / 8;
    cpu.pc = p.exit;
    const uint64_t n = g_lz11.native.fetch_add(1) + 1;
    g_lz11.bytes.fetch_add(len);
    if ((n & 0xFF) == 0) {
        lz11_log_summary("summary");
    }
}

void lz11_loop(CPUContext& cpu, GuestMemory& memory) {
    const uint32_t hook = cpu.pc;
    const auto state = hook_state_for(memory);
    const Lz11Params p = lz11_params_at(*state, hook);
    const int mode = p.mode;
    const uint32_t src = cpu.gpr[p.src] + p.skip;
    const uint32_t dst = cpu.gpr[p.dst];
    const uint32_t len = cpu.gpr[p.len];
    const uint64_t key = (uint64_t{cpu.gpr[1]} << 32) | hook;

    if (mode == 1) {  // a running job for this guest thread?
        std::shared_ptr<Lz11Job> job;
        {
            std::lock_guard lock(state->mutex);
            const auto found = state->jobs.find(key);
            if (found != state->jobs.end()) {
                job = found->second;
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_HLE_LZ11_TRACE") != nullptr) {
            std::fprintf(stderr, "LZ11-TRACE enter key=%016llX job=%d done=%d written=%u\n",
                         static_cast<unsigned long long>(key), job != nullptr ? 1 : 0,
                         job != nullptr && job->done.load() ? 1 : 0,
                         job != nullptr ? job->written : 0u);
        }
        if (job != nullptr && job->src == src && job->dst == dst && job->len == len) {
            if (!job->done.load(std::memory_order_acquire)) {
                lz11_yield(cpu);
                return;
            }
            const auto& r = job->decode.result;
            if (!r.ok) {
                std::lock_guard lock(state->mutex);
                state->jobs.erase(key);
            }
            if (!r.ok) {
                lz11_decline(cpu,
                             r.hazard ? "in-place stream overtaken by its output"
                                      : "short source or reference before memory",
                             dst, len);
                return;
            }
            const uint32_t chunk = static_cast<uint32_t>(
                std::min<size_t>(lz11_write_chunk(), len - job->written));
            memory.write_bytes(dst + job->written,
                               std::span<const uint8_t>(job->decode.out() + job->written, chunk),
                               hook);
            job->written += chunk;
            if (job->written < len) {
                lz11_yield(cpu);
                return;
            }
            {
                std::lock_guard lock(state->mutex);
                state->jobs.erase(key);
            }
            lz11_finish(cpu, p, src, dst, len, r.consumed);
            return;
        }
    }

    const uint64_t call = g_lz11.calls.fetch_add(1) + 1;
    if (call <= 4) {
        uint8_t head[8]{};
        const size_t got = lz11_read_prefix(memory, cpu.gpr[p.src], 8, head, hook);
        std::fprintf(stderr,
                     "LZ11-HLE call=%llu mode=%s at=%08X src=%08X dst=%08X len=%u "
                     "header[%zu]=%02X %02X %02X %02X %02X %02X %02X %02X\n",
                     static_cast<unsigned long long>(call),
                     mode == 2 ? "verify" : "1", hook, cpu.gpr[p.src], dst, len,
                     got, head[0], head[1], head[2], head[3], head[4], head[5],
                     head[6], head[7]);
    }

    if (mode == 1 && len >= lz11_async_min()) {
        auto job = std::make_shared<Lz11Job>();
        job->src = src;
        job->dst = dst;
        job->len = len;
        {
            std::lock_guard lock(state->mutex);
            state->jobs[key] = job;
        }
        GuestMemory* mem = &memory;
        // The owning session keeps the job and joins it at teardown. Capture a
        // raw job pointer so the worker cannot become the last owner and join
        // itself when it finishes.
        job->worker = std::thread([work = job.get(), mem, hook] {
            ::nwii::runtime::threadrole::apply(::nwii::runtime::threadrole::Role::worker);
            auto* job = work;
            try {
                lz11_decode(*mem, job->src, job->dst, job->len, hook, job->decode);
            } catch (...) {
                // Do not terminate the process on a worker exception. A failed
                // native decode falls back to the checked guest path.
                job->decode.result = {};
            }
            if (job->len >= (1u << 20)) {
                std::fprintf(stderr, "LZ11-HLE async dst=%08X len=%u decode_ms=%.1f ok=%d\n",
                             job->dst, job->len, job->decode.ms,
                             job->decode.result.ok ? 1 : 0);
            }
            job->done.store(true, std::memory_order_release);
        });
        lz11_yield(cpu);
        return;
    }

    Lz11Decode d;
    lz11_decode(memory, src, dst, len, hook, d);
    const lz::Lz11BodyResult& result = d.result;
    if (!result.ok) {
        lz11_decline(cpu,
                     result.hazard ? "in-place stream overtaken by its output"
                                   : "short source or reference before memory",
                     dst, len);
        return;
    }
    const uint32_t src_end = src + static_cast<uint32_t>(result.consumed);
    if (mode == 2) {
        Lz11Pending pending;
        pending.dst = dst;
        pending.len = len;
        pending.src_end = src_end;
        pending.expected.assign(d.out(), d.out() + len);
        pending.guard.resize(kLz11Guard);
        pending.guard.resize(lz11_read_prefix(memory, dst + len, kLz11Guard,
                                              pending.guard.data(), hook));
        {
            std::lock_guard lock(state->mutex);
            state->pending[(uint64_t{cpu.gpr[1]} << 32) | p.exit] =
                std::move(pending);
        }
        request_patch_bypass(cpu, hook);  // now run the guest loop
        return;
    }
    if (len != 0) {
        memory.write_bytes(dst, std::span<const uint8_t>(d.out(), len), hook);
    }
    lz11_finish(cpu, p, src, dst, len, result.consumed);
}

// verify checkpoint at the loop exit: compare, then run the guest exit code.
void lz11_exit_check(CPUContext& cpu, GuestMemory& memory) {
    const uint32_t exit = cpu.pc;
    const auto state = hook_state_for(memory);
    uint32_t hook = 0;
    {
        std::lock_guard lock(state->mutex);
        const auto found = state->exit_of.find(exit);
        hook = found == state->exit_of.end() ? 0 : found->second;
    }
    Lz11Pending pending;
    bool have = false;
    {
        std::lock_guard lock(state->mutex);
        const auto found =
            state->pending.find((uint64_t{cpu.gpr[1]} << 32) | exit);
        if (found != state->pending.end()) {
            pending = std::move(found->second);
            state->pending.erase(found);
            have = true;
        }
    }
    if (have && hook != 0) {
        const Lz11Params p = lz11_params_at(*state, hook);
        std::vector<uint8_t> actual(pending.len);
        const size_t got =
            lz11_read_prefix(memory, pending.dst, pending.len, actual.data(), exit);
        size_t first = pending.len, diffs = 0;
        for (size_t i = 0; i < got; ++i) {
            if (actual[i] != pending.expected[i]) {
                diffs++;
                first = std::min(first, i);
            }
        }
        if (got < pending.len) {
            diffs += pending.len - got;
            first = std::min(first, got);
        }
        std::vector<uint8_t> guard(pending.guard.size());
        lz11_read_prefix(memory, pending.dst + pending.len,
                         static_cast<uint32_t>(guard.size()), guard.data(), exit);
        const bool guard_ok = guard == pending.guard;
        const bool regs_ok = cpu.gpr[p.cur] == pending.src_end &&
                             cpu.gpr[p.dst] == pending.dst + pending.len &&
                             cpu.gpr[p.len] == 0;
        g_lz11.verified.fetch_add(1);
        g_lz11.bytes.fetch_add(pending.len);
        if (diffs != 0 || !guard_ok || !regs_ok) {
            const uint64_t n = g_lz11.mismatches.fetch_add(1) + 1;
            if (n <= 32) {
                std::fprintf(stderr,
                             "LZ11-VERIFY mismatch #%llu dst=%08X len=%u diffs=%zu "
                             "first=%zu guard=%s cur=%08X/%08X dst_end=%08X/%08X "
                             "len_reg=%u\n",
                             static_cast<unsigned long long>(n), pending.dst,
                             pending.len, diffs, first, guard_ok ? "ok" : "CHANGED",
                             cpu.gpr[p.cur], pending.src_end, cpu.gpr[p.dst],
                             pending.dst + pending.len, cpu.gpr[p.len]);
            }
        }
        const uint64_t v = g_lz11.verified.load();
        if (v <= 4 || (v & 0xFF) == 0) {
            lz11_log_summary("verify");
        }
    }
    request_patch_bypass(cpu, exit);
}

// ---- Leaf loop hooks (NWIIU_HLE_LEAF=1|verify) ------------------------------
// See runtime/leaf_hooks.h. Native: run the walk up to the instruction budget
// and apply it. Verify: compute the result without applying it, let the guest
// code run (re-entries at a loop head while the check is open are handed to
// the guest), and compare every register, CR field, XER, LR, CTR, the pc, the
// stack words and the instruction count at the exit checkpoint.
uint64_t leaf_key(uint32_t r1, uint32_t hook) { return (uint64_t{r1} << 32) | hook; }

void leaf_log_summary(const char* why, HookState* st = nullptr) {
    const leaf::Stats s = leaf::stats();
    std::fprintf(stderr,
                 "LEAF-HLE %s calls=%llu native=%llu partial=%llu declined=%llu "
                 "verified=%llu mismatches=%llu count_mismatches=%llu guest_instr=%llu\n",
                 why, static_cast<unsigned long long>(s.calls),
                 static_cast<unsigned long long>(s.native),
                 static_cast<unsigned long long>(s.partial),
                 static_cast<unsigned long long>(s.declined),
                 static_cast<unsigned long long>(s.verified),
                 static_cast<unsigned long long>(s.mismatches),
                 static_cast<unsigned long long>(s.count_mismatches),
                 static_cast<unsigned long long>(s.guest_instructions));
    if (leaf::heapidx::mode() != 0) {
        leaf::heapidx::Stats x;
        if (st != nullptr) {
            std::lock_guard lock(st->mutex);
            x = st->leaf_index.stats();
        }
        std::fprintf(stderr,
                     "LEAF-INDEX %s mode=%d queries=%llu rebuilds=%llu rebuild_nodes=%llu repairs=%llu "
                     "repair_nodes=%llu fallbacks=%llu skipped=%llu verified=%llu mismatches=%llu\n",
                     why, leaf::heapidx::mode(), static_cast<unsigned long long>(x.queries),
                     static_cast<unsigned long long>(x.rebuilds),
                     static_cast<unsigned long long>(x.rebuild_nodes),
                     static_cast<unsigned long long>(x.repairs),
                     static_cast<unsigned long long>(x.repair_nodes),
                     static_cast<unsigned long long>(x.fallbacks),
                     static_cast<unsigned long long>(x.skipped_nodes),
                     static_cast<unsigned long long>(x.verified),
                     static_cast<unsigned long long>(x.mismatches));
    }
}

// ---- nxsched NWIIU_NX_LEAF_FAST=1|verify (default off) -----------------------
// The leaf thunk's glue per call was: hook_state_for (weak_ptr lock + release, two atomic RMWs), the session mutex
// (lock + unlock), a std::map walk and the parameter copy (hw min36 profile: leaf_hook self 1.75 % + hook_state_for
// 0.64 % + mutex / shared_ptr release of the Switch main thread, ~1.4 k calls/f in a level). Parameters are written
// at registration only, before the guest runs, and never erased, so a per-host-thread copy is exact while the
// session that wrote them lives. g_leaf_epoch moves on every session construction / destruction and every leaf
// registration; a cached entry is used only when its GuestMemory, hook address and epoch all match (one relaxed
// load, no RMW, no lock). Only native mode (NWIIU_HLE_LEAF=1) takes it: verify mode needs leaf_active under the
// mutex. NWIIU_NX_LEAF_FAST=verify: the hit is also looked up the old way and compared (mismatches counted).
std::atomic<uint64_t> g_leaf_epoch{1};
std::atomic<uint64_t> g_leaf_fast_hits{}, g_leaf_fast_fills{}, g_leaf_fast_verified{}, g_leaf_fast_mismatches{};
struct LeafFastEntry {
    const GuestMemory* memory = nullptr;
    uint64_t epoch = 0;
    uint32_t hook = 0;
    int fast = 0;
    leaf::Params p{};
};
constexpr size_t kLeafFastWays = 8;
thread_local std::array<LeafFastEntry, kLeafFastWays> t_leaf_fast{};
thread_local uint64_t t_leaf_fast_hits = 0;
inline size_t leaf_fast_way(uint32_t hook) { return (hook >> 2) & (kLeafFastWays - 1); }

int leaf_fast_mode() {
    // Read at registration (not a hot path), uncached so tests can vary it.
    const char* raw = std::getenv("NWIIU_NX_LEAF_FAST");
    if (raw == nullptr || raw[0] == '\0' || std::strcmp(raw, "0") == 0) return 0;
    return std::strcmp(raw, "verify") == 0 ? 2 : 1;
}

inline const LeafFastEntry* leaf_fast_find(const GuestMemory& memory, uint32_t hook) {
    const LeafFastEntry& e = t_leaf_fast[leaf_fast_way(hook)];
    if (e.memory != &memory || e.hook != hook || e.fast == 0) return nullptr;
    if (e.epoch != g_leaf_epoch.load(std::memory_order_acquire)) return nullptr;
    return &e;
}

bool leaf_params_equal(const leaf::Params& a, const leaf::Params& b) {
    return a.kind == b.kind && a.node == b.node && a.key == b.key && a.tmp == b.tmp && a.dst == b.dst &&
           a.exit_a == b.exit_a && a.exit_b == b.exit_b;
}

void leaf_hook(CPUContext& cpu, GuestMemory& memory) {
    const uint32_t hook = cpu.pc;
    if (const LeafFastEntry* e = leaf_fast_find(memory, hook)) {
        const leaf::Params p = e->p;
        if (e->fast == 2) [[unlikely]] {
            const auto state = hook_state_for(memory);
            std::lock_guard lock(state->mutex);
            const auto found = state->leaf_params.find(hook);
            const bool same = found != state->leaf_params.end() && state->leaf_mode == 1 &&
                              leaf_params_equal(found->second, p);
            g_leaf_fast_verified.fetch_add(1, std::memory_order_relaxed);
            if (!same && g_leaf_fast_mismatches.fetch_add(1, std::memory_order_relaxed) < 8)
                std::fprintf(stderr, "nxleaffast: MISMATCH at=%08X\n", hook);
        }
        if ((++t_leaf_fast_hits & 0x3FF) == 0) {
            g_leaf_fast_hits.fetch_add(0x400, std::memory_order_relaxed);
            feat::use(feat::leaf_fast_hits, 0x400);
        }
        const uint64_t limit = cpu.native_instruction_endpoint > cpu.instruction_count
                                   ? cpu.native_instruction_endpoint - cpu.instruction_count
                                   : 1;
        const leaf::Outcome o = leaf::run(p, cpu, memory, hook, limit);
        if (o.ok) {
            try {
                leaf::apply(o, cpu, memory, hook);
            } catch (const GuestFault&) {
                leaf::detail::count_fast_call_only();
                leaf::detail::count_declined();
                request_patch_bypass(cpu, hook);
                return;
            }
            if (leaf::detail::count_fast_native(o.partial, o.count)) leaf_log_summary("summary");
            return;
        }
        leaf::detail::count_fast_call_only();
        const uint64_t d = leaf::detail::count_declined();
        if (d <= 8 || (d & (d - 1)) == 0) {
            std::fprintf(stderr, "LEAF-HLE declined #%llu at=%08X r1=%08X\n",
                         static_cast<unsigned long long>(d), hook, cpu.gpr[1]);
        }
        request_patch_bypass(cpu, hook);
        return;
    }
    const auto state = hook_state_for(memory);
    leaf::Params p;
    int mode = 0;
    {
        std::lock_guard lock(state->mutex);
        const auto found = state->leaf_params.find(hook);
        if (found == state->leaf_params.end()) {
            throw std::runtime_error("leaf hook: no parameters for hook address");
        }
        p = found->second;
        mode = state->leaf_mode;
        // Rows answered by the heap index (NWIIU_HLE_LEAF_INDEX) keep the slow path: it keeps the index in step.
        if (mode == 1 && state->leaf_fast != 0 && !(p.indexable() && leaf::heapidx::mode() != 0)) {
            // nxsched: remember this hook for the host thread (epoch read under the mutex the registration holds).
            LeafFastEntry& e = t_leaf_fast[leaf_fast_way(hook)];
            e.memory = &memory;
            e.hook = hook;
            e.fast = state->leaf_fast;
            e.p = p;
            e.epoch = g_leaf_epoch.load(std::memory_order_acquire);
            g_leaf_fast_fills.fetch_add(1, std::memory_order_relaxed);
        }
        if (mode == 2 && state->leaf_active.contains(leaf_key(cpu.gpr[1], hook))) {
            request_patch_bypass(cpu, hook);  // the guest loop is being verified
            return;
        }
    }
    leaf::detail::count_call();
    if (mode == 1) {
        const uint64_t limit = cpu.native_instruction_endpoint > cpu.instruction_count
                                   ? cpu.native_instruction_endpoint - cpu.instruction_count
                                   : 1;
        // lock60c NWIIU_HLE_LEAF_INDEX: the heap walks are answered by the shadow free-list index
        // (verify: by the walk, with the index result compared).
        const int imode = p.indexable() ? leaf::heapidx::mode() : 0;
        const uint32_t heap = imode != 0 ? cpu.gpr[p.heap] : 0;
        leaf::Outcome o;
        if (imode != 0) {
            std::optional<leaf::Outcome> ix;
            {
                std::lock_guard lock(state->mutex);
                ix = state->leaf_index.run(p, cpu, memory, hook, limit, heap, p.head_off);
            }
            if (imode == 2 || !ix) o = leaf::run(p, cpu, memory, hook, limit);
            else o = *ix;
            if (imode == 2 && ix) {
                const bool bad = !leaf::heapidx::same(*ix, o);
                std::lock_guard lock(state->mutex);
                state->leaf_index.count_verify(bad);
                const auto x = state->leaf_index.stats();
                if (bad && x.mismatches <= 8) {
                    std::fprintf(stderr,
                                 "LEAF-INDEX mismatch #%llu at=%08X heap=%08X start=%08X key=%08X idx(pc=%08X n=%llu node=%08X) "
                                 "walk(pc=%08X n=%llu node=%08X)\n",
                                 static_cast<unsigned long long>(x.mismatches), hook, heap, cpu.gpr[p.node],
                                 cpu.gpr[p.key], ix->pc, static_cast<unsigned long long>(ix->count),
                                 ix->gpr[p.node], o.pc, static_cast<unsigned long long>(o.count), o.gpr[p.node]);
                }
            }
        } else {
            o = leaf::run(p, cpu, memory, hook, limit);
        }
        if (o.ok) {
            try {
                leaf::apply(o, cpu, memory, hook);
            } catch (const GuestFault&) {
                // A stack store faulted before any register changed; the
                // guest code repeats the same stores and faults precisely.
                leaf::detail::count_declined();
                if (imode != 0) {
                    std::lock_guard lock(state->mutex);
                    state->leaf_index.invalidate_all();
                }
                request_patch_bypass(cpu, hook);
                return;
            }
            if (imode != 0) {
                std::lock_guard lock(state->mutex);
                state->leaf_index.note_result(heap, o.gpr[p.node]);
            }
            const uint64_t n = leaf::detail::count_native(o.partial, o.count);
            if ((n & 0xFFFF) == 0) leaf_log_summary("summary", state.get());
            return;
        }
        if (imode != 0) {  // the guest walks (and may change the list) without the index seeing it
            std::lock_guard lock(state->mutex);
            state->leaf_index.invalidate_all();
        }
        const uint64_t d = leaf::detail::count_declined();
        if (d <= 8 || (d & (d - 1)) == 0) {
            std::fprintf(stderr, "LEAF-HLE declined #%llu at=%08X r1=%08X\n",
                         static_cast<unsigned long long>(d), hook, cpu.gpr[1]);
        }
        request_patch_bypass(cpu, hook);
        return;
    }
    // verify
    const leaf::Outcome o = leaf::run(p, cpu, memory, hook, uint64_t{1} << 40);
    if (!o.ok) {
        leaf::detail::count_declined();
        request_patch_bypass(cpu, hook);
        return;
    }
    LeafPending pending;
    pending.hook = hook;
    pending.active_key = leaf_key(cpu.gpr[1], hook);
    pending.gpr = cpu.gpr;
    for (uint32_t m = o.gpr_mask; m != 0; m &= m - 1) {
        const int i = __builtin_ctz(m);
        pending.gpr[i] = o.gpr[i];
    }
    pending.cr = cpu.cr;
    if (o.cr0_set) pending.cr[0] = o.cr0;
    pending.xer = o.ca_clear ? (cpu.xer & ~(uint32_t{1} << 29)) : cpu.xer;
    pending.lr = o.lr_set ? o.lr : cpu.lr;
    pending.ctr = o.ctr_set ? o.ctr : cpu.ctr;
    pending.copy_dst = o.copy_dst;
    pending.copy = o.copy;
    pending.copy32_dst = o.copy32_dst;
    pending.copy32 = o.copy32;
    pending.fpr = cpu.fpr;
    for (uint32_t m = o.fpr_mask; m != 0; m &= m - 1) {
        const int i = __builtin_ctz(m);
        pending.fpr[i] = o.fpr[i];
    }
    pending.pc = o.pc;
    pending.count = cpu.instruction_count + o.count;
    pending.mem_n = o.mem_n;
    pending.mem_at = o.mem_at;
    pending.mem_value = o.mem_value;
    // ResDicFind is checked at its epilogue block, where r1 is still the
    // callee frame (entry r1 - 8).
    const uint32_t exit_r1 = p.kind == leaf::Kind::resdic ? cpu.gpr[1] - 8 : cpu.gpr[1];
    {
        std::lock_guard lock(state->mutex);
        state->leaf_active.insert(pending.active_key);
        state->leaf_pending[leaf_key(exit_r1, hook)] = pending;
    }
    request_patch_bypass(cpu, hook);
}

void leaf_exit_check(CPUContext& cpu, GuestMemory& memory) {
    const uint32_t exit = cpu.pc;
    const auto state = hook_state_for(memory);
    LeafPending want;
    bool have = false;
    leaf::Kind kind = leaf::Kind::fit;
    {
        std::lock_guard lock(state->mutex);
        const auto hook = state->leaf_exit_of.find(exit);
        if (hook != state->leaf_exit_of.end()) {
            const auto found = state->leaf_pending.find(leaf_key(cpu.gpr[1], hook->second));
            if (found != state->leaf_pending.end()) {
                want = found->second;
                have = true;
                state->leaf_active.erase(want.active_key);
                state->leaf_pending.erase(found);
                kind = state->leaf_params.at(hook->second).kind;
            }
        }
    }
    if (have) {
        // The guest state to compare: for ResDicFind, the state after its
        // epilogue (lwz r0,0xc(r1); mtlr r0; addi r1,r1,8; mr r3,r11; blr).
        std::array<uint32_t, 32> gpr = cpu.gpr;
        uint32_t lr = cpu.lr, pc = exit;
        uint64_t count = cpu.instruction_count;
        bool readable = true;
        if (kind == leaf::Kind::resdic) {
            try {
                gpr[0] = memory.read32(gpr[1] + 0xC, exit);
            } catch (const GuestFault&) {
                readable = false;
            }
            lr = gpr[0];
            gpr[1] += 8;
            gpr[3] = gpr[11];
            pc = lr;
            count += 5;
        }
        int bad_reg = -1;
        for (int i = 0; i < 32 && bad_reg < 0; ++i) {
            if (gpr[i] != want.gpr[i]) bad_reg = i;
        }
        bool mem_ok = readable;
        for (uint32_t i = 0; i < want.mem_n && mem_ok; ++i) {
            try {
                mem_ok = memory.read32(want.mem_at[i], exit) == want.mem_value[i];
            } catch (const GuestFault&) {
                mem_ok = false;
            }
        }
        for (size_t i = 0; i < want.copy.size() && mem_ok; ++i) {
            try {
                mem_ok = memory.read16(want.copy_dst + static_cast<uint32_t>(2 * i), exit) == want.copy[i];
            } catch (const GuestFault&) {
                mem_ok = false;
            }
        }
        for (size_t i = 0; i < want.copy32.size() && mem_ok; ++i) {
            try {
                mem_ok = memory.read32(want.copy32_dst + static_cast<uint32_t>(4 * i), exit) == want.copy32[i];
            } catch (const GuestFault&) {
                mem_ok = false;
            }
        }
        const bool fpr_ok = cpu.fpr == want.fpr;
        int bad_fpr = -1;  // reg * 2 + lane of the first differing FPR lane
        for (int i = 0; i < 64 && !fpr_ok && bad_fpr < 0; ++i)
            if (cpu.fpr[i / 2][i % 2] != want.fpr[i / 2][i % 2]) bad_fpr = i;
        const bool ok = bad_reg < 0 && cpu.cr == want.cr && cpu.xer == want.xer &&
                        lr == want.lr && cpu.ctr == want.ctr && pc == want.pc && mem_ok && fpr_ok;
        leaf::detail::count_verified();
        if (count != want.count) leaf::detail::count_count_mismatch();
        if (!ok) {
            const uint64_t n = leaf::detail::count_mismatch();
            if (n <= 32) {
                std::fprintf(stderr,
                             "LEAF-VERIFY mismatch #%llu hook=%08X exit=%08X pc=%08X/%08X "
                             "reg=%d got=%08X want=%08X cr0=%X/%X xer=%08X/%08X lr=%08X/%08X "
                             "mem=%s fpr=%s\n",
                             static_cast<unsigned long long>(n), want.hook, exit, pc, want.pc,
                             bad_reg, bad_reg < 0 ? 0u : gpr[bad_reg],
                             bad_reg < 0 ? 0u : want.gpr[bad_reg], cpu.cr[0], want.cr[0],
                             cpu.xer, want.xer, lr, want.lr, mem_ok ? "ok" : "DIFF", fpr_ok ? "ok" : "DIFF");
            }
            if (bad_fpr >= 0 && n <= 32) {
                std::fprintf(stderr, "LEAF-VERIFY fpr hook=%08X f%d.ps%d guest=%016llX native=%016llX\n", want.hook,
                             bad_fpr / 2, bad_fpr % 2,
                             static_cast<unsigned long long>(cpu.fpr[bad_fpr / 2][bad_fpr % 2]),
                             static_cast<unsigned long long>(want.fpr[bad_fpr / 2][bad_fpr % 2]));
            }
        } else if (count != want.count) {
            const uint64_t c = leaf::stats().count_mismatches;
            if (c <= 8) {
                std::fprintf(stderr, "LEAF-VERIFY count hook=%08X guest=%llu native=%llu\n",
                             want.hook, static_cast<unsigned long long>(count),
                             static_cast<unsigned long long>(want.count));
            }
        }
        const uint64_t v = leaf::stats().verified;
        if (v <= 4 || (v & 0xFFFF) == 0) leaf_log_summary("verify");
    }
    request_patch_bypass(cpu, exit);
}

// ---- Rewrite library (NWIIU_REWRITES, runtime/rewrites.h) -------------------
// Native: run, charge the exact guest count, never past the slice end.
// Verify (NWIIU_REWRITES_VERIFY=1): the native run happens on a copy, its
// written guest ranges are recorded and put back, the interpreter replays the
// same number of instructions from the same start, and both results are
// compared; the interpreter's result is the one kept.
std::atomic<uint64_t> g_rewrite_mismatch_logs{};

bool rewrite_same(const CPUContext& a, const CPUContext& b, const char*& what) {
    what = a.gpr != b.gpr ? "gpr" : a.fpr != b.fpr ? "fpr" : a.cr != b.cr ? "cr"
         : a.xer != b.xer ? "xer" : a.lr != b.lr ? "lr" : a.ctr != b.ctr ? "ctr"
         : a.pc != b.pc ? "pc" : a.instruction_count != b.instruction_count ? "count" : nullptr;
    return what == nullptr;
}

void rewrite_hook(CPUContext& cpu, GuestMemory& memory) {
    const uint32_t hook = cpu.pc;
    const auto state = hook_state_for(memory);
    rewrites::Params p;
    bool verify = false;
    {
        std::lock_guard lock(state->mutex);
        const auto found = state->rewrite_params.find(hook);
        if (found == state->rewrite_params.end()) {
            throw std::runtime_error("rewrite hook: no parameters for hook address");
        }
        p = found->second;
        verify = state->rewrite_verify;
    }
    const uint64_t limit = cpu.native_instruction_endpoint > cpu.instruction_count
                               ? cpu.native_instruction_endpoint - cpu.instruction_count
                               : 1;
    Executor* executor = const_cast<Executor*>(cpu.native_executor);
    if (!verify || executor == nullptr) {
        const rewrites::Run r = rewrites::run(p, cpu, memory, limit);
        if (!r.ok) {
            rewrites::detail::count_declined(p.id);
            request_patch_bypass(cpu, hook);
            return;
        }
        rewrites::detail::count(p.id, r);
        if (r.bypass) request_patch_bypass(cpu, cpu.pc);
        return;
    }
    // verify
    const auto ranges = rewrites::write_ranges(p, cpu);
    std::vector<std::vector<uint8_t>> pre(ranges.size()), post(ranges.size());
    try {
        for (size_t i = 0; i < ranges.size(); ++i) {
            pre[i].resize(ranges[i].second);
            memory.read_bytes(ranges[i].first, pre[i], hook);
        }
    } catch (const GuestFault&) {
        rewrites::detail::count_declined(p.id);
        request_patch_bypass(cpu, hook);
        return;
    }
    CPUContext a = cpu;
    const rewrites::Run r = rewrites::run(p, a, memory, limit);
    if (!r.ok) {
        rewrites::detail::count_declined(p.id);
        request_patch_bypass(cpu, hook);
        return;
    }
    for (size_t i = 0; i < ranges.size(); ++i) {
        post[i].resize(ranges[i].second);
        memory.read_bytes(ranges[i].first, post[i], hook);
        memory.write_bytes(ranges[i].first, pre[i], hook);
    }
    CPUContext b = cpu;
    bool faulted = false;
    try {
        for (uint64_t n = 0; n < r.count; ++n) executor->step(b);  // step counts each instruction
    } catch (const GuestFault&) {
        faulted = true;
    }
    const char* what = faulted ? "fault" : nullptr;
    bool ok = !faulted && rewrite_same(a, b, what);
    for (size_t i = 0; i < ranges.size() && ok; ++i) {
        std::vector<uint8_t> now(ranges[i].second);
        memory.read_bytes(ranges[i].first, now, hook);
        if (now != post[i]) {
            ok = false;
            what = "memory";
        }
    }
    rewrites::detail::count(p.id, r);
    rewrites::detail::count_verify(p.id, ok);
    if (!ok && g_rewrite_mismatch_logs.fetch_add(1, std::memory_order_relaxed) < 32) {
        std::fprintf(stderr, "REWRITE-VERIFY mismatch %s hook=%08X what=%s pc=%08X/%08X count=%llu\n",
                     rewrites::info(p.id).name, hook, what, a.pc, b.pc,
                     static_cast<unsigned long long>(r.count));
    }
    if (faulted) {
        // The interpreter faulted where the native run did not: keep the native result.
        for (size_t i = 0; i < ranges.size(); ++i) memory.write_bytes(ranges[i].first, post[i], hook);
        cpu = a;
    } else {
        cpu = b;
    }
    if (r.bypass) request_patch_bypass(cpu, cpu.pc);
}

uint32_t parse_register(std::string_view value, std::string_view spec) {
    if (value.size() < 2 || value[0] != 'r') {
        throw std::runtime_error("HLE hook '" + std::string(spec) +
                                 "': register must be r0..r31");
    }
    const unsigned long n = std::strtoul(std::string(value.substr(1)).c_str(), nullptr, 10);
    if (n > 31) {
        throw std::runtime_error("HLE hook '" + std::string(spec) +
                                 "': register must be r0..r31");
    }
    return static_cast<uint32_t>(n);
}

// "Name(k=v,...)" -> name and key/value pairs.
std::string_view hook_base_name(std::string_view spec) {
    const size_t open = spec.find('(');
    return open == std::string_view::npos ? spec : spec.substr(0, open);
}

std::map<std::string, std::string> hook_params(std::string_view spec) {
    std::map<std::string, std::string> params;
    const size_t open = spec.find('(');
    if (open == std::string_view::npos) {
        return params;
    }
    if (spec.back() != ')') {
        throw std::runtime_error("HLE hook '" + std::string(spec) +
                                 "': missing ')'");
    }
    std::string_view body = spec.substr(open + 1, spec.size() - open - 2);
    while (!body.empty()) {
        const size_t comma = body.find(',');
        const std::string_view item = body.substr(0, comma);
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0) {
            throw std::runtime_error("HLE hook '" + std::string(spec) +
                                     "': parameter needs key=value");
        }
        params[std::string(item.substr(0, eq))] = std::string(item.substr(eq + 1));
        body = comma == std::string_view::npos ? std::string_view{}
                                               : body.substr(comma + 1);
    }
    return params;
}

Lz11Params parse_lz11_params(std::string_view spec) {
    auto params = hook_params(spec);
    Lz11Params p;
    const auto take = [&](const char* key) -> std::string {
        const auto found = params.find(key);
        if (found == params.end()) {
            throw std::runtime_error("HLE hook '" + std::string(spec) +
                                     "': missing parameter " + key);
        }
        std::string value = found->second;
        params.erase(found);
        return value;
    };
    p.src = parse_register(take("src"), spec);
    p.cur = parse_register(take("cur"), spec);
    p.dst = parse_register(take("dst"), spec);
    p.len = parse_register(take("len"), spec);
    p.skip = static_cast<uint32_t>(std::strtoul(take("skip").c_str(), nullptr, 0));
    p.exit = static_cast<uint32_t>(std::strtoul(take("exit").c_str(), nullptr, 16));
    if (!params.empty()) {
        throw std::runtime_error("HLE hook '" + std::string(spec) +
                                 "': unknown parameter " + params.begin()->first);
    }
    if (p.exit == 0 || (p.exit & 3) != 0) {
        throw std::runtime_error("HLE hook '" + std::string(spec) +
                                 "': exit must be a word-aligned address");
    }
    return p;
}

// ---- CheatReg (NWIIU_CHEATS, runtime/cheats.h) -----------------------------
// Edits one guest register at the start of a recompiled block, then hands the
// block back to the guest code. Installed only when the row's cheat is named
// in NWIIU_CHEATS (and the expected instruction matches).
std::atomic<uint64_t> g_cheat_hits{};

void cheat_reg(CPUContext& cpu, GuestMemory& memory) {
    cheats::RegEdit edit;
    {
        const auto state = hook_state_for(memory);
        std::lock_guard lock(state->mutex);
        const auto found = state->cheat_regs.find(cpu.pc);
        if (found == state->cheat_regs.end()) {
            throw std::runtime_error("CheatReg: no parameters for hook address");
        }
        edit = found->second;
    }
    const uint32_t before = cpu.gpr[edit.reg];
    const bool ok = cheats::apply_reg_edit(edit, cpu, memory);
    const uint64_t n = g_cheat_hits.fetch_add(1) + 1;
    if (n <= 8 || (n & (n - 1)) == 0) {
        std::fprintf(stderr, "CHEAT %s hit #%llu at=%08X r%u %08X -> %08X%s\n",
                     edit.cheat.c_str(), static_cast<unsigned long long>(n), cpu.pc,
                     edit.reg, before, cpu.gpr[edit.reg], ok ? "" : " (source unreadable)");
    }
    request_patch_bypass(cpu, cpu.pc);  // now run the guest block
}

// ---- BpeLoop (NWIIU_HLE_BPE, runtime/bpe_hook.h) ----------------------------
// Expands the buffered input bytes of a byte-pair decoder natively, then hands
// the loop head back to the guest code (which handles the chunk end, buffer
// refill and end of stream itself and re-enters the hook on its next pass).
void bpe_loop(CPUContext& cpu, GuestMemory& memory) {
    const uint32_t hook = cpu.pc;
    bpe::Params p;
    {
        const auto state = hook_state_for(memory);
        std::lock_guard lock(state->mutex);
        const auto found = state->bpe_params.find(hook);
        if (found == state->bpe_params.end()) {
            throw std::runtime_error("BpeLoop: no parameters for hook address");
        }
        p = found->second;
    }
    const uint64_t limit = cpu.native_instruction_endpoint > cpu.instruction_count
                               ? cpu.native_instruction_endpoint - cpu.instruction_count
                               : 1;
    const bpe::Outcome o = bpe::run(p, cpu, memory, hook, limit);
    const bpe::Stats s = bpe::stats();
    if (s.calls <= 4 || (s.calls & (s.calls - 1)) == 0) {
        std::fprintf(stderr, "BPE-HLE calls=%llu declined=%llu inputs=%llu outputs=%llu last=%s\n",
                     static_cast<unsigned long long>(s.calls), static_cast<unsigned long long>(s.declined),
                     static_cast<unsigned long long>(s.inputs), static_cast<unsigned long long>(s.outputs),
                     o.ok ? "native" : o.why);
    }
    request_patch_bypass(cpu, hook);  // the guest head block runs once, then loops back here
}

// ---- TaskWait / TaskSignal (NWIIU_REWRITES, runtime/task_wait.h) -----------
// TaskWait: on the worker's idle path; while the row's idle words read 0 the
// worker goes to the row's trampoline HLE (park under the gate), otherwise the
// guest block runs unchanged. TaskSignal: always goes to its trampoline (wake
// the row's key), which hands the block back to the guest code afterwards.
std::atomic<uint64_t> g_task_wait_busy{};

void task_wait_hook(CPUContext& cpu, GuestMemory& memory) {
    const uint32_t hook = cpu.pc;
    const TaskRow* row = nullptr;
    {
        // Rows are written at registration only (before the guest runs) and
        // std::map nodes never move, so the row outlives the lock.
        const auto state = hook_state_for(memory);
        std::lock_guard lock(state->mutex);
        const auto found = state->task_rows.find(hook);
        if (found == state->task_rows.end()) throw std::runtime_error("TaskWait: no parameters for hook address");
        row = &found->second;
    }
    if (!row->signal && taskwait::check(row->wait, cpu, memory) != taskwait::State::idle) {
        g_task_wait_busy.fetch_add(1, std::memory_order_relaxed);
        request_patch_bypass(cpu, hook);  // work queued: the guest code runs
        return;
    }
    cpu.pc = row->trampoline;
}

struct NamedHook {
    std::string_view name;
    NativeThunk thunk;
};

// Sorted by name so native_hook_names() can hand out a view of it directly.
constexpr std::array<NamedHook, 13> kNativeHooks{{
    {"BiquadS32Loop", &leaf_hook},
    {"BpeLoop", &bpe_loop},
    {"CheatReg", &cheat_reg},
    {"ExpHeapAddrLoop", &leaf_hook},
    {"ExpHeapFitLoop", &leaf_hook},
    {"Lz11Loop", &lz11_loop},
    {"ResDicFind", &leaf_hook},
    {"Rewrite", &rewrite_hook},
    {"StrlenLoop", &leaf_hook},
    {"TaskSignal", &task_wait_hook},
    {"TaskWait", &task_wait_hook},
    {"U16CopyLoop", &leaf_hook},
    {"Yaz0Decode", &yaz0_decode},
}};
} // namespace

leaf::FastStats leaf::fast_stats() {
    FastStats s;
    s.hits = g_leaf_fast_hits.load(std::memory_order_relaxed) + (t_leaf_fast_hits & 0x3FF);
    s.fills = g_leaf_fast_fills.load(std::memory_order_relaxed);
    s.verified = g_leaf_fast_verified.load(std::memory_order_relaxed);
    s.mismatches = g_leaf_fast_mismatches.load(std::memory_order_relaxed);
    return s;
}

void leaf::reset_fast_stats() {
    t_leaf_fast_hits = 0;
    g_leaf_fast_hits.store(0, std::memory_order_relaxed);
    g_leaf_fast_fills.store(0, std::memory_order_relaxed);
    g_leaf_fast_verified.store(0, std::memory_order_relaxed);
    g_leaf_fast_mismatches.store(0, std::memory_order_relaxed);
}

NativeThunk find_native_hook(std::string_view name) {
    name = hook_base_name(name);
    const auto found = std::find_if(
        kNativeHooks.begin(), kNativeHooks.end(),
        [name](const NamedHook& hook) { return hook.name == name; });
    return found == kNativeHooks.end() ? nullptr : found->thunk;
}

std::span<const std::string_view> native_hook_names() {
    static const std::array<std::string_view, kNativeHooks.size()> names = [] {
        std::array<std::string_view, kNativeHooks.size()> result{};
        for (size_t index = 0; index < kNativeHooks.size(); ++index) {
            result[index] = kNativeHooks[index].name;
        }
        return result;
    }();
    return names;
}

struct NativeHookSession::Impl {
    GuestMemory& memory;
    std::shared_ptr<HookState> state = std::make_shared<HookState>();
    explicit Impl(GuestMemory& m) : memory(m) {}
};

NativeHookSession::NativeHookSession(GuestMemory& memory)
    : impl_(std::make_unique<Impl>(memory)) {
    std::lock_guard lock(g_hook_states_mutex);
    if (const auto it = g_hook_states.find(&memory);
        it != g_hook_states.end() && !it->second.expired()) {
        throw std::runtime_error("guest memory already has a native hook session");
    }
    g_hook_states[&memory] = impl_->state;
    g_leaf_epoch.fetch_add(1, std::memory_order_acq_rel);  // nxsched NWIIU_NX_LEAF_FAST
}

NativeHookSession::~NativeHookSession() {
    {
        std::lock_guard lock(g_hook_states_mutex);
        g_hook_states.erase(&impl_->memory);
    }
    g_leaf_epoch.fetch_add(1, std::memory_order_acq_rel);  // nxsched NWIIU_NX_LEAF_FAST: no cached copy outlives it
    // Machine workers have stopped before member destruction. Destroying jobs
    // joins all native workers while guest memory is still alive.
    impl_->state->jobs.clear();
    impl_->state->pending.clear();
}

std::vector<TaskRow> NativeHookSession::task_rows() const {
    std::lock_guard lock(impl_->state->mutex);
    std::vector<TaskRow> out;
    for (const auto& [hook, row] : impl_->state->task_rows) out.push_back(row);
    std::sort(out.begin(), out.end(), [](const TaskRow& a, const TaskRow& b) { return a.trampoline < b.trampoline; });
    return out;
}

size_t NativeHookSession::pending_jobs() const {
    std::lock_guard lock(impl_->state->mutex);
    return impl_->state->jobs.size();
}

std::vector<std::pair<uint32_t, NativeThunk>> NativeHookSession::patches(
    uint32_t address, std::string_view spec) {
    const auto& state = impl_->state;
    const NativeThunk thunk = find_native_hook(spec);
    if (thunk == nullptr) {
        throw std::runtime_error("unknown HLE hook '" + std::string(spec) + "'");
    }
    std::vector<std::pair<uint32_t, NativeThunk>> patches;
    if (thunk == &lz11_loop) {
        Lz11Params p = parse_lz11_params(spec);  // validate even when off
        const int mode = lz11_mode();
        p.mode = mode;
        if (mode == 0) {
            return patches;
        }
        {
            std::lock_guard lock(state->mutex);
            state->params[address] = p;
            state->exit_of[p.exit] = address;
        }
        patches.emplace_back(address, thunk);
        if (mode == 2) {
            patches.emplace_back(p.exit, &lz11_exit_check);
        }
        std::fprintf(stderr, "LZ11-HLE mode=%s at=%08X exit=%08X\n",
                     mode == 2 ? "verify" : "1", address, p.exit);
        return patches;
    }
    if (thunk == &cheat_reg) {
        const cheats::RegEdit edit = cheats::parse_reg_edit(spec);  // validate even when off
        if (!cheats::enabled(edit.cheat)) {
            return patches;
        }
        if (edit.has_expect) {
            uint32_t word = 0;
            bool readable = true;
            try {
                word = impl_->memory.read32(address, address);
            } catch (const GuestFault&) {
                readable = false;
            }
            if (!readable || word != edit.expect) {
                std::fprintf(stderr,
                             "CHEAT %s NOT installed at=%08X: instruction %08X, "
                             "expected %08X (other game version?)\n",
                             edit.cheat.c_str(), address, word, edit.expect);
                return patches;
            }
        }
        {
            std::lock_guard lock(state->mutex);
            state->cheat_regs[address] = edit;
        }
        patches.emplace_back(address, thunk);
        std::fprintf(stderr, "CHEAT %s installed at=%08X\n", edit.cheat.c_str(), address);
        return patches;
    }
    if (thunk == &bpe_loop) {
        const bpe::Params p = bpe::parse(spec);  // validate even when off
        if (bpe::mode() == 0) {
            return patches;
        }
        {
            std::lock_guard lock(state->mutex);
            state->bpe_params[address] = p;
        }
        patches.emplace_back(address, thunk);
        std::fprintf(stderr, "BPE-HLE on at=%08X spec=%.*s\n", address, static_cast<int>(spec.size()), spec.data());
        return patches;
    }
    if (thunk == &task_wait_hook) {
        TaskRow row;
        row.hook = address;
        row.signal = taskwait::is_signal_hook(spec);
        std::string rewrite;
        bool has_expect = false;
        uint32_t expect = 0;
        if (row.signal) {
            row.sig = taskwait::parse_signal(spec);  // validate even when off
            rewrite = row.sig.rewrite, has_expect = row.sig.has_expect, expect = row.sig.expect;
        } else {
            row.wait = taskwait::parse_wait(spec);
            rewrite = row.wait.rewrite, has_expect = row.wait.has_expect, expect = row.wait.expect;
        }
        if (!taskwait::enabled(rewrite)) return patches;
        if (has_expect) {
            uint32_t word = 0;
            bool readable = true;
            try {
                word = impl_->memory.read32(address, address);
            } catch (const GuestFault&) {
                readable = false;
            }
            if (!readable || word != expect) {
                std::fprintf(stderr, "TASK-WAIT %s NOT installed at=%08X: instruction %08X, expected %08X (other game version?)\n",
                             rewrite.c_str(), address, word, expect);
                return patches;
            }
        }
        {
            std::lock_guard lock(state->mutex);
            if (state->task_rows.size() >= taskwait::kMaxRows) throw std::runtime_error("too many TaskWait/TaskSignal rows");
            row.trampoline = taskwait::kTrampolineBase + 4 * static_cast<uint32_t>(state->task_rows.size());
            state->task_rows[address] = row;
        }
        patches.emplace_back(address, thunk);
        std::fprintf(stderr, "TASK-WAIT %s on at=%08X trampoline=%08X spec=%.*s\n", rewrite.c_str(), address,
                     row.trampoline, static_cast<int>(spec.size()), spec.data());
        return patches;
    }
    if (thunk == &rewrite_hook) {
        const rewrites::Id id = rewrites::parse(spec);  // validate even when off
        const char* name = rewrites::info(id).name;
        if (!rewrites::enabled(name)) return patches;
        rewrites::Params p;
        if (!rewrites::match(id, impl_->memory, address, p)) {
            std::fprintf(stderr, "REWRITE %s NOT installed at=%08X: guest code is not the pattern (other version / library build?)\n",
                         name, address);
            return patches;
        }
        const bool verify = rewrites::verify_mode();
        {
            std::lock_guard lock(state->mutex);
            state->rewrite_params[address] = p;
            state->rewrite_verify = verify;
        }
        patches.emplace_back(address, thunk);
        std::fprintf(stderr, "REWRITE %s on at=%08X function=%08X%s\n", name, address, p.function,
                     verify ? " (verify)" : "");
        return patches;
    }
    if (thunk == &leaf_hook) {
        const leaf::Params p = leaf::parse(spec);  // validate even when off
        const int mode = leaf::mode();
        if (mode == 0) {
            return patches;
        }
        if (leaf::name_off(hook_base_name(spec), std::getenv("NWIIU_HLE_LEAF_OFF"))) {
            std::fprintf(stderr, "LEAF-HLE off at=%08X by NWIIU_HLE_LEAF_OFF: %.*s\n", address,
                         static_cast<int>(spec.size()), spec.data());
            return patches;
        }
        if (!leaf::verify_pattern(p, impl_->memory, address)) {
            std::fprintf(stderr, "LEAF-HLE NOT installed at=%08X: guest code is not the pattern of %.*s\n",
                         address, static_cast<int>(spec.size()), spec.data());
            return patches;
        }
        leaf::Params pp = p;
        const bool heap_set = leaf::apply_heap_override(std::getenv("NWIIU_HLE_LEAF_HEAP"), address, pp);
        {
            std::lock_guard lock(state->mutex);
            state->leaf_mode = mode;
            state->leaf_params[address] = pp;
            state->leaf_fast = leaf_fast_mode();
            g_leaf_epoch.fetch_add(1, std::memory_order_acq_rel);  // nxsched: cached copies are stale now
            if (mode == 2) {
                for (const uint32_t at : leaf::exits(p)) state->leaf_exit_of[at] = address;
            }
        }
        patches.emplace_back(address, thunk);
        if (mode == 2) {
            for (const uint32_t at : leaf::exits(p)) patches.emplace_back(at, &leaf_exit_check);
        }
        std::fprintf(stderr, "LEAF-HLE mode=%s at=%08X spec=%.*s%s%s\n", mode == 2 ? "verify" : "1",
                     address, static_cast<int>(spec.size()), spec.data(),
                     mode == 1 && state->leaf_fast == 1 ? " fast=1" : mode == 1 && state->leaf_fast == 2 ? " fast=verify" : "",
                     heap_set || pp.indexable() ? " (heap index row)" : "");
        return patches;
    }
    if (!hook_params(spec).empty()) {
        throw std::runtime_error("HLE hook '" + std::string(spec) +
                                 "' takes no parameters");
    }
    patches.emplace_back(address, thunk);
    return patches;
}

std::vector<uint32_t> native_hook_addresses(uint32_t address,
                                            std::string_view spec) {
    const NativeThunk thunk = find_native_hook(spec);
    if (thunk == nullptr) {
        throw std::runtime_error("unknown HLE hook '" + std::string(spec) + "'");
    }
    if (thunk == &lz11_loop) {
        // Gate-independent: the verify mode adds a checkpoint at the exit.
        return {address, parse_lz11_params(spec).exit};
    }
    if (thunk == &cheat_reg) {
        (void)cheats::parse_reg_edit(spec);  // gate-independent, like Lz11Loop
        return {address};
    }
    if (thunk == &bpe_loop) {
        (void)bpe::parse(spec);  // gate-independent
        return {address};
    }
    if (thunk == &task_wait_hook) {
        if (taskwait::is_signal_hook(spec)) (void)taskwait::parse_signal(spec);  // gate-independent
        else (void)taskwait::parse_wait(spec);
        return {address};
    }
    if (thunk == &rewrite_hook) {
        (void)rewrites::parse(spec);  // gate-independent
        return {address};
    }
    if (thunk == &leaf_hook) {
        // Gate-independent, as Lz11Loop: the verify checkpoints are covered too.
        std::vector<uint32_t> out{address};
        for (const uint32_t at : leaf::exits(leaf::parse(spec))) out.push_back(at);
        return out;
    }
    if (!hook_params(spec).empty()) {
        throw std::runtime_error("HLE hook '" + std::string(spec) +
                                 "' takes no parameters");
    }
    return {address};
}

Lz11HookStats lz11_hook_stats() {
    return {g_lz11.calls.load(), g_lz11.native.load(), g_lz11.declined.load(),
            g_lz11.verified.load(), g_lz11.mismatches.load(), g_lz11.bytes.load()};
}

void reset_lz11_hook_stats() {
    g_lz11.calls = 0;
    g_lz11.native = 0;
    g_lz11.declined = 0;
    g_lz11.verified = 0;
    g_lz11.mismatches = 0;
    g_lz11.bytes = 0;
}

const std::map<uint32_t, std::string>& default_hle_hooks() {
    // Mirrors the [hle_hooks] table of configs/wwhd-eu-v0.toml. If you change
    // one, change the other: game_config_test pins the profile's contents and
    // machine_test pins these.
    static const std::map<uint32_t, std::string> hooks{
        {0x0275F480u, "Yaz0Decode"},
    };
    return hooks;
}
} // namespace nwii::runtime
