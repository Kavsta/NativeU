// SPDX-License-Identifier: MPL-2.0
// macyoshi-gs2 NWIIU_GS_EMU: the GS emulation's shaders prepared behind the start card (0 live compiles).
//
// A GS draw (gx2_gs_emu.h, wiiu_renderer.h gs_draw) needs two things no ordinary list record could name:
//   1. the pass-through VS (our own Latte microcode made from the copy shader, gsemu::make_passthrough). Its
//      pipeline records are journalled and listed like any other pair, but the first-launch scan only knows the
//      game's stages, so those records stayed unresolved_vs and compiled live after the card;
//   2. the expand kernel (translate_gs_expand: the game's ES + GS as one compute kernel) and its compute pipeline.
// Both are rebuilt here from the player's own files, the same way the scan rebuilds every other stage:
//   - NW4F shader archives (*.bfsha) keep a GS program as four stage records with flag byte 2 (parse_bfsha only
//     takes flags 0/1): the ES (tag 2, writes SQ_PGM_START_ES), the GS (tag 4) and the copy shader (tag 3) sharing
//     one display list (SQ_PGM_START_GS + the VS block), and the PS (tag 5). find_groups() reads them through the
//     same PM4 synthesis the runtime's display-list path uses (pm4::synth_es / synth_geometry / synth_pixel), so
//     both sides derive identical bytes, registers and keys.
//   - every group's pass-through VS becomes a vertex stage in st/ + the stage index (by its stamp-free vs_id), its
//     PS joins the first-launch PS catalog: a listed pass-through pair now resolves like any other record.
//   - the kernel depends on the draw's fetch layout (es_inputs) and input primitive, which no file holds. A GS row
//     names them by numbers only (program_id + prim_verts + the ES input layout, like a .nwsg signature):
//     <list>.nwgs ships with the title config, <cache>/gs/rows.nwgs is the runtime's journal. For each row whose
//     id matches a group, the kernel's SPIR-V is built and stored in the local cache (<cache>/gs/<key>.nwgk);
//     the card then creates its compute pipeline (no SPIR-V is ever shipped, see the no-shipped-shaders rule).
// Word off (NWIIU_GS_EMU unset/0): nothing here runs and the scan marker is unchanged.
#pragma once

#include "runtime/gx2_gs_emu.h"
#include "runtime/latte_shader.h"
#include "runtime/pipeline_list.h"
#include "runtime/pm4_shader.h"
#include "runtime/shader_cache.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::scan {
struct Options;
}

namespace nwii::runtime::gsprep {

// ---- one GS program as the runtime builds it (shared by gs_draw and the prepare step)
struct Built {
    std::string error;  // non-empty = refused (why)
    gsemu::Info info;
    std::vector<gsemu::CopyParam> params;
    LatteGsKernel kernel;
    gsemu::Passthrough pass;
};
// Everything gs_draw builds for (GS object, its programs, the ES, its inputs, input primitive size), in the same
// order and with the same refusals. with_spirv = false leaves kernel.spirv empty (the caller has it cached).
Built build(const gsemu::Object& obj, std::span<const uint8_t> gs_bytes, std::span<const uint8_t> copy_bytes,
            std::span<const uint8_t> es_vs, std::span<const uint32_t> es_regs,
            std::span<const LatteVertexInput> es_inputs, uint32_t prim_verts, bool with_spirv);
// The pass-through VS alone (copy shader + GS registers), nullopt (why) when the copy shader is not the simple form.
std::optional<gsemu::Passthrough> passthrough(const gsemu::Object& obj, std::span<const uint8_t> copy_bytes,
                                              std::string* why);

// Stamp-free id of a GS program: the GS + copy programs, the 19 GS registers, the GSVS ring item size, the ES
// program + its 52 register words, the ES input layout and the input primitive size. Everything the kernel and the
// pass-through depend on, nothing address- or fetch-shader-byte dependent (two fetch shaders with one layout give
// the same kernel).
shcache::ShaderKey program_id(std::span<const uint8_t> gs_bytes, std::span<const uint8_t> copy_bytes,
                              const gsemu::Object& obj, std::span<const uint8_t> es_vs,
                              std::span<const uint32_t> es_regs, std::span<const LatteVertexInput> es_inputs,
                              uint32_t prim_verts);
// The kernel's cache key (program id + translator stamp) and the compute pipeline key it runs under
// (never a stream-out kernel key: the "gsEMU" tag).
shcache::ShaderKey kernel_key(const shcache::ShaderKey& id, std::string_view stamp);
uint64_t pipeline_key(const shcache::ShaderKey& id);

// ---- GS rows (numbers only: id, input primitive size, ES input layout)
struct Row {
    shcache::ShaderKey id;
    uint32_t prim_verts{};
    std::vector<LatteVertexInput> es_inputs;
    bool operator==(const Row&) const = default;
};
// Text: "# nwgs 1" then one line per row:
//   G <id 32 hex> <prim_verts> <n> then n inputs "semantic,buffer,offset,format,num,signed,sel0,sel1,sel2,sel3,endian"
std::string serialize_rows(std::vector<Row> rows);  // sorted, deduplicated
std::string parse_rows(std::string_view text, std::vector<Row>& out);  // "" = ok (rows appended)
std::string read_rows(const std::filesystem::path& file, std::vector<Row>& out);  // missing file = "" (none)
bool write_rows(const std::filesystem::path& file, const std::vector<Row>& rows);
// <list stem>.nwgs next to a pipeline list; <cache>/gs/rows.nwgs.
std::filesystem::path rows_path(const std::filesystem::path& list);
std::filesystem::path journal_path(const std::filesystem::path& cache_dir);
// Adds a row to the journal (no-op when present). False on a write failure.
bool journal_row(const std::filesystem::path& cache_dir, const Row& row);
// The rows a launch prepares: the list's sidecar, then the journal (deduplicated).
std::vector<Row> launch_rows(const std::filesystem::path& list, const std::filesystem::path& cache_dir);

// ---- kernel SPIR-V in the local cache (<cache>/gs/<kernel key>.nwgk; checksummed)
std::filesystem::path kernel_path(const std::filesystem::path& cache_dir, const shcache::ShaderKey& key);
bool store_kernel(const std::filesystem::path& cache_dir, const shcache::ShaderKey& key,
                  std::span<const uint32_t> spirv);
std::optional<std::vector<uint32_t>> load_kernel(const std::filesystem::path& cache_dir, const shcache::ShaderKey& key);

// ---- GS programs in an NW4F shader archive
struct Group {
    uint32_t record{};                  // file offset of the GS record (diagnostics)
    pm4::ShaderObject es;               // synth_es words (52 register words lead), size word = program bytes
    std::vector<uint8_t> es_program;
    gsemu::Object gs;                   // registers + ring item size as read_object() reads the synthesised object
    std::vector<uint8_t> gs_program, copy_program;
    std::optional<pm4::ShaderObject> ps;  // synth_pixel of the group's PS record (absent: none / not decodable)
    std::vector<uint8_t> ps_program;
};
// Never throws; damage skips the group (counted in `skipped`).
std::vector<Group> find_groups(std::span<const uint8_t> bfsha, size_t* skipped = nullptr);
// A synthesised program's bytes as the runtime reads them: the record's bytes + the file bytes after them, cut to
// the register size, then extended to what the control flow references (the PM4 path's latte_program_extent rule).
std::vector<uint8_t> program_bytes(std::span<const uint8_t> record_and_tail, uint32_t reg_size, bool extend);

// ---- the prepare step (first-launch scan, word on)
struct Report {
    size_t files = 0, groups = 0, groups_skipped = 0;
    size_t pass_stages = 0, pass_cached = 0, pass_failed = 0, index_entries = 0;
    size_t ps_added = 0;
    size_t rows = 0, rows_matched = 0, kernels_built = 0, kernels_cached = 0, kernels_failed = 0;
    std::vector<std::string> errors;  // first few, "<where>: <why>"
    std::string line() const;         // GS-PREP ... (one log line)
};
struct Input {
    std::vector<Group> groups;
    std::vector<Row> rows;
    shcache::ShaderDiskCache* disk = nullptr;
    std::string stamp;
    shcache::StageTranslators stages;
    plist::PsCatalog* catalog = nullptr;  // PS of every group (nullptr = none)
    bool write_index = true;              // <cache>/st_index.nwsi gets the pass-through V lines
    bool with_kernels = true;             // test hook: false = no shaderc
};
Report prepare(const Input& in);
// Every GS group of the profile's raw *.bfsha files (title tree or .wua archive): what prepare() reads.
std::vector<Group> collect_groups(const scan::Options& opt, Report& rep);

}  // namespace nwii::runtime::gsprep
