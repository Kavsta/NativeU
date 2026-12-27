#pragma once
// multicore2 (2026-12-23): the serial fast paths of the generated shards with parallel guest cores.
//
// The shard headers ppc_integer_region.h (integer regions, generated with NWIIU_INTEGER_REGIONS=1) and
// counted_copy.h (counted byte copies, NWIIU_COPY_LOOPS=1) turn themselves off when NWIIU_HOST_THREADS is non-zero
// (upstream 755ab79b, no reason given). Both borrow guest bytes after a page check (region_span / validate_range)
// and then write through the arena without a second check. That is the same check-then-access as every inline
// guest load/store (GuestMemory::load_hot/store_hot), only over a few more instructions, and it is safe with other
// host threads running guest code because:
//   - the arena is one host mapping that is never unmapped or decommitted while the guest runs;
//   - a page's fast bits are cleared only by map() on a page that is NOT wholly covered (a fully mapped fast page
//     cannot be remapped: overlapping maps throw), and by the page watch (memory_watch.h);
//   - the page watch is installed only by NWIIU_SO_GUEST_SYNC / NWIIU_SO_AUDIT (stream-out audit), whose callback
//     already assumes one guest host thread.
// So with parallel cores the fast paths stay on unless a page watch can be installed, or NWIIU_GUEST_CORES_FAST=0.
// Machine exports the answer to the shard headers as NWIIU_HOST_THREADS (0 = fast paths on), so the shard headers
// (and the shard genid) are unchanged.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace nwii::runtime::guestcores {

inline bool word_on(const char* v) { return v != nullptr && v[0] != '\0' && std::strcmp(v, "0") != 0; }

// fast_word = NWIIU_GUEST_CORES_FAST (default on), so_guest_sync / so_audit = the page-watch words.
inline bool serial_fast_paths_ok(const char* fast_word, const char* so_guest_sync, const char* so_audit) {
    if (fast_word != nullptr && std::strcmp(fast_word, "0") == 0) return false;
    return !word_on(so_guest_sync) && !word_on(so_audit);
}

// Value Machine exports as NWIIU_HOST_THREADS for the shard headers when NWIIU_GUEST_CORES chose the scheduler.
inline unsigned shard_host_threads_word(unsigned host_threads, bool fast_paths_ok) {
    return host_threads == 0 || fast_paths_ok ? 0u : host_threads;
}


// nxbootmc (2026-12-23) NWIIU_THREAD_CORE=<thread hex>:<cafe core>[,...] (default off, any platform): the scheduler
// runs that guest thread on that Cafe core only (Machine::enqueue replaces its affinity, clears a pinned core; the
// guest-visible OSThread affinity is not touched). With NWIIU_GUEST_CORES=2|3 this moves a thread onto another host
// worker, e.g. a job worker that shares Cafe core 1 with the 60 Hz main thread. Malformed entries are skipped.
inline std::vector<std::pair<uint32_t, uint8_t>> parse_thread_cores(const char* text) {
    std::vector<std::pair<uint32_t, uint8_t>> out;
    if (text == nullptr) return out;
    const char* p = text;
    while (*p != '\0') {
        char* end = nullptr;
        const unsigned long thread = std::strtoul(p, &end, 16);
        bool ok = end != p && *end == ':';
        unsigned long core = 99;
        if (ok) {
            const char* q = end + 1;
            core = std::strtoul(q, &end, 10);
            ok = end != q && core <= 2 && thread != 0 && thread <= 0xFFFFFFFFul && (*end == ',' || *end == '\0');
        }
        if (ok) out.emplace_back(static_cast<uint32_t>(thread), static_cast<uint8_t>(core));
        while (*end != '\0' && *end != ',') ++end;  // skip the rest of a malformed entry
        p = *end == ',' ? end + 1 : end;
    }
    return out;
}

// nximport (2026-12-23): NWIIU_THREAD_CORE rules that also match a thread by its entry point or its OSSetThreadName
// name, so a profile can place a library's thread on any title without knowing its (heap) address:
//   <thread hex>:<core>        the OSThread address (as parse_thread_cores)
//   entry=<hex>:<core>         the thread entry point (OSThread +0x39C)
//   name=<text>:<core>         the thread name, exact (OSThread +0x5C0); the LAST ':' of the entry separates the
//                              core, so C++ names work: name=nw::snd::SoundThread:2
// Entries are comma-separated (names cannot contain ','); malformed entries are skipped.
struct ThreadCoreRule {
    enum Kind : uint8_t { address, entry, name };
    Kind kind = address;
    uint32_t value = 0;  // address or entry
    std::string text;    // name
    uint8_t core = 0;
};
inline std::vector<ThreadCoreRule> parse_thread_core_rules(const char* text) {
    std::vector<ThreadCoreRule> out;
    if (text == nullptr) return out;
    const std::string all{text};
    size_t start = 0;
    while (start <= all.size()) {
        size_t end = all.find(',', start);
        if (end == std::string::npos) end = all.size();
        const std::string item = all.substr(start, end - start);
        start = end + 1;
        const size_t colon = item.rfind(':');
        if (colon == std::string::npos || colon + 2 != item.size() || item[colon + 1] < '0' || item[colon + 1] > '2')
            continue;
        ThreadCoreRule r;
        r.core = static_cast<uint8_t>(item[colon + 1] - '0');
        std::string key = item.substr(0, colon);
        if (key.rfind("name=", 0) == 0) {
            r.kind = ThreadCoreRule::name;
            r.text = key.substr(5);
            if (r.text.empty() || r.text.size() > 63) continue;
        } else {
            if (key.rfind("entry=", 0) == 0) {
                r.kind = ThreadCoreRule::entry;
                key = key.substr(6);
            }
            if (key.empty() || key.size() > 8) continue;
            char* stop = nullptr;
            const unsigned long v = std::strtoul(key.c_str(), &stop, 16);
            if (stop == nullptr || *stop != '\0' || v == 0) continue;
            r.value = static_cast<uint32_t>(v);
        }
        out.push_back(std::move(r));
    }
    return out;
}
// The Cafe core of the first rule that matches, or -1.
inline int match_thread_core(const std::vector<ThreadCoreRule>& rules, uint32_t address, uint32_t entry,
                             const char* name) {
    for (const auto& r : rules) {
        if ((r.kind == ThreadCoreRule::address && r.value == address) ||
            (r.kind == ThreadCoreRule::entry && r.value == entry) ||
            (r.kind == ThreadCoreRule::name && name != nullptr && r.text == name))
            return r.core;
    }
    return -1;
}
// nximport: NWIIU_NX_WORKER_CORE's thread entry merged into an existing NWIIU_THREAD_CORE (a profile row or the card
// may already place other threads); the existing value wins for the same thread.
inline std::string merge_thread_core(const char* existing, const std::string& add) {
    if (existing == nullptr || existing[0] == '\0') return add;
    const std::string have{existing};
    const std::string key = add.substr(0, add.find(':') + 1);
    if (("," + have).find("," + key) != std::string::npos) return have;
    return have + "," + add;
}

// nxbootmc NWIIU_NX_WORKER_CORE=<thread hex>:<host core> (Switch, default off): give that guest thread its own host
// core. Expands (only words not already set) to NWIIU_GUEST_CORES=2 (host worker 0 = Cafe cores 0+2, worker 1 =
// Cafe core 1 = the main thread), NWIIU_THREAD_CORE=<thread>:0 and NWIIU_NX_CAFE_CORES=<host>,<guest core>,<host>.
struct WorkerCoreWords {
    bool ok = false;
    std::string thread_core, cafe_cores;
};
inline WorkerCoreWords worker_core_words(const char* text, int guest_host_core, int max_core) {
    WorkerCoreWords w;
    if (text == nullptr || guest_host_core < 0 || guest_host_core > max_core) return w;
    // pmload (33335279, re-done on the nximport rule syntax): `@<entry hex>:<host core>` moves the thread(s) whose
    // OSThread entry is that address (Color Splash's loader address shifts between runs, its entry does not).
    const bool by_entry = text[0] == '@';
    const char* s = by_entry ? text + 1 : text;
    char* end = nullptr;
    const unsigned long thread = std::strtoul(s, &end, 16);
    if (end == s || *end != ':' || thread == 0 || thread > 0xFFFFFFFFul) return w;
    const char* q = end + 1;
    const long host = std::strtol(q, &end, 10);
    if (end == q || *end != '\0' || host < 0 || host > max_core || host == guest_host_core) return w;
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s%08lX:0", by_entry ? "entry=" : "", thread);
    w.thread_core = buf;
    std::snprintf(buf, sizeof buf, "%ld,%d,%ld", host, guest_host_core, host);
    w.cafe_cores = buf;
    w.ok = true;
    return w;
}

// maccores (2026-12-26) NWIIU_WORKER_THREAD=<thread hex>|@<entry hex>|name=<text> (default off, every platform):
// the generic form of the Switch's NWIIU_NX_WORKER_CORE without the host-core pin. Gives that guest thread its own
// host worker: expands (only words not already set) to NWIIU_GUEST_CORES=2 (host worker 0 = Cafe cores 0+2, worker
// 1 = Cafe core 1 = the guest main thread) and adds <thread>:0 to NWIIU_THREAD_CORE (an existing rule for the same
// thread wins). The thread comes from the title profile; nothing here knows a title. ok=false = malformed (ignored).
struct WorkerThreadWords {
    bool ok = false;
    std::string thread_core;  // rule to merge into NWIIU_THREAD_CORE
};
inline WorkerThreadWords worker_thread_words(const char* text) {
    WorkerThreadWords w;
    if (text == nullptr || text[0] == '\0') return w;
    if (std::strncmp(text, "name=", 5) == 0) {
        const char* n = text + 5;
        if (n[0] == '\0' || std::strchr(n, ',') != nullptr || std::strlen(n) > 63) return w;  // ':' ok (C++ names)
        w.thread_core = std::string{"name="} + n + ":0";
        w.ok = true;
        return w;
    }
    const bool by_entry = text[0] == '@';
    const char* s = by_entry ? text + 1 : text;
    char* end = nullptr;
    const unsigned long thread = std::strtoul(s, &end, 16);
    if (end == s || *end != '\0' || thread == 0 || thread > 0xFFFFFFFFul) return w;
    char buf[48];
    std::snprintf(buf, sizeof buf, "%s%08lX:0", by_entry ? "entry=" : "", thread);
    w.thread_core = buf;
    w.ok = true;
    return w;
}

}  // namespace nwii::runtime::guestcores
