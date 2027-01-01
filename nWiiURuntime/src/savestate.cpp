// nustate (2026-12-21): NativeU save states, see include/runtime/savestate.h.

#include "runtime/swhd_cpu.h"
#include "runtime/savestate.h"
#include "runtime/fs_replace.h"
#include "runtime/code_patch.h"  // map60
#define NWII_STATE_CODE_PATCH 1

#include "runtime/machine.h"
#include "runtime/state_archive.h"
#include "runtime/suspend_wait.h"
#include "runtime/yield_park.h"
#if __has_include("runtime/write_gen.h")
#include "runtime/write_gen.h"  // nxgen lines only
#define NWII_STATE_HAS_WGEN 1
#endif

#include <zstd.h>

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <tuple>
#include <functional>
#include <utility>

#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <crt_externs.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#endif

extern char** environ;

namespace nwii::runtime {

// ---- guest memory + CPU context (types in the generated-shard closure) ------
//
// memory.h is part of the header closure of the generated shards: any change
// there rebuilds every shard of every title. The walker therefore lives here
// and reads GuestMemory's mapping list, its mutex and its page accessor through
// the explicit-instantiation access rule ([temp.spec.general]: access checking
// does not apply to explicit instantiation arguments), with no header change.
namespace {
template <class Tag, auto Member>
struct StealMember {
    friend constexpr auto stolen(Tag) { return Member; }
};
template <class Tag, class T, T Member>
struct StealTyped {
    friend constexpr T stolen(Tag) { return Member; }
};
struct MappingsTag {
    friend constexpr auto stolen(MappingsTag);
};
struct MapMutexTag {
    friend constexpr auto stolen(MapMutexTag);
};
using PageConstFn = const uint8_t* (GuestMemory::*)(uint32_t) const;
using PageMutFn = uint8_t* (GuestMemory::*)(uint32_t);
struct PageConstTag {
    friend constexpr PageConstFn stolen(PageConstTag);
};
struct PageMutTag {
    friend constexpr PageMutFn stolen(PageMutTag);
};
template struct StealMember<MappingsTag, &GuestMemory::mappings_>;
template struct StealMember<MapMutexTag, &GuestMemory::map_mutex_>;
template struct StealTyped<PageConstTag, PageConstFn, &GuestMemory::page>;
template struct StealTyped<PageMutTag, PageMutFn, &GuestMemory::page>;

struct MapRec {
    uint32_t address{};
    uint32_t size{};
    MemoryPermissions permissions{};
};

std::vector<MapRec> mappings_of(GuestMemory& memory) {
    std::vector<MapRec> out;
    const std::lock_guard lock(memory.*stolen(MapMutexTag{}));
    for (const auto& m : memory.*stolen(MappingsTag{}))
        out.push_back(MapRec{m.address, m.size, m.permissions});
    return out;
}

// Every page index covered by `list` (sorted by address), ascending, once.
template <class Fn>
void for_each_page(const std::vector<MapRec>& list, Fn&& fn) {
    uint64_t next = 0;
    for (const auto& m : list) {
        uint64_t first = m.address >> 12;
        const uint64_t last = (uint64_t{m.address} + m.size - 1) >> 12;
        if (first < next) first = next;
        for (uint64_t pg = first; pg <= last; ++pg) fn(static_cast<uint32_t>(pg));
        next = last + 1;
    }
}
}  // namespace

void state_io(state::Archive& ar, CPUContext& cpu) {
    ar.fields(cpu.gpr, cpu.fpr, cpu.cr, cpu.xer, cpu.lr, cpu.ctr, cpu.pc, cpu.fpscr,
              cpu.reservation_address, cpu.reservation_value, cpu.reservation_valid,
              cpu.instruction_count, cpu.native_instruction_endpoint, cpu.current_instruction,
              cpu.pc_history, cpu.history_size, cpu.history_cursor, cpu.running, cpu.gqr);
}

namespace {
struct ArchiveSource {
    state::Archive& ar;
    void bytes(void* data, size_t n) { ar.bytes(data, n); }
};
struct FunctionSource {
    const std::function<void(void*, size_t)>& read;
    void bytes(void* data, size_t n) { read(data, n); }
};
template <class Source>
void load_memory_from(GuestMemory& memory, Source& source, std::vector<MapRec> saved);
// A section marker (state_archive.h section()) from a byte source.
void expect_section(const std::function<void(void*, size_t)>& read, std::string_view name) {
    uint64_t n = 0;
    read(&n, sizeof n);
    std::string tag(n <= 64 ? n : 0, '\0');
    if (n <= 64) read(tag.data(), n);
    if (tag != name)
        throw state::StateError("state archive: expected section '" + std::string(name) + "'");
}
// map60 (Mac play line only): code pages hold the original words in a state. Keyed on the include this
// file makes itself, not on the header being present in the tree (a stale header broke the Switch line).
#if defined(NWII_STATE_CODE_PATCH)
using CodeOriginal = code_patch::Unapplied;
#else
struct CodeOriginal {
    explicit CodeOriginal(GuestMemory&) {}
};
#endif
}  // namespace

// Pages are (page index, 4 KiB) records in address order; 0xFFFFFFFF ends them.
void memory_state_io(GuestMemory& memory, state::Archive& ar) {
    constexpr uint32_t kPage = 0x1000;
    constexpr uint32_t kEnd = 0xFFFFFFFFu;
    const auto page_c = stolen(PageConstTag{});
    if (ar.schema()) {
        // nustate2: mapping records (address, size, permissions), then (page index, 4 KiB) records.
        ar.schema_note("memory-pages-v1", sizeof(MemoryPermissions));
        return;
    }
    if (memory.flat_span(0, 1) != nullptr)
        throw state::StateError("save state: host-mapped guest memory is not supported");
    std::vector<MapRec> saved;
    if (ar.saving()) saved = mappings_of(memory);
    const uint64_t n = ar.count(saved.size());
    if (ar.loading()) saved.resize(n);
    if (ar.saving()) {
        for (auto& m : saved) ar.fields(m.address, m.size, m.permissions);
        static const std::array<uint8_t, kPage> zero{};
        ar.buffer().reserve(ar.buffer().size() + memory.resident_bytes() +
                            (memory.resident_bytes() >> 9) + 4096);
        for_each_page(saved, [&](uint32_t pg) {
            const uint8_t* bytes = (std::as_const(memory).*page_c)(pg << 12);
            if (bytes == nullptr || std::memcmp(bytes, zero.data(), kPage) == 0) return;
            uint32_t index = pg;
            ar.io(index);
            ar.bytes(const_cast<uint8_t*>(bytes), kPage);
        });
        uint32_t end = kEnd;
        ar.io(end);
        return;
    }
    ArchiveSource source{ar};
    load_memory_from(memory, source, std::move(saved));
}

namespace {
// Load side of the memory section after the mapping count: `saved` is sized, its records and the
// page records come from `source` (the archive, or the decompression stream: NWIIU_STATE_STREAM).
// Pages go straight into guest memory, so no copy of the section is needed.
template <class Source>
void load_memory_from(GuestMemory& memory, Source& source, std::vector<MapRec> saved) {
    constexpr uint32_t kPage = 0x1000;
    constexpr uint32_t kEnd = 0xFFFFFFFFu;
    const auto page_c = stolen(PageConstTag{});
    const auto page_m = stolen(PageMutTag{});
    for (auto& m : saved) {
        source.bytes(&m.address, sizeof m.address);
        source.bytes(&m.size, sizeof m.size);
        source.bytes(&m.permissions, sizeof m.permissions);
    }
    // The boot made the same mappings, or fewer (the game maps more).
    const auto live = mappings_of(memory);
    for (const auto& m : saved) {
        const bool same = std::any_of(live.begin(), live.end(), [&](const MapRec& l) {
            return l.address == m.address && l.size == m.size;
        });
        if (same) continue;
        try {
            memory.map(m.address, m.size, m.permissions);
        } catch (const std::exception& e) {
            throw state::StateError(std::string("save state: guest memory layout differs: ") +
                                    e.what());
        }
    }
    // Pages the boot touched that the state does not hold were zero at save: note what is touched
    // now, before the state's pages touch theirs.
    std::vector<uint8_t> boot_touched(size_t{1} << 20, 0);
    for_each_page(mappings_of(memory), [&](uint32_t pg) {
        if ((std::as_const(memory).*page_c)(pg << 12) != nullptr) boot_touched[pg] = 1;
    });
    for (;;) {
        uint32_t index{};
        source.bytes(&index, sizeof index);
        if (index == kEnd) break;
        if (index >= (uint32_t{1} << 20)) throw state::StateError("save state: bad page index");
        uint8_t* page = (memory.*page_m)(index << 12);
        if (page == nullptr) throw state::StateError("save state: page outside the guest mappings");
        source.bytes(page, kPage);
        boot_touched[index] = 0;
    }
    for (size_t pg = 0; pg < boot_touched.size(); ++pg)
        if (boot_touched[pg]) std::memset((memory.*page_m)(static_cast<uint32_t>(pg) << 12), 0, kPage);
}
}  // namespace

// ---- Machine -------------------------------------------------------------

std::string Machine::guest_layout() const {
    // FNV-style 64-bit word hash over every executable mapping's address,
    // size and (touched) page bytes, plus the entry point.
    uint64_t h = 0xcbf29ce484222325ull ^ image_.entry_point;
    const auto mix = [&](uint64_t v) {
        h = (h ^ v) * 0x100000001b3ull;
        h ^= h >> 29;
    };
    const auto page_c = stolen(PageConstTag{});
    const auto& memory = image_.memory;
    const auto list = mappings_of(image_.memory);
    uint64_t pages = 0;
    for (const auto& m : list) {
        if (!m.permissions.executable) continue;
        if (swhd::stop_mapping(m.address, m.size)) continue;  // the SWHD tier's sentinel pages, not guest code
        mix(m.address);
        mix(m.size);
        // 4 KiB from every page-step address of the mapping (layout format of
        // every v2 state). The bytes are read per guest page, zeros where a page
        // is not touched: identical to the arena (one flat mapping) value, and
        // no read past a separately allocated page (the old memcpy overflowed
        // there for a mapping that does not start on a page boundary).
        for (uint64_t a = m.address; a < uint64_t{m.address} + m.size; a += 0x1000) {
            const uint8_t* b = (memory.*page_c)(static_cast<uint32_t>(a));
            if (b == nullptr) continue;
            ++pages;
            uint8_t bytes[4096];
            for (uint32_t off = 0; off < sizeof bytes;) {
                const uint64_t x = a + off;
                const uint32_t n = std::min<uint32_t>(sizeof bytes - off,
                                                      0x1000u - static_cast<uint32_t>(x & 0xFFF));
                const uint8_t* src =
                    x < (uint64_t{1} << 32) ? (memory.*page_c)(static_cast<uint32_t>(x)) : nullptr;
                if (src != nullptr)
                    std::memcpy(bytes + off, src, n);
                else
                    std::memset(bytes + off, 0, n);
                off += n;
            }
            code_patch::restore_original(static_cast<uint32_t>(a), bytes);  // map60
            uint64_t w[512];
            std::memcpy(w, bytes, sizeof w);
            for (uint64_t v : w) mix(v);
        }
    }
    mix(pages);
    char buf[24];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

std::optional<std::string> Machine::state_refusal() const {
    // multicore: the parallel scheduler parks every worker at the run boundary (run_host_threads returns only
    // then), which is a stop-the-world safe point; refuse only if a worker could still be inside a slice.
    if (host_thread_count_ != 0 && !host_threads_parked())
        return "host-thread workers are not parked";
    // nxmalloc (NWIIU_NX_MALLOC=1) leaves empty per-thread entries behind: only a pending batch counts.
    for (const auto& [thread, batches] : synchronous_callbacks_)
        if (!batches.empty()) return "a synchronous guest callback is running";
    if (zlib_.open_streams() != 0)
        return "a zlib stream is open";
    return std::nullopt;
}

void Machine::state_load_memory(const std::function<void(void*, size_t)>& read) {
    expect_section(read, "memory");
    if (image_.memory.flat_span(0, 1) != nullptr)
        throw state::StateError("save state: host-mapped guest memory is not supported");
    [[maybe_unused]] const CodeOriginal original(image_.memory);
    uint64_t n = 0;
    read(&n, sizeof n);
    if (n > (uint64_t{1} << 20)) throw state::StateError("state archive: implausible element count");
    FunctionSource source{read};
    load_memory_from(image_.memory, source, std::vector<MapRec>(n));
}

void Machine::state_io(state::Archive& ar) {
    if (ar.loading() && ar.memory_streamed()) {
        // The memory section was restored by state_load_memory().
    } else {
        ar.section("memory");
        // Code pages are saved/restored with the original words (map60); the
        // patch is re-applied when the guard leaves scope.
        const code_patch::Unapplied original(image_.memory);
        memory_state_io(image_.memory, ar);
    }
    ar.section("machine");
    ar.io(threads_);  // loading builds new Thread objects, so the host-only thin lock log starts empty
    ar.fields(last_active_thread_, cross_core_wake_, scheduled_threads_, pinned_threads_,
              scheduler_slot_, enqueue_sequence_, pending_callbacks_, callback_saved_context_,
              active_callback_, callback_thread_address_, callback_return_address_,
              borrowed_sync_depth_, watched_movie_threads_, movie_thread_trace_count_,
              starve_guard_grants_);
    if (ar.loading()) {
        // This byte used to be padding. Never interpret it as a worker
        // selection for old archives or when no AX worker was created.
        if (ar.version() < 6 || !ax_worker_) {
            for (auto& cb : pending_callbacks_) cb.ax_frame_core = 3;
            if (active_callback_) active_callback_->ax_frame_core = 3;
        }
        live_threads_.clear();
        for (auto& t : threads_) live_threads_[t.address] = &t;
        reindex_threads();  // nxround: new Thread objects (order, ready hint, sleeper floor)
        current_ = nullptr;
        synchronous_callbacks_.clear();
        borrowed_thread_.store(callback_thread_address_, std::memory_order_relaxed);  // nxmpexit
        sched_changed();  // nxmpexit: new Thread objects (no cached verdicts / batch pointers)
    }
    ar.section("coreinit");
    coreinit_.state_io(ar);
    ar.section("fs");
    filesystem_.state_io(ar);
    ar.section("olv");
    olv_.state_io(ar);
    ar.section("nfp");
    nfp_.state_io(ar);
    ar.section("misc");
    misc_.state_io(ar);
    ar.section("runtime");
    cafe_runtime_.state_io(ar);
    // Guest time. With wall pacing the guest clock is the clock tie's target, not coreinit's
    // tick counter (which lags it), and alarms / thread wakes are in tie time. Restore the
    // counter to that time and re-tie, or a paced boot sleeps until wall catches up (b1 12-21:
    // a loaded state never presented a frame).
    ar.section("clock");
    uint64_t guest_now = ar.loading() ? 0 : current_time_ticks();
    ar.io(guest_now);
    if (ar.loading()) {
        if (guest_now > coreinit_.ticks()) coreinit_.advance_ticks(guest_now - coreinit_.ticks());
        if (clock_tie_ != nullptr && clock_tie_->started()) clock_tie_->rebase(coreinit_.ticks());
    }
    ar.section("end");
}

// ---- coreinit --------------------------------------------------------------

void CafeCoreinit::state_io(state::Archive& ar) {
    // asa: Cafe TLS blocks and the OSMapMemory window are not in the archive yet; refuse
    // rather than write a state that loads with a wrong allocator / TLS layout.
    if (ar.saving() && state_unsupported())
        throw state::StateError("save state: Cafe TLS / virtual memory in use (not saved yet)");
    // nxmutex: owner / recursion of thin mutexes live in their words; the archive sees the MutexStates.
    if (!ar.schema() && !ar.loading()) thin_save_sync();
    ar.fields(frame_heaps_, mem1_base_, fg_base_, mem2_base_, expanded_heaps_, unit_heaps_,
              block_heaps_, mutexes_, fast_mutexes_, message_queues_, armed_alarms_,
              alarm_check_tick_, dynload_alloc_, dynload_free_, cafe_libraries_,
              dynload_notify_callbacks_, shared_font_address_, overlay_arena_enabled_,
              global_exception_callbacks_, thread_exception_callbacks_, next_thread_id_, ticks_,
              events_, event_lenient_, pair_abi_, lenient_event_uses_, default_alloc_slot_,
              default_free_slot_, ghs_guest_heap_mutexes_, semaphores_, conds_, sleep_queues_,
              locked_cache_, wait_sequence_, home_button_menu_enabled_, dim_enabled_,
              interrupts_enabled_);
    if (!ar.schema() && ar.loading()) thin_rebuild();
    if (!ar.schema() && ar.loading() && overlay_arena_enabled_)
        virt_memory_.set_floor(0xA0000000u + 448u * 1024 * 1024);
}

// ---- Cafe runtime (AX, VPAD edges, proc_ui, padscore, act, GX2) -----------

void CafeRuntime::state_io(state::Archive& ar) {
    // fable-L2: the worker's ADPCM history back into ax_voices_ before it is saved / replaced. Not in the schema
    // walk (revB): that runs at every run boundary (identity()) and must not drain the mixer pipeline.
    if (!ar.schema()) ax_offload_sync();
    if (ar.version() >= 5) ar.io(device_volume_);
    else if (ar.loading()) device_volume_.fill(0x8000);
    ar.fields(final_mix_callbacks_, device_upsample_stages_, aux_callbacks_, aux_return_volume_,
              aux_processed_, audio_generation_, app_frame_callbacks_, frame_callback_,
              exceed_callback_, drcvs_mode_, audio_protect_depth_, audio_sample_phase_,
              audio_renderer_samples_, audio_aux_enabled_, audio_bulk_, ax_voices_,
              stick_state_, kpad_pro_dpad_state_, vpad_last_buttons_);
    if (ar.loading()) {
        vpad_repeat_at_ = 0;  // host monotonic deadline
        audio_read_ = audio_write_ = audio_count_ = 0;
        ax_offload_restart();
    }
    if (ar.version() >= 6) {
        ar.fields(frame_core_, app_frame_cores_, audio_initialized_, remix_matrices_, keyboard_initialized_);
    } else if (ar.loading()) {
        frame_core_ = 3;
        app_frame_cores_.fill(3);
        audio_initialized_ = audio_generation_ != 0;
        remix_matrices_.clear();
        keyboard_initialized_ = false;
    }
    ar.section("proc_ui");
    proc_ui_.state_io(ar);
    ar.section("padscore");
    padscore_.state_io(ar);
    ar.section("act");
    act_.state_io(ar);
    ar.section("gx2");
    gx2_.state_io(ar);
}

namespace savestate {
namespace {

std::string g_build_override;

std::string hex(const uint8_t* p, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) {
        s.push_back(d[p[i] >> 4]);
        s.push_back(d[p[i] & 15]);
    }
    return s;
}

std::string exe_path() {
#if defined(__APPLE__)
    char buf[4096];
    uint32_t size = sizeof buf;
    if (_NSGetExecutablePath(buf, &size) == 0) return buf;
    return {};
#else
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return {};
    buf[n] = 0;
    return buf;
#endif
}

std::string now_text(const char* fmt) {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[64];
    std::strftime(buf, sizeof buf, fmt, &tm);
    return buf;
}

std::string title_name() {
    if (const char* t = std::getenv("NWIIU_STATE_TITLE"); t && *t) return t;
    if (const char* c = std::getenv("NWIIU_TITLE_CONFIG"); c && *c)
        return std::filesystem::path(c).stem().string();  // e.g. yoshi-eu-v16
    std::string name = std::filesystem::path(exe_path()).filename().string();
    if (name.ends_with("-native")) name.resize(name.size() - 7);
    return name.empty() ? std::string("nwiiu") : name;
}

std::vector<std::pair<std::string, std::string>> nwiiu_env() {
    std::vector<std::pair<std::string, std::string>> out;
    for (char** e = environ; e && *e; ++e) {
        std::string_view kv(*e);
        if (!kv.starts_with("NWIIU_") || kv.starts_with("NWIIU_STATE")) continue;
        const auto eq = kv.find('=');
        if (eq == std::string_view::npos) continue;
        out.emplace_back(std::string(kv.substr(0, eq)), std::string(kv.substr(eq + 1)));
    }
    std::sort(out.begin(), out.end());
    return out;
}

void header_io(state::Archive& ar, Header& h) {
    ar.fields(h.version, h.build_id, h.title_id, h.swap, h.created, h.note, h.env,
              h.payload_bytes);
    if (h.version >= 2) ar.fields(h.title, h.layout);
    if (h.version >= 3) ar.fields(h.schema);
}

std::vector<uint8_t> read_all(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw state::StateError("cannot open state file " + path.string());
    in.seekg(0, std::ios::end);
    const auto size = in.tellg();
    in.seekg(0);
    std::vector<uint8_t> bytes(size > 0 ? static_cast<size_t>(size) : 0);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in) throw state::StateError("cannot read state file " + path.string());
    return bytes;
}

// Controller state. Requests come from the SDL thread (keys) and are acted on
// at the run boundary on the same thread; the guest loop only reads g_armed /
// g_req_swap.
std::atomic<bool> g_save_req{false};
std::atomic<bool> g_relaunch_req{false};
std::atomic<uint64_t> g_req_swap{0};
std::chrono::steady_clock::time_point g_armed_at;
std::string g_req_why;
std::mutex g_status_mutex;
std::string g_status;
std::chrono::steady_clock::time_point g_status_at;
std::thread g_writer;
bool g_boot_load_done = false;
std::vector<uint64_t> g_save_at;
size_t g_save_at_next = 0;

void set_status(std::string text) {
    std::fprintf(stderr, "STATE %s\n", text.c_str());
    std::lock_guard lock(g_status_mutex);
    g_status = std::move(text);
    g_status_at = std::chrono::steady_clock::now();
}

const char* env(const char* name) {
    const char* v = std::getenv(name);
    return v && *v ? v : nullptr;
}

}  // namespace

std::atomic<bool> g_armed{false};

std::string build_id() {
    if (!g_build_override.empty()) return g_build_override;
    static const std::string id = [] {
#if defined(__APPLE__)
        // LC_UUID of the main executable: ld derives it from the output, so
        // every relink of the runner gets a new id.
        const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(0));
        if (header != nullptr && header->magic == MH_MAGIC_64) {
            const auto* cmd = reinterpret_cast<const load_command*>(header + 1);
            for (uint32_t i = 0; i < header->ncmds; ++i) {
                if (cmd->cmd == LC_UUID) {
                    const auto* u = reinterpret_cast<const uuid_command*>(cmd);
                    return "uuid-" + hex(u->uuid, sizeof u->uuid);
                }
                cmd = reinterpret_cast<const load_command*>(
                    reinterpret_cast<const uint8_t*>(cmd) + cmd->cmdsize);
            }
        }
#endif
        struct stat st{};
        const std::string path = exe_path();
        if (!path.empty() && ::stat(path.c_str(), &st) == 0) {
            return "exe-" + std::to_string(st.st_size) + "-" + std::to_string(st.st_mtime);
        }
        return std::string("unknown");
    }();
    return id;
}

void set_build_id_for_tests(std::string id) { g_build_override = std::move(id); }

std::vector<uint8_t> encode(const Header& header_in, const std::vector<uint8_t>& payload,
                            int level) {
    Header header = header_in;
    header.payload_bytes = payload.size();
    state::Archive h;
    header_io(h, header);
    std::vector<uint8_t> out(kMagic, kMagic + sizeof kMagic);
    const auto put32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    put32(header.version);
    put32(static_cast<uint32_t>(h.buffer().size()));
    out.insert(out.end(), h.buffer().begin(), h.buffer().end());
    const size_t bound = ZSTD_compressBound(payload.size());
    const size_t at = out.size();
    out.resize(at + bound);
    ZSTD_CCtx* cctx = ZSTD_createCCtx();
    ZSTD_CCtx_setParameter(cctx, ZSTD_c_compressionLevel, level);
    ZSTD_CCtx_setParameter(cctx, ZSTD_c_nbWorkers, 4);  // ignored by a single-thread libzstd
    const size_t n = ZSTD_compress2(cctx, out.data() + at, bound, payload.data(), payload.size());
    ZSTD_freeCCtx(cctx);
    if (ZSTD_isError(n))
        throw state::StateError(std::string("state compression failed: ") + ZSTD_getErrorName(n));
    out.resize(at + n);
    return out;
}

namespace {
// Header + offset of the compressed payload.
std::pair<Header, size_t> parse_header(const std::vector<uint8_t>& file) {
    if (file.size() < 16 || std::memcmp(file.data(), kMagic, sizeof kMagic) != 0)
        throw state::StateError("not a NativeU save state (bad magic)");
    const auto get32 = [&](size_t at) {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= uint32_t{file[at + i]} << (8 * i);
        return v;
    };
    const uint32_t version = get32(8);
    if (version < 1 || version > kFormatVersion)
        throw state::StateError("save state format v" + std::to_string(version) +
                                ", this build reads v" + std::to_string(kFormatVersion));
    const uint32_t len = get32(12);
    if (len > file.size() - 16) throw state::StateError("save state header truncated");
    state::Archive h(std::vector<uint8_t>(file.begin() + 16, file.begin() + 16 + len));
    Header header;
    header_io(h, header);
    return {header, 16 + size_t{len}};
}
}  // namespace

Header decode_header(const std::vector<uint8_t>& file) { return parse_header(file).first; }

std::pair<Header, std::vector<uint8_t>> decode(const std::vector<uint8_t>& file) {
    auto [header, at] = parse_header(file);
    std::vector<uint8_t> payload(header.payload_bytes);
    const size_t n =
        ZSTD_decompress(payload.data(), payload.size(), file.data() + at, file.size() - at);
    if (ZSTD_isError(n) || n != payload.size())
        throw state::StateError("save state payload is corrupt or truncated");
    return {std::move(header), std::move(payload)};
}

// ---- schema ---------------------------------------------------------------
//
// kWireSchema is the key of the state layout of THIS source (savestate_test
// "schema is pinned" fails when a change moves it). When it moves:
//   - the wire bytes did not change (a field was only renamed): put the new key
//     in kWireSchema and the old one in kReadableSchemas;
//   - they did change: bump kFormatVersion, read the new fields only
//     `if (ar.version() >= N)` (state_archive.h) so older payloads still load,
//     put the new key in kWireSchema, keep the old keys in kReadableSchemas only if
//     that migration reads them, and drop kV2Wire if v2 payloads no longer read.
// v2 states carry no key: they were written with the layout of the 12-21/12-22
// play builds, now read via the legacy layout (checked 12-23: this walk on the
// play3 source 27c9e0fe, the Mac play line and the Switch line gives one key).
namespace {
constexpr std::string_view kLegacySchema = "cf03b3e96b0df4e8";
constexpr std::string_view kFlagsSchema = "9fed5b303185d589";
constexpr std::string_view kVolumeSchema = "13b6dbc0c2a4fa20";
constexpr std::string_view kWireSchema = "7031f0a9a942d0c7";
constexpr std::string_view kReadableSchemas[] = {kWireSchema, kVolumeSchema, kFlagsSchema, kLegacySchema};
constexpr bool kV2Wire = true;  // a v2 payload has kLegacySchema's layout
std::string g_schema_override;
}  // namespace

bool schema_reads(std::string_view writer, std::string_view mine) {
    if (mine.empty()) return true;  // not checked
    if (writer.empty()) return kV2Wire && mine == kWireSchema;
    if (writer == mine) return true;
    if (mine != kWireSchema) return false;  // a layout nobody pinned: only its own states
    for (const auto k : kReadableSchemas)
        if (writer == k) return true;
    return false;
}

void set_schema_for_tests(std::string schema) { g_schema_override = std::move(schema); }

namespace {
std::atomic<uint64_t> g_schema_walks{0};
}  // namespace

uint64_t schema_walks_for_tests() { return g_schema_walks.load(std::memory_order_relaxed); }

std::string schema_key(Machine& machine) {
    if (!g_schema_override.empty()) return g_schema_override == "-" ? "" : g_schema_override;
    g_schema_walks.fetch_add(1, std::memory_order_relaxed);
    state::Archive ar(state::Archive::SchemaTag{});
    ar.section("nwustate");
    machine.state_io(ar);
    char buf[24];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(ar.schema_hash()));
    return buf;
}

std::string schema_text(Machine& machine) {
    std::string text;
    state::Archive ar(state::Archive::SchemaTag{}, &text);
    ar.section("nwustate");
    machine.state_io(ar);
    return text;
}

std::optional<std::string> refusal(const Header& header, const Identity& mine) {
    if (header.version >= 2 && !header.layout.empty() && !mine.layout.empty()) {
        if (header.layout != mine.layout)
            return "state is for a different game binary/version (guest layout " + header.layout +
                   ", this build's is " + mine.layout + ")";
        // Same guest code: any host build whose state layout reads the writer's can load it.
        const std::string_view writer = header.version >= 3 ? std::string_view(header.schema)
                                                             : std::string_view();
        if (header.version >= 3 && writer.empty()) return std::nullopt;  // writer did not check
        const bool wrong_version = mine.schema == kWireSchema &&
            ((writer == kLegacySchema && header.version >= 4) ||
             (writer == kFlagsSchema && header.version != 4) ||
             (writer == kVolumeSchema && header.version != 5) ||
             (writer == kWireSchema && header.version != kFormatVersion));
        if ((!wrong_version && schema_reads(writer, mine.schema)) || env("NWIIU_STATE_FORCE") != nullptr)
            return std::nullopt;
        return "state layout differs: the state was written with schema " +
               (writer.empty() ? std::string("v2 (no key)") : std::string(writer)) +
               " by build " + header.build_id + ", this build's is " + mine.schema +
               " (a serialized struct changed since; load it with the build that wrote it, or "
               "take the spot again. NWIIU_STATE_FORCE=1 tries anyway)";
    }
    // v1 (no guest layout key). Its payload has the v2 wire layout (checked 12-23: the schema walk on
    // the v1 writer's source f7b9ec52 gives kLegacySchema), so a build that still reads v2 payloads loads
    // it; the game binary cannot be checked (load_file warns).
    if (header.version == 1 && header.build_id != mine.build_id && !mine.schema.empty() &&
        (schema_reads("", mine.schema) || env("NWIIU_STATE_FORCE") != nullptr))
        return std::nullopt;
    if (header.build_id != mine.build_id)
        return "state was saved by build " + header.build_id + ", this build is " +
               mine.build_id + " (format v" + std::to_string(header.version) +
               " carries no guest layout key; it only loads into the runner that wrote it)";
    return std::nullopt;
}

namespace {
std::string g_layout_override;
}
void set_layout_for_tests(std::string layout) { g_layout_override = std::move(layout); }

namespace {
// revB: the schema key is type level (the same for every machine of one build, savestate_test), but its walk runs
// every state_io of the machine. identity() is called at every run boundary (at_run_boundary), so walk once.
std::string cached_schema_key(Machine& machine) {
    if (!g_schema_override.empty()) return schema_key(machine);
    static const std::string key = schema_key(machine);
    return key;
}
}  // namespace

Identity identity(Machine& machine) {
    static std::string cached;
    if (!g_layout_override.empty())
        return {build_id(), g_layout_override == "-" ? "" : g_layout_override, cached_schema_key(machine)};
    if (cached.empty()) cached = machine.guest_layout();
    return {build_id(), cached, cached_schema_key(machine)};
}

std::vector<uint8_t> capture(Machine& machine) {
    state::Archive ar;
    ar.section("nwustate");
    machine.state_io(ar);
    return std::move(ar.buffer());
}

namespace {
std::atomic<uint64_t> g_restore_epoch{0};
std::mutex g_restore_mutex;
std::vector<std::function<void()>> g_restore_callbacks;
}  // namespace

uint64_t restore_epoch() { return g_restore_epoch.load(std::memory_order_acquire); }

void on_restore(std::function<void()> callback) {
    const std::lock_guard lock(g_restore_mutex);
    g_restore_callbacks.push_back(std::move(callback));
}

namespace {
void after_restore(Machine& machine);

// The compressed payload of a state file as a byte stream (NWIIU_STATE_STREAM).
class PayloadStream {
public:
    PayloadStream(const std::filesystem::path& path, size_t offset)
        : file_(std::fopen(path.c_str(), "rb")), dctx_(ZSTD_createDCtx()), in_(ZSTD_DStreamInSize()) {
        if (file_ == nullptr || std::fseek(file_, static_cast<long>(offset), SEEK_SET) != 0) {
            close();
            throw state::StateError("cannot open state file " + path.string());
        }
    }
    ~PayloadStream() { close(); }
    PayloadStream(const PayloadStream&) = delete;
    PayloadStream& operator=(const PayloadStream&) = delete;

    void read(void* data, size_t n) {
        ZSTD_outBuffer out{data, n, 0};
        while (out.pos < n) {
            if (zin_.pos == zin_.size) {
                const size_t got = ended_ ? 0 : std::fread(in_.data(), 1, in_.size(), file_);
                if (got == 0) throw state::StateError("save state payload is corrupt or truncated");
                zin_ = ZSTD_inBuffer{in_.data(), got, 0};
            }
            const size_t before = out.pos;
            const size_t r = ZSTD_decompressStream(dctx_, &out, &zin_);
            if (ZSTD_isError(r)) throw state::StateError("save state payload is corrupt or truncated");
            if (r == 0 && out.pos < n) ended_ = true;  // frame over, bytes still wanted
            if (ended_ && out.pos == before)
                throw state::StateError("save state payload is corrupt or truncated");
        }
        total_ += n;
    }
    uint64_t total() const { return total_; }

private:
    void close() {
        if (file_ != nullptr) std::fclose(file_);
        if (dctx_ != nullptr) ZSTD_freeDCtx(dctx_);
        file_ = nullptr;
        dctx_ = nullptr;
    }
    std::FILE* file_{};
    ZSTD_DCtx* dctx_{};
    std::vector<uint8_t> in_;
    ZSTD_inBuffer zin_{nullptr, 0, 0};
    uint64_t total_{};
    bool ended_{};
};

// Memory section from the stream into guest pages, the rest through an archive.
void restore_stream(Machine& machine, const std::filesystem::path& path, size_t offset,
                    const Header& header) {
    PayloadStream stream(path, offset);
    const std::function<void(void*, size_t)> read = [&](void* data, size_t n) { stream.read(data, n); };
    uint64_t n = 0;
    read(&n, sizeof n);
    std::string tag(n == 8 ? 8 : 0, '\0');
    if (n == 8) read(tag.data(), 8);
    if (tag != "nwustate") throw state::StateError("state archive: expected section 'nwustate'");
    machine.state_load_memory(read);
    if (stream.total() > header.payload_bytes)
        throw state::StateError("save state payload is corrupt or truncated");
    std::vector<uint8_t> rest(header.payload_bytes - stream.total());
    read(rest.data(), rest.size());
    state::Archive ar(std::move(rest));
    ar.set_version(header.version);
    ar.set_memory_streamed(true);
    machine.state_io(ar);
    if (!ar.at_end()) throw state::StateError("save state has trailing data");
    after_restore(machine);
}
}  // namespace

void restore(Machine& machine, std::vector<uint8_t> payload, uint32_t version) {
    state::Archive ar(std::move(payload));
    ar.set_version(version);
    ar.section("nwustate");
    machine.state_io(ar);
    if (!ar.at_end()) throw state::StateError("save state has trailing data");
    after_restore(machine);
}

namespace {
void after_restore(Machine& machine) {
    // nxtaskwait: workers parked by a TaskWait row re-check after a load (the
    // host-side registry of parked threads is not part of the state).
    machine.coreinit().task_wait_release_all();
    // nustate2: the same for the other host-side park registries (yield park,
    // suspend wait): a restored thread asleep on their wait object polls again
    // at once instead of sleeping out a timeout nobody registered.
    machine.wake_waiters(YieldPark::kWaitObject);
    machine.wake_waiters(SuspendWait::kWaitObject);
    // Derived host caches: every guest page was rewritten under them.
#if defined(NWII_STATE_HAS_WGEN)
    wgen::note_all(wgen::kSrcOther);
#endif
    g_restore_epoch.fetch_add(1, std::memory_order_acq_rel);
    std::vector<std::function<void()>> callbacks;
    {
        const std::lock_guard lock(g_restore_mutex);
        callbacks = g_restore_callbacks;
    }
    for (const auto& callback : callbacks) callback();
}
}  // namespace

std::filesystem::path state_dir() {
    if (const char* d = env("NWIIU_STATE_DIR")) return d;
    if (const char* u = env("NWIIU_USER_DIR")) return std::filesystem::path(u) / "states";
    return "states";
}

std::optional<std::filesystem::path> latest_state(const std::filesystem::path& dir) {
    std::error_code ec;
    std::optional<std::filesystem::path> best;
    std::filesystem::file_time_type best_time{};
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (e.path().extension() != ".nwstate") continue;
        const auto t = e.last_write_time(ec);
        if (!best || t > best_time) {
            best = e.path();
            best_time = t;
        }
    }
    return best;
}

void flush_writes() {
    if (g_writer.joinable()) g_writer.join();
}

std::filesystem::path save_file(Machine& machine, const std::filesystem::path& dir,
                                const std::string& note, bool background) {
    const auto t0 = std::chrono::steady_clock::now();
    Header header;
    header.build_id = build_id();
    header.title = title_name();
    header.layout = identity(machine).layout;
    header.schema = identity(machine).schema;
    header.swap = machine.cafe_runtime().gx2().state().swap_count;
    header.created = now_text("%Y-%m-%d %H:%M:%S");
    header.note = note;
    header.env = nwiiu_env();
    auto payload = std::make_shared<std::vector<uint8_t>>(capture(machine));
    const double capture_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const auto path = dir / (title_name() + "-" + now_text("%y%m%d-%H%M%S") + "-s" +
                             std::to_string(header.swap) + ".nwstate");
    auto write = [path, header, payload, capture_ms, t0] {
        try {
            const auto bytes = encode(header, *payload);
            const auto tmp = std::filesystem::path(path.string() + ".part");
            {
                std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                out.write(reinterpret_cast<const char*>(bytes.data()),
                          static_cast<std::streamsize>(bytes.size()));
                if (!out) throw state::StateError("cannot write " + tmp.string());
            }
            ::nwii::runtime::fsx::replace(tmp, path);
            const double ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - t0).count();
            char line[512];
            std::snprintf(line, sizeof line,
                          "SAVED %s swap=%" PRIu64 " raw_mb=%.1f file_mb=%.1f capture_ms=%.0f "
                          "total_ms=%.0f",
                          path.filename().c_str(), header.swap, payload->size() / 1048576.0,
                          bytes.size() / 1048576.0, capture_ms, ms);
            set_status(line);
        } catch (const std::exception& e) {
            set_status(std::string("SAVE-FAILED ") + e.what());
        }
    };
    flush_writes();
    if (background) {
        g_writer = std::thread(write);
    } else {
        write();
    }
    return path;
}

void load_file(Machine& machine, const std::filesystem::path& path) {
    const auto t0 = std::chrono::steady_clock::now();
    const bool streamed = env("NWIIU_STATE_STREAM") != nullptr;
    Header header;
    std::vector<uint8_t> payload;
    size_t payload_offset = 0;
    if (streamed) {
        // Header only: 16 bytes say how long it is.
        std::ifstream in(path, std::ios::binary);
        std::vector<uint8_t> head(16);
        in.read(reinterpret_cast<char*>(head.data()), 16);
        if (!in) throw state::StateError("cannot read state file " + path.string());
        uint32_t len = 0;
        std::memcpy(&len, head.data() + 12, sizeof len);
        if (len > (uint32_t{1} << 24)) throw state::StateError("save state header truncated");
        head.resize(16 + size_t{len});
        in.read(reinterpret_cast<char*>(head.data() + 16), len);
        if (!in) throw state::StateError("save state header truncated");
        std::tie(header, payload_offset) = parse_header(head);
    } else {
        std::tie(header, payload) = decode(read_all(path));
    }
    if (auto why = refusal(header, identity(machine))) throw state::StateError(*why);
    if (header.version == 1 && header.build_id != build_id())
        std::fprintf(stderr, "STATE v1 state from another build: the game binary is not checked (v1 has no layout key)\n");
    if (header.build_id != build_id())
        std::fprintf(stderr, "STATE cross-build load: saved by %s, running %s (guest layout %s)\n",
                     header.build_id.c_str(), build_id().c_str(), header.layout.c_str());
    const auto mine = nwiiu_env();
    for (const auto& [k, v] : header.env) {
        const auto it = std::find_if(mine.begin(), mine.end(),
                                     [&](const auto& p) { return p.first == k; });
        if (it == mine.end() || it->second != v)
            std::fprintf(stderr, "STATE env differs from the save: %s=%s (now %s)\n", k.c_str(),
                         v.c_str(), it == mine.end() ? "unset" : it->second.c_str());
    }
    if (streamed) restore_stream(machine, path, payload_offset, header);
    else restore(machine, std::move(payload), header.version);
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    char line[512];
    std::snprintf(line, sizeof line, "LOADED %s swap=%" PRIu64 " saved=%s ms=%.0f format=v%u epoch=%" PRIu64 "%s",
                  path.filename().c_str(), header.swap, header.created.c_str(), ms, header.version,
                  restore_epoch(), streamed ? " streamed" : "");
    set_status(line);
}

bool enabled() {
    static const bool on = env("NWIIU_STATE") != nullptr || env("NWIIU_STATE_LOAD") != nullptr ||
                           env("NWIIU_STATE_SAVE_AT") != nullptr;
    return on && std::string_view(env("NWIIU_STATE") ? env("NWIIU_STATE") : "1") != "0";
}

void request_save(const char* why) {
    g_req_why = why ? why : "";
    g_save_req.store(true);
}

void request_relaunch_latest() { g_relaunch_req.store(true); }

bool should_stop(uint64_t swap_count) {
    return g_armed.load(std::memory_order_relaxed) &&
           swap_count != g_req_swap.load(std::memory_order_relaxed);
}

std::string status_text() {
    std::lock_guard lock(g_status_mutex);
    if (g_status.empty() ||
        std::chrono::steady_clock::now() - g_status_at > std::chrono::seconds(4))
        return {};
    // Title form: the first word + file name.
    return g_status.substr(0, 96);
}

namespace {
[[noreturn]] void relaunch(const std::filesystem::path& state) {
    const std::string exe = exe_path();
    ::setenv("NWIIU_STATE_LOAD", state.c_str(), 1);
    ::unsetenv("NWIIU_STATE_SAVE_AT");
    std::fflush(nullptr);
#if defined(__APPLE__)
    char** argv = *_NSGetArgv();
#else
    static char* fallback[] = {nullptr, nullptr};
    fallback[0] = const_cast<char*>(exe.c_str());
    char** argv = fallback;
#endif
#if defined(NWIIU_PLATFORM_SWITCH)
    (void)argv;  // nxbest: no exec on Horizon (newlib has no execv); boot into the state with NWIIU_STATE_LOAD
    std::fprintf(stderr, "STATE RELAUNCH-FAILED: not supported on Switch (start again with NWIIU_STATE_LOAD=%s)\n", state.c_str());
#else
    ::execv(exe.c_str(), argv);
    std::fprintf(stderr, "STATE RELAUNCH-FAILED execv %s: %s\n", exe.c_str(), std::strerror(errno));
#endif
    std::_Exit(3);
}

void parse_save_at() {
    static bool parsed = false;
    if (parsed) return;
    parsed = true;
    if (const char* at = env("NWIIU_STATE_SAVE_AT")) {
        std::stringstream ss(at);
        std::string part;
        while (std::getline(ss, part, ','))
            if (!part.empty()) g_save_at.push_back(std::strtoull(part.c_str(), nullptr, 10));
        std::sort(g_save_at.begin(), g_save_at.end());
    }
}
}  // namespace

void at_run_boundary(Machine& machine) {
    parse_save_at();
    const Identity mine = identity(machine);  // layout key from the boot image, before guest code runs
    if (!g_boot_load_done) {
        g_boot_load_done = true;
        std::fprintf(stderr, "STATE format=v%u schema=%s%s layout=%s build=%s\n", kFormatVersion,
                     mine.schema.c_str(), mine.schema == kWireSchema ? "" : " (unpinned)",
                     mine.layout.c_str(), mine.build_id.c_str());
        if (const char* dump = env("NWIIU_STATE_SCHEMA_DUMP")) {
            std::ofstream out(dump, std::ios::trunc);
            out << "schema " << mine.schema << "\n" << schema_text(machine);
        }
        if (const char* load = env("NWIIU_STATE_LOAD")) {
            std::filesystem::path path = load;
            if (path == "latest") {
                const auto latest = latest_state(state_dir());
                if (!latest) {
                    std::fprintf(stderr, "STATE LOAD-REFUSED no .nwstate in %s\n",
                                 state_dir().c_str());
                    std::_Exit(3);
                }
                path = *latest;
            }
            try {
                load_file(machine, path);
            } catch (const std::exception& e) {
                std::fprintf(stderr, "STATE LOAD-REFUSED %s: %s\n", path.c_str(), e.what());
                std::_Exit(3);
            }
            return;
        }
    }
    const uint64_t swap = machine.cafe_runtime().gx2().state().swap_count;
    if (g_relaunch_req.exchange(false)) {
        const auto latest = latest_state(state_dir());
        if (!latest) {
            set_status("LOAD no state yet (Shift+= saves one)");
        } else {
            try {
                std::ifstream in(*latest, std::ios::binary);
                std::vector<uint8_t> head(1 << 16);
                in.read(reinterpret_cast<char*>(head.data()),
                        static_cast<std::streamsize>(head.size()));
                head.resize(static_cast<size_t>(in.gcount()));
                const auto header = decode_header(head);
                if (auto why = refusal(header, identity(machine))) {
                    set_status("LOAD-REFUSED " + *why);
                } else {
                    flush_writes();
                    std::fprintf(stderr, "STATE RELAUNCH into %s\n", latest->c_str());
                    relaunch(*latest);
                }
            } catch (const std::exception& e) {
                set_status(std::string("LOAD-REFUSED ") + e.what());
            }
        }
    }
    if (g_save_at_next < g_save_at.size() && !g_armed.load() && !g_save_req.load() &&
        swap + 1 >= g_save_at[g_save_at_next]) {
        g_req_why = "SAVE_AT " + std::to_string(g_save_at[g_save_at_next]);
        g_save_req.store(true);
        ++g_save_at_next;
    }
    if (g_save_req.exchange(false)) {
        if (swhd::active()) {  // macyoshi-swhdcpu: fibers hold registers the saved contexts would miss
            set_status("SAVE-REFUSED: SWHD CPU tier (NWIIU_SWHD_CPU) is on");
            return;
        }
        g_req_swap.store(swap);
        g_armed_at = std::chrono::steady_clock::now();
        g_armed.store(true);
        return;  // the scheduler ends its budget after the next swap
    }
    if (!g_armed.load()) return;
    const bool swapped = swap != g_req_swap.load();
    const auto waited = std::chrono::steady_clock::now() - g_armed_at;
    if (!swapped && waited < std::chrono::seconds(2)) return;  // no swap yet (load screen?)
    if (auto why = machine.state_refusal()) {
        if (waited < std::chrono::seconds(5)) return;
        g_armed.store(false);
        set_status("SAVE-REFUSED " + *why);
        return;
    }
    g_armed.store(false);
    try {
        const bool scripted_last = g_req_why.starts_with("SAVE_AT") &&
                                   g_save_at_next >= g_save_at.size();
        const bool exit_after = scripted_last && env("NWIIU_STATE_EXIT_AFTER_SAVE");
        save_file(machine, state_dir(), g_req_why, !exit_after);
        if (exit_after) {
            std::fprintf(stderr, "STATE exit after the last scripted save\n");
            std::fflush(nullptr);
            std::_Exit(0);
        }
    } catch (const std::exception& e) {
        set_status(std::string("SAVE-FAILED ") + e.what());
    }
}

} // namespace savestate
} // namespace nwii::runtime
