#pragma once

// Static shader scanner: walks a title's shader containers (NW4F *.bfsha[.lz]
// for Color Splash), derives the exact translator inputs the runtime would
// build (through the same pure pm4 decode/synthesis code and the same key
// functions) and pre-fills the shader cache directory:
//
//   st/<stagekey>.nwst   pixel stages (100 %) and vertex stages for every vertex
//                        signature known from harvested journal sources
//   tr/, src/            full pair entries for (VS, PS, fetch) triples whose
//                        fetch program is known (harvested from src blobs)
//   scan/manifest.nwsm   deterministic text manifest
//   scan/report.txt      counts + translator conformance (failures grouped)
//
// Profile gating: configs/<game>.toml `[shader_scan]`; no section = refuse.
// Caches are local only (game-derived); never commit them.

#include "runtime/latte_shader.h"
#include "runtime/pipeline_list.h"
#include "runtime/shader_cache.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include "runtime/wua_vfs.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::scan {

struct Profile {
    std::vector<std::string> containers;   // "nw4f_bfsha" | "gfd" | "rpx_gfd" (static shader structs in <root>/code/*.rpx)
                                           // | "sharcfb" (AGL SHARCFB archives, also inside Yaz0 / SARC; runtime/sharc.h)
                                           // | "sarc_gfd" (GX2 GFD streams inside the Yaz0 / SARC archives of
                                           //   sharc_extensions, e.g. a BFRES's embedded .gsh files; gfd keys)
                                           // | "gfac" (Good-Feel GFAC *.gfa archives, GFCP byte-pair compressed:
                                           //   FSHA archives embedded in members (BFRES) as nw4f_bfsha, "Gfx2"
                                           //   streams in members (gsh, effect ptcl) as gfd; runtime/gfac.h)
                                           // | "unity_assets" (Unity 4.x serialized files under the roots, found by
                                           //   their header: the Shader objects' "!!CAFE" pipeline blobs, keyed from
                                           //   the GX2 struct words like gfd; runtime/unity_assets.h)
    // "fsha_gx2": *.bfsha files and *.bfres files whose FSHA archives hold GX2
    // structs (no display lists); keyed like gfd (runtime/gfd.h).
    // gfd: file extensions (without dot, optionally wrapped in .lz) whose bytes
    // are searched for embedded "Gfx2" shader containers (default gsh, ptcl).
    // gfd shaders always key from the GX2 struct words (the runtime's
    // GX2SetVertexShader path), whatever key_path says for display-list archives.
    std::vector<std::string> extensions;
    // sharcfb: file extensions (without dot) opened as SHARCFB / Yaz0 / SARC
    // (default sharcfb, sarc, szs, pack). Keyed from the GX2 struct words.
    std::vector<std::string> sharc_extensions;
    // gfac: file extensions (without dot) opened as GFAC archives (default gfa).
    std::vector<std::string> gfac_extensions;
    std::vector<std::string> roots;        // relative to the title root
    std::vector<std::string> compression;  // "lz11_wrapped", "none", "gzip" (*.gz gfd files, only when named)
    std::string key_path = "pm4_dl";       // "pm4_dl" | "gx2_struct"
    bool skip_streamout = true;
    uint32_t max_vs_signatures_per_program = 8;
};

struct ProfileResult {
    std::optional<Profile> profile;
    std::string error;  // missing section / unknown value
};

// Parses the `[shader_scan]` section of a TOML text (minimal subset: strings,
// string arrays, bools, integers, comments).
ProfileResult parse_profile(std::string_view toml_text);
ProfileResult load_profile(const std::filesystem::path& toml_file);
// Checks container/key_path/compression names and their compatibility.
std::string validate_profile(const Profile& p);

struct Options {
    std::filesystem::path title_root;
    // A .wua title (set instead of walking title_root): the scan lists and reads the archive in place, update
    // layer over base, with Loadiine-relative virtual paths. Generic: first-launch scan of a .wua-only install.
    std::shared_ptr<wua::Archive> archive;
    Profile profile;
    std::filesystem::path cache_dir;
    std::string stamp;                    // default: shcache::build_stamp()
    unsigned threads = 1;
    bool dry_run = false;
    bool write_pairs = true;              // pair (tr/ + src/) entries from harvested fetches
    std::filesystem::path signatures_from;  // cache dir whose src/ blobs give vertex inputs
    std::filesystem::path signatures_file;  // pmprep: .nwsg from nwiiu_pipeline_merge sigs (no src/ blobs needed)
    bool write_index = true;                // pmprep: write <cache>/st_index.nwsi (stamp-free id -> stage key)
    std::filesystem::path verify_journal;   // cache dir whose src/ blobs are checked (K5)
    // Vertex register variants (.nwvr, plist::VariantRecord): scanned vertex stages rebuilt with the named register
    // word edits are added when their stage id matches the record exactly (needs signatures). Empty = none.
    std::filesystem::path variants_file;
    // Harvest: write a variant record for every verify_journal blob whose vertex program is scanned but whose
    // registers match no scanned stage (diff <= variant_max_words) into this file (merged with its contents);
    // the scan then returns without translating anything.
    std::filesystem::path emit_variants;
    size_t variant_max_words = 32;
    shcache::StageTranslators stages;     // replaceable for tests
    // csshaderlist S2 (in-process first-launch scan): collect the PS programs
    // and their display-list register words here instead of translating PS
    // stages (a PS stage depends on draw state, the cube mask, under the
    // Color Splash gates; the prewarm resolver translates the exact variant a
    // list record names). nullptr = translate PS stages as before.
    plist::PsCatalog* ps_catalog = nullptr;
    // Progress for the card (optional): done/total units (files, then VS jobs).
    std::atomic<uint64_t>* progress_done = nullptr;
    std::atomic<uint64_t>* progress_total = nullptr;
    bool write_reports = true;            // scan/manifest.nwsm + scan/report.txt
    bool conformance = true;              // translate signature-less VS too (test only, not stored)
    bool test_reverse_listing = false;    // test hook: reverse directory listing before sorting
    uint64_t test_stop_after_stage_writes = 0;  // test hook: simulate a kill (0 = off)
};

struct Failure {
    std::string where;    // e.g. "basic:PS#12"
    std::string message;  // first line of the exception text
};

struct Report {
    bool refused = false;     // profile/env refusal (exit 2)
    std::string refusal;
    size_t files_seen = 0;
    size_t archives = 0, archives_failed = 0, archives_duplicate = 0;
    size_t gfd_files = 0, gfd_shaders = 0;  // gfd container: files read, shaders found
    size_t sharc_files = 0, sharc_shaders = 0;  // sharcfb container: files with shaders, shaders found
    size_t sharc_payloads = 0, sharc_yaz0 = 0, sharc_sarc = 0, sharc_errors = 0;  // BAHS payloads, archives opened, damage
    size_t sarc_gfd_files = 0, sarc_gfd_payloads = 0, sarc_gfd_shaders = 0;  // sarc_gfd container
    // gfac container: archives read, members, bytes decompressed, embedded FSHA archives / Gfx2 shaders found
    size_t gfac_files = 0, gfac_failed = 0, gfac_members = 0, gfac_fsha = 0, gfac_gfd_members = 0, gfac_gfd_shaders = 0;
    uint64_t gfac_bytes = 0;
    // unity_assets container: serialized files read, refused (unsupported format / Unity version, damaged
    // metadata), Shader objects, "!!CAFE" strings, pipeline blobs decoded, damaged programs + objects
    size_t unity_files = 0, unity_refused = 0, unity_shaders = 0, unity_programs = 0, unity_blobs = 0,
           unity_damaged = 0;
    size_t vs_stages = 0, ps_stages = 0, other_stages = 0;
    size_t unique_vs = 0, unique_ps = 0, programs = 0;
    // Distinct scanned programs (stamp-free ids, sorted): program_id of each VS program, ps_stage_id of each PS
    // program, the ids pipeline lists and signature files name (coverage of a harvested list).
    std::vector<shcache::ShaderKey> vs_programs, ps_programs;
    size_t streamout_archives = 0, streamout_skipped = 0;
    size_t ps_translated = 0, ps_cached = 0;
    size_t vs_translated = 0, vs_cached = 0, vs_conformance = 0, vs_no_signature = 0;
    size_t pair_written = 0, pair_cached = 0;
    size_t stage_writes = 0;    // st/ files written by this run
    size_t blobs_harvested = 0, blobs_failed = 0;
    size_t sig_records = 0, sig_matched = 0, index_entries = 0;  // pmprep
    size_t ps_catalog = 0;  // csshaderlist S2: PS variants collected (not translated)
    size_t variants_loaded = 0, variants_built = 0, variants_emitted = 0;  // register variants (.nwvr)
    // Harvest (emit_variants): why the variant file was not written (an existing file this build cannot read is
    // left as is instead of being replaced by the new records alone; a failed write). Empty = written.
    std::string emit_error;
    // Register variants the scan could not rebuild: "<vs_id> base <program id>: <reason>" (ids only). A record
    // here leaves every list record with that vs_id unresolved; the harvest check drops it with its records.
    std::vector<std::string> variant_misses;
    std::vector<std::string> verify_misses;  // journal blobs whose VS or PS program is not in the scanned containers (program ids)
    size_t verify_blobs = 0, verify_pair_hit = 0, verify_vs_hit = 0, verify_ps_hit = 0;
    // distinct journal programs (program_id) and how many of them the scan holds (static coverage of play)
    size_t verify_vs_programs = 0, verify_ps_programs = 0, verify_vs_programs_hit = 0, verify_ps_programs_hit = 0;
    bool interrupted = false;  // test hook fired
    std::vector<Failure> failures;
    std::map<std::string, size_t> failure_groups;  // normalised message -> count
    std::map<std::string, std::string> failure_sample;  // normalised -> first raw message
    std::vector<std::string> archive_errors;      // "<path>: <error>"
    std::string text() const;                     // human readable report
};

// Failure grouping key: first line, hex/decimal numbers replaced by '#',
// capped at 100 characters.
std::string normalise_failure(std::string_view message);

// Manifest: deterministic text, round-trippable.
struct ManifestEntry {
    std::string kind;     // "VS" | "PS" | "PAIR"
    std::string archive;  // first archive (sorted) containing the stage
    uint32_t index = 0;   // stage index in that archive
    std::string key;      // stage/pair key hex or "-"
    std::string status;   // ok | cached | failed | skipped_streamout | no_signature | conformance
    uint32_t sources = 1; // number of archives containing the stage
    bool operator==(const ManifestEntry&) const = default;
};
std::string write_manifest(const std::vector<ManifestEntry>& entries);
std::optional<std::vector<ManifestEntry>> parse_manifest(std::string_view text);

// Runs the scan. Never throws for content problems (they are reported).
Report run_scan(const Options& options, std::vector<ManifestEntry>* manifest = nullptr);

// Debug-env check shared with the CLI: names of set NWIIU_GPU_DEBUG_* vars.
std::vector<std::string> debug_env_set();

}  // namespace nwii::runtime::scan
