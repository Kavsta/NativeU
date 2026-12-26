#pragma once

// nustate (2026-12-21): save states for NativeU titles (debug feature, default
// off). Design + limits: work/research/nustate-2026-12-21.md (local).
//
//   NWIIU_STATE=1                 Shift+= (or F10) saves a state (keep playing), Shift+- (or F11) relaunches
//                                 the game into the latest state of this title
//   NWIIU_STATE_DIR=<dir>         where states go (default $NWIIU_USER_DIR/states,
//                                 else ./states)
//   NWIIU_STATE_LOAD=<file>|latest  boot straight into a state (agents, b1)
//   NWIIU_STATE_SAVE_AT=<swap>[,<swap>...]  scripted saves at those swap counts
//   NWIIU_STATE_EXIT_AFTER_SAVE=1 exit (status 0) once the last scripted save is written
//
// Safe point: the start of Machine::run on the calling (main) thread. The
// cooperative scheduler is idle there and every guest thread is a CPUContext
// record (a blocked HLE call is retried on wake, so no host frame is live).
// A save request ends the scheduler's budget right after the next swap, so a
// state is frame aligned.
//
// nustate2 (2026-12-23), format v3: the header carries the SCHEMA key of the
// writer's state layout (state_archive.h schema walk over Machine::state_io).
// A state loads when the guest layout matches and this build reads the
// writer's schema (same key, or a key listed in schema_reads()). v2 states
// (no key) load while this build's layout is still a v2 wire layout. A state
// this build cannot read is refused with both keys, never half-loaded.
//   NWIIU_STATE_FORCE=1           try to load a state whose schema is not known to be readable
//                                 (the section markers still stop a misread; boot load exits 3)
//   NWIIU_STATE_SCHEMA_DUMP=<file>  write this build's schema, one line per field (diff two builds)
//   NWIIU_STATE_STREAM=1          (default off) load: decompress the file straight into guest pages
//                                 instead of file + whole payload in memory first (a Yoshi level state
//                                 is ~185 MB + ~690 MB that way; streamed: 1 MiB + the non-memory rest).
//                                 Meant for the Switch build; same result as the default path.
// After a load every derived host cache is invalidated (restore_epoch(),
// on_restore() callbacks, write generations) and parked pollers are woken.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "runtime/state_archive.h"

namespace nwii::runtime {
class Machine;
class GuestMemory;
struct CPUContext;
// memory.h and cpu_context.h are in the generated-shard header closure (a
// change there rebuilds every shard), so their state walkers live here.
// Guest memory: mappings + every touched non-zero 4 KiB page; a load maps
// missing ranges, writes the pages and zeroes touched pages absent from it.
void memory_state_io(GuestMemory& memory, state::Archive& ar);
// Every CPUContext field but native_executor (set before each native dispatch).
void state_io(state::Archive& ar, CPUContext& cpu);
}

namespace nwii::runtime::savestate {

inline constexpr char kMagic[8] = {'N', 'W', 'U', 'S', 'T', 'A', 'T', '1'};
// v2 adds title + layout (cross-build loading). v1 states still read; they
// load only into the build that wrote them (build_id). v3 adds schema.
// v4 adds GX2 special flags. v5 carries per-core ProcUI registrations, AX volumes and GX2 timestamps.
// v6 adds thread deallocators, controller settings and AX registration state.
inline constexpr uint32_t kFormatVersion = 6;

struct Header {
    uint32_t version{kFormatVersion};
    std::string build_id;  // writing runner (informational for v2)
    uint64_t title_id{};
    uint64_t swap{};
    std::string created;  // local time, YYYY-MM-DD HH:MM:SS
    std::string note;
    std::vector<std::pair<std::string, std::string>> env;  // NWIIU_* at save time
    uint64_t payload_bytes{};
    // v2: title config name (informational) and the guest code layout key: a
    // hash of the game's executable mappings as the boot image holds them.
    // Host-only changes (renderer, HLE, pacing) leave it unchanged.
    std::string title;
    std::string layout;
    // v3: schema key of the writer's state layout (16 hex digits).
    std::string schema;
};

// What a state must match to load here.
struct Identity {
    std::string build_id;
    std::string layout;
    std::string schema;  // "" = not checked (tests without a Machine)
};

// This build's schema key / its readable form (a walk of Machine::state_io:
// type level, the same for every machine of one build).
std::string schema_key(Machine& machine);
std::string schema_text(Machine& machine);
// True when a build whose schema is `mine` reads a payload written under
// `writer` as it is. `writer` empty = a v2 state (no key).
bool schema_reads(std::string_view writer, std::string_view mine);
void set_schema_for_tests(std::string schema);
// Real schema walks so far (identity() walks once per process; tests).
uint64_t schema_walks_for_tests();

// Identity of the running executable: Mach-O LC_UUID on Apple, else
// "<size>-<mtime>" of /proc/self/exe. Overridable for tests.
std::string build_id();
void set_build_id_for_tests(std::string id);

// File encoding: magic, version, header, then the zstd payload.
std::vector<uint8_t> encode(const Header& header, const std::vector<uint8_t>& payload, int level = 3);
Header decode_header(const std::vector<uint8_t>& file);
// Header + decompressed payload; throws state::StateError on a bad file.
std::pair<Header, std::vector<uint8_t>> decode(const std::vector<uint8_t>& file);
// Empty when the state can be loaded by this build, else the reason.
// v2 states key on the guest layout only (any host build); v1 states on build_id.
std::optional<std::string> refusal(const Header& header, const Identity& mine);
// Layout hash for tests / callers without a Machine: "" disables the check.
void set_layout_for_tests(std::string layout);
// This machine's identity (layout is computed once, at the first call: the
// first run boundary is before any guest instruction).
Identity identity(Machine& machine);

// Machine payload (tests use these directly).
std::vector<uint8_t> capture(Machine& machine);
// `version`: format version of the file the payload came from.
void restore(Machine& machine, std::vector<uint8_t> payload, uint32_t version = kFormatVersion);
// Derived host caches (anything computed from guest memory or guest state and
// kept outside the state) must not survive a load: restore() bumps the epoch,
// bumps every write generation (runtime/write_gen.h, where present) and runs
// the callbacks. Callbacks run on the restoring thread at the run boundary.
uint64_t restore_epoch();
void on_restore(std::function<void()> callback);

// File level (main thread, at a run boundary).
std::filesystem::path state_dir();
std::optional<std::filesystem::path> latest_state(const std::filesystem::path& dir);
// Writes atomically (tmp + rename); returns the path.
std::filesystem::path save_file(Machine& machine, const std::filesystem::path& dir,
                                const std::string& note, bool background);
void load_file(Machine& machine, const std::filesystem::path& path);

// Runtime hooks.
bool enabled();
// A save is waiting for a swap (cheap test for the scheduler loop).
extern std::atomic<bool> g_armed;
inline bool armed() { return g_armed.load(std::memory_order_relaxed); }
void request_save(const char* why);
void request_relaunch_latest();
// Machine::run loop (guest thread): true = end this run() now (a save is
// waiting and a swap completed since it was requested).
bool should_stop(uint64_t swap_count);
// Machine::run entry on the calling thread.
void at_run_boundary(Machine& machine);
// Wait for background writes (exit paths, tests).
void flush_writes();
// Short status for the window title ("state saved ...", 4 s), else empty.
std::string status_text();

} // namespace nwii::runtime::savestate
