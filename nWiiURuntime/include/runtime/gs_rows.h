// SPDX-License-Identifier: MPL-2.0
// macyoshi-gs4: GS rows (gs_prep.h, <list>.nwgs) derived OFFLINE from a title's model and shader files.
//
// A GS row names one expand kernel by numbers only: program id + input primitive size + the ES input layout
// (the fetch shader's inputs as latte_vertex_inputs reads them). gs_draw journals a row the first time a GS program
// draws; a level whose GS objects never drew in a harvest has none, so its kernel compiled live once. This
// module builds the same rows from the files the title ships:
//   - NW4F model resources (*.bfres, also inside Good-Feel *.gfa archives): every shape's vertex attributes (FVTX:
//     name, buffer, offset, GX2AttribFormat, in file order), its material's shader assign (archive, shading model,
//     shader-attribute -> vertex-attribute names) and its mesh primitive;
//   - NW4F shader archives (*.bfsha): the attribute tables (name -> location = the fetch SEMANTIC_ID) and the GS
//     groups (gs_prep find_groups).
// Two layouts per shape (both proven against fetch shaders the title builds, see docs):
//   direct    = the shape's own vertex buffer as NW4F binds it: one GX2AttribStream per assigned attribute in
//               FVTX order (location from the shader's table, the FVTX buffer / offset / format, the format's
//               default component selection and endian swap);
//   converted = the same attributes expanded to 32-bit floats, packed in FVTX order into buffer 0 (2-component
//               formats -> float2, every other -> float4): the layout the title's curve-to-polygon (NurbsToPoly)
//               path draws its generated vertices with.
// Each layout is turned into the fetch program GX2InitFetchShaderEx builds (fetch_program) and read back through
// latte_vertex_inputs with the group's ES registers, so a row's id is exactly what gs_draw computes. The input
// primitive comes from the GS program itself (latte_gs_ring_vertices), else from the mesh's primitive.
// Generic code: no title data lives here; titles pass their model-name prefixes on the tool's command line.
#pragma once

#include "runtime/gs_prep.h"
#include "runtime/latte_shader.h"

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace nwii::runtime::gsrows {

// ---- GX2InitFetchShaderEx (NoTessellation, per-vertex streams) as the runtime's HLE builds it
struct Stream {
    uint32_t location{};  // SEMANTIC_ID
    uint32_t buffer{};
    uint32_t offset{};
    uint32_t format{};    // GX2AttribFormat
    uint32_t mask{};      // GX2 component selection (dst_sel X<<24 | Y<<16 | Z<<8 | W)
    uint32_t endian{3};   // GX2EndianSwapMode (3 = the format's default)
    bool operator==(const Stream&) const = default;
};
// Components a GX2AttribFormat carries (0 = not a GX2 attribute format).
uint32_t format_components(uint32_t format);
// GX2's default selection for a format: X001 / XY01 / XYZ1 / XYZW (0 = bad format).
uint32_t default_mask(uint32_t format);
// The fetch program bytes (little-endian Latte words); throws std::invalid_argument on a bad format or > 0xFFFF offset.
std::vector<uint8_t> fetch_program(std::span<const Stream> streams);

// ---- NW4F model resources
struct VertexAttrib {
    std::string name;
    uint32_t buffer{}, offset{}, format{};
};
struct Shape {
    std::string model, shape;              // diagnostics
    std::string archive, shading_model;    // the material's shader assign
    std::vector<std::pair<std::string, std::string>> assign;  // shader attribute -> vertex attribute
    std::vector<VertexAttrib> attribs;     // FVTX order
    uint32_t primitive{};                  // GX2PrimitiveMode of the first mesh (0 = none)
};
// Every shape of every model in an FRES (Wii U v3/v4 layout). Never throws: damage stops the walk (why set).
std::vector<Shape> fres_shapes(std::span<const uint8_t> fres, std::string* why = nullptr);
// FRES members of a Good-Feel archive, or the file itself when it is an FRES.
std::vector<std::vector<uint8_t>> fres_members(std::span<const uint8_t> file);

// ---- NW4F shader archive attribute tables
// name -> location over every attribute table of a bfsha (tables are index groups whose 4-byte entries are
// {index = entry ordinal, type, count, signed location}). A name with two locations is dropped (conflicts counted).
std::map<std::string, int32_t> attrib_locations(std::span<const uint8_t> bfsha, size_t* conflicts = nullptr);

// ---- layouts and rows
// Shader attribute names the shape feeds, in FVTX order, with their locations (unassigned / unknown skipped).
struct Bound {
    VertexAttrib attrib;
    uint32_t location{};
};
std::vector<Bound> bind(const Shape& shape, const std::map<std::string, int32_t>& locations);
std::vector<Stream> direct_layout(std::span<const Bound> bound);
std::vector<Stream> converted_layout(std::span<const Bound> bound);

// ES semantics a group consumes (its 52-word ES registers: count at 16, ids from 17).
std::vector<uint32_t> es_semantics(const gsprep::Group& g);
struct Derived {
    gsprep::Row row;
    std::string error;  // non-empty = the build refused it (no row)
};
// The row for (group, layout, input primitive size): nullopt-like empty error + row, or error set.
// `check_build`: run gsprep::build (no SPIR-V) so only rows the kernel translator accepts are kept.
Derived derive(const gsprep::Group& g, std::span<const Stream> layout, uint32_t prim_verts, bool check_build = true);

struct Report {
    size_t files = 0, fres = 0, shapes = 0, gs_shapes = 0, layouts = 0, pairs = 0, uncovered = 0, refused = 0;
    size_t rows = 0, prim_from_gs = 0, prim_from_mesh = 0, loc_conflicts = 0;
    std::vector<std::string> errors;  // first few
    std::string line() const;
};
struct Archive {
    std::string name;                  // file stem (the material's shader archive name)
    std::vector<gsprep::Group> groups;
    std::map<std::string, int32_t> locations;
};
// All rows for the shapes whose shading model starts with one of `model_prefixes` (empty = every shape), against
// the groups of the archive their material names. Deduplicated, sorted (serialize_rows order).
std::vector<gsprep::Row> derive_rows(const std::vector<Archive>& archives, const std::vector<Shape>& shapes,
                                     const std::vector<std::string>& model_prefixes, Report& rep,
                                     bool check_build = true);

}  // namespace nwii::runtime::gsrows
