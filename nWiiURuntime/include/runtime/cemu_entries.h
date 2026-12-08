#pragma once

// zshaders: entries of a Cemu transferable shader cache + Vulkan pipeline cache, as exported by
// tools/cemu_cache.py (`.nwce`, LOCAL data: it holds the game's programs and must never be committed).
//
// A Cemu shader entry carries the programs one draw built a shader from (vertex: fetch + vertex
// program, pixel: pixel program) and the GPU register file of that draw; a pipeline entry carries the
// three shader hashes and the register file of the draw that built the pipeline. This module reads
// the export and derives what our first-launch scan can use without the game running: the stamp-free
// program ids and the vertex fetch layouts (`.nwsg` signature records: vertex program id + the fetch
// inputs that survive the semantic table).
//
// Limits (why this is not a pipeline-list source by itself): GX2SetVertexShader writes only the
// first vsOutIdTableSize SPI_VS_OUT_ID and semanticTableSize SQ_VTX_SEMANTIC registers, so a register
// file cannot rebuild the GX2VertexShader words the runtime hashes (the tails are stale); the
// fetch program is whatever Cemu's GX2InitFetchShaderEx emitted, not ours. Records need the struct
// words from the player's dump (the scan) and our own fetch program.

#include "runtime/latte_shader.h"
#include "runtime/pipeline_list.h"
#include "runtime/shader_cache.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace nwii::runtime::cemu {

enum class Kind : uint8_t { vertex = 0, geometry = 1, pixel = 2, pipeline = 3 };
enum class Role : uint8_t { fetch = 0, vertex = 1, geometry_copy = 2, geometry = 3, pixel = 4 };

struct Link {
    uint64_t base = 0, aux = 0;
    bool operator<(const Link& o) const { return base != o.base ? base < o.base : aux < o.aux; }
    bool operator==(const Link&) const = default;
};

struct Entry {
    Kind kind = Kind::vertex;
    uint64_t base = 0, aux = 0;
    std::optional<Link> links[3];             // pipeline: vertex, geometry, pixel shader
    std::map<uint32_t, uint32_t> regs;        // GPU register address -> value (Cemu's ranges)
    std::vector<std::pair<Role, std::vector<uint8_t>>> programs;
    uint8_t flag = 0;                          // vertex / pixel: uses a geometry shader
    uint16_t ring = 0;                         // geometry: vs ring parameter count

    const std::vector<uint8_t>* program(Role r) const;
    uint32_t reg(uint32_t address) const {
        const auto f = regs.find(address);
        return f == regs.end() ? 0 : f->second;
    }
};

// "" = ok, else why the bytes are not a readable export (out untouched).
std::string parse_entries(std::span<const uint8_t> bytes, std::vector<Entry>& out);
std::string read_entries(const std::filesystem::path& file, std::vector<Entry>& out);
std::vector<uint8_t> serialize_entries(const std::vector<Entry>& entries);  // tests

// The 52 GX2VertexShader register words as pm4::synth_vertex builds them from the context
// registers (SQ_PGM_START_VS, ...). With `semantic_count` the semantic table is cut to that size
// (Cemu leaves stale SQ_VTX_SEMANTIC registers behind the shader's own table); nullopt when the
// register file has no vertex program address.
std::optional<std::vector<uint32_t>> vertex_words(const Entry& e,
                                                  std::optional<uint32_t> semantic_count = std::nullopt);

// Vertex fetch inputs of a vertex entry (fetch program parsed, inputs filtered by the semantic
// table of `vs_words`). nullopt when the entry has no fetch program or it does not parse.
std::optional<std::vector<LatteVertexInput>> vertex_inputs(const Entry& e, std::span<const uint32_t> vs_words);

struct SigStats {
    size_t vertex_entries = 0, signatures = 0, no_fetch = 0, fetch_failed = 0;
};
// One signature record per vertex entry: program_id(vertex program) + its fetch inputs filtered by
// the register file's semantic table (all 32 registers: see the limits above). Deduplicated and sorted
// by plist::canonical_signatures.
std::vector<plist::SigRecord> signatures(const std::vector<Entry>& entries, SigStats* stats = nullptr);

// zshaders2: the program ids (shcache::program_id) of the export's vertex / pixel programs that are not in
// `have_vs` / `have_ps`, sorted and unique: what the Cemu run saw that no harvest has (ids only, so the
// areas to play next can be named without game data).
struct Missing {
    std::vector<shcache::ShaderKey> vs, ps;
};
Missing missing_programs(const std::vector<Entry>& entries, const std::set<shcache::ShaderKey>& have_vs,
                         const std::set<shcache::ShaderKey>& have_ps);

}  // namespace nwii::runtime::cemu
