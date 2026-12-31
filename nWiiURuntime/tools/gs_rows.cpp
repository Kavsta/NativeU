// SPDX-License-Identifier: MPL-2.0
// macyoshi-gs4: nwiiu_gs_rows - GS rows (<list>.nwgs) derived offline from a title's model + shader files.
//
//   nwiiu_gs_rows --content DIR [--content DIR...] [--model-prefix P...]
//                 [--merge FILE.nwgs] [--out FILE.nwgs] [--check FILE.nwgs] [--no-build] [--list-groups]
//
//   --content       title content root(s): *.bfsha (shader archives, by file stem), *.bfres and *.gfa (models)
//   --model-prefix  only shading models whose name starts with P (default: every model that owns GS groups)
//   --skip-dir      directories of this name are not walked (e.g. a title's unused test content)
//   --merge         rows kept as they are (e.g. the shipped .nwgs); the output is the union
//   --check         every row of this file must be derived (exit 3 when one is not): the proof against
//                   rows the runtime journalled from real draws
//   --no-build      skip the kernel translation check (faster; rows the translator refuses are kept)
//   --list-groups   one line per GS group: archive, model, record, ES semantics, ring vertices
//   --verbose       one line per tried (group, layout): ROW <id> / SKIP <why>, with model, record, layout, prim
// Reads only; numbers-only output (no shader code), see gs_prep.h.
#include "runtime/gs_rows.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace nwii::runtime;

namespace {

bool read_file(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto size = in.tellg();
    if (size < 0) return false;
    out.resize(static_cast<size_t>(size));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), size);
    return static_cast<bool>(in);
}

int usage() {
    std::fprintf(stderr,
                 "usage: nwiiu_gs_rows --content DIR [--model-prefix P] [--skip-dir D] [--merge F] [--out F] [--check F] "
                 "[--no-build] [--list-groups] [--verbose]\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<fs::path> roots;
    std::vector<std::string> prefixes, skip_dirs;
    fs::path merge, out, check;
    bool build = true, list = false, verbose = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + a);
            return argv[++i];
        };
        try {
            if (a == "--content") roots.emplace_back(next());
            else if (a == "--model-prefix") prefixes.push_back(next());
            else if (a == "--skip-dir") skip_dirs.push_back(next());
            else if (a == "--merge") merge = next();
            else if (a == "--out") out = next();
            else if (a == "--check") check = next();
            else if (a == "--no-build") build = false;
            else if (a == "--list-groups") list = true;
            else if (a == "--verbose") verbose = true;
            else return usage();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
            return usage();
        }
    }
    if (roots.empty()) return usage();

    std::vector<fs::path> shader_files, model_files;
    for (const auto& root : roots) {
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            std::fprintf(stderr, "content root %s is not a directory\n", root.string().c_str());
            return 2;
        }
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_directory(ec) &&
                std::find(skip_dirs.begin(), skip_dirs.end(), it->path().filename().string()) != skip_dirs.end()) {
                it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file(ec)) continue;
            const auto ext = it->path().extension().string();
            if (ext == ".bfsha") shader_files.push_back(it->path());
            else if (ext == ".bfres" || ext == ".gfa") model_files.push_back(it->path());
        }
        if (ec) {
            std::fprintf(stderr, "walking %s: %s\n", root.string().c_str(), ec.message().c_str());
            return 2;
        }
    }
    std::sort(shader_files.begin(), shader_files.end());
    std::sort(model_files.begin(), model_files.end());

    gsrows::Report rep;
    std::vector<gsrows::Archive> archives;
    for (const auto& f : shader_files) {
        std::vector<uint8_t> bytes;
        if (!read_file(f, bytes)) continue;
        ++rep.files;
        gsrows::Archive a;
        a.name = f.stem().string();
        a.groups = gsprep::find_groups(bytes);
        std::string why;
        a.models = gsrows::shading_models(bytes, &why);
        if (!why.empty() && rep.errors.size() < 8) rep.errors.push_back(f.filename().string() + ": " + why);
        gsrows::assign_groups(a.models, a.groups);
        if (list) {
            for (const auto& m : a.models) {
                for (const size_t gi : m.groups) {
                    const auto& g = a.groups[gi];
                    std::printf("GROUP %s %s gs@%x ring_verts=%u es_semantics=", a.name.c_str(), m.name.c_str(),
                                g.record, gsrows::gs_ring_vertices(g.gs_program));
                    const auto sem = gsrows::es_semantics(g);
                    for (size_t i = 0; i < sem.size(); ++i) std::printf("%s%u", i ? "," : "", sem[i]);
                    std::printf("\n");
                }
            }
        }
        if (!a.groups.empty()) archives.push_back(std::move(a));
    }
    std::vector<gsrows::Shape> shapes;
    for (const auto& f : model_files) {
        std::vector<uint8_t> bytes;
        if (!read_file(f, bytes)) continue;
        ++rep.files;
        std::vector<std::vector<uint8_t>> members;
        try {
            members = gsrows::fres_members(bytes);
        } catch (const std::exception& e) {
            if (rep.errors.size() < 8) rep.errors.push_back(f.filename().string() + ": " + e.what());
        }
        for (const auto& fres : members) {
            ++rep.fres;
            std::string why;
            auto s = gsrows::fres_shapes(fres, &why);
            if (!why.empty() && rep.errors.size() < 8) rep.errors.push_back(f.filename().string() + ": " + why);
            for (auto& x : s) {
                if (list && std::any_of(archives.begin(), archives.end(), [&](const gsrows::Archive& ar) {
                        return ar.name == x.archive &&
                               std::any_of(ar.models.begin(), ar.models.end(), [&](const gsrows::ShadingModel& m) {
                                   return m.name == x.shading_model && !m.groups.empty();
                               });
                    }))
                    std::printf("SHAPE %s %s %s %s prim=%u attribs=%zu\n", f.filename().string().c_str(),
                                x.shape.c_str(), x.archive.c_str(), x.shading_model.c_str(), x.primitive,
                                x.attribs.size());
                shapes.push_back(std::move(x));
            }
        }
    }
    std::vector<std::string> log;
    auto rows = gsrows::derive_rows(archives, shapes, prefixes, rep, build, verbose ? &log : nullptr);
    for (const auto& l : log) std::printf("%s\n", l.c_str());
    std::printf("%s\n", rep.line().c_str());
    for (const auto& e : rep.errors) std::printf("  error: %s\n", e.c_str());

    int rc = 0;
    if (!check.empty()) {
        std::vector<gsprep::Row> want;
        const auto why = gsprep::read_rows(check, want);
        if (!why.empty() || want.empty()) {
            std::fprintf(stderr, "check file: %s\n", why.empty() ? "no rows" : why.c_str());
            return 2;
        }
        size_t hit = 0;
        for (const auto& w : want) {
            const bool ok = std::find(rows.begin(), rows.end(), w) != rows.end();
            hit += ok ? 1 : 0;
            std::printf("CHECK %s %s\n", w.id.hex().c_str(), ok ? "derived" : "MISSING");
        }
        std::printf("CHECK %zu/%zu derived\n", hit, want.size());
        if (hit != want.size()) rc = 3;
    }
    if (!merge.empty()) {
        std::vector<gsprep::Row> keep;
        std::error_code mec;
        if (!fs::is_regular_file(merge, mec)) {
            std::fprintf(stderr, "merge file %s does not exist\n", merge.string().c_str());
            return 2;
        }
        const auto why = gsprep::read_rows(merge, keep);
        if (!why.empty()) {
            std::fprintf(stderr, "merge file: %s\n", why.c_str());
            return 2;
        }
        rows.insert(rows.end(), keep.begin(), keep.end());
    }
    if (!out.empty()) {
        std::vector<gsprep::Row> sorted;
        (void)gsprep::parse_rows(gsprep::serialize_rows(rows), sorted);
        if (!gsprep::write_rows(out, sorted)) {
            std::fprintf(stderr, "cannot write %s\n", out.string().c_str());
            return 2;
        }
        std::printf("wrote %s rows=%zu\n", out.string().c_str(), sorted.size());
    }
    return rc;
}
