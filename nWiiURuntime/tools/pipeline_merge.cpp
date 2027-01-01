// pmprep: merge pipeline journals into one deduplicated pipeline list, export
// vertex signatures, inspect a list, and count how many SHADER-LIVE log lines a
// list would have covered. Keys and pipeline state only: no shader binary is
// read into or written to any output (signature files carry fetch layouts and a
// program hash, never programs).
//
//   nwiiu_pipeline_merge merge --out LIST [--gates raster,formats|all|none]
//                              [--add LIST]... [--keep-unresolved] CACHE_DIR_OR_JOURNAL...
//   nwiiu_pipeline_merge sigs  --out FILE.nwsg CACHE_DIR...
//   nwiiu_pipeline_merge info  LIST
//   nwiiu_pipeline_merge coverage LIST LOG...
//   nwiiu_pipeline_merge translate-only --list LIST [--out FILE.nwtr] [--add FILE.nwtr]... [--index INDEX] [-v] CACHE_DIR...
//       translations of CACHE_DIR's src/ blobs no LIST record builds a pipeline for (by vs_id + ps_full), plus the
//       --add files' records LIST still lacks: the sidecar the prewarm translates too (ids, keys; no programs).
//   nwiiu_pipeline_merge tiers --list LIST --out FILE.nwpr [--keep FILE.nwpr] [--hash-tags] TAG=CACHE_DIR...
//       prewarm priority tiers (NWIIU_SHADER_PREWARM_PRIORITY): per TAG the list records that CACHE_DIR's
//       journals used (identities only; --hash-tags stores plist::room_tag(TAG), what the `auto` spec looks up,
//       so the shipped file holds no room names); --keep carries the tags of an earlier file over (ids the list lacks dropped).
//   nwiiu_pipeline_merge check --list LIST --index st_index.nwsi [--variants F.nwvr] [--drop-unresolved] [--dry-run]
//       harvest check: every list record's vs_id must be in the stage index of the scan a player's first launch
//       runs; a register variant the scan did not rebuild is dropped with the records that need it (printed).
//   nwiiu_pipeline_merge cemu-sigs --out FILE.nwsg [--add FILE.nwsg]... ENTRIES.nwce...
//       zshaders: vertex signatures (program id + fetch layout) from a Cemu cache export (tools/cemu_cache.py), for
//       the first-launch scan's vertex stages. The export holds programs (local data); the .nwsg holds none.
//   nwiiu_pipeline_merge cemu-compare ENTRIES.nwce CACHE_DIR...
//       zshaders: what a Cemu cache knows vs our own harvest: programs, pipeline program pairs, vertex signatures,
//       fetch program bytes and the vertex register words the register file gives (counts and ids only).
//
// A CACHE_DIR contributes pipelines.nwj + pipelines2.nwj (ids filled from its
// src/ blobs when present); a *.nwj file argument is read as one journal (ids
// stay empty unless the file sits in a cache dir that has the src/ blob).
#include "runtime/cemu_entries.h"
#include "runtime/env_profile.h"
#include "runtime/pipeline_list.h"
#include "runtime/latte_shader.h"
#include "runtime/shader_cache.h"

#include <cstdio>
#include <cstdlib>
#include <array>
#include <map>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>

using namespace nwii::runtime;

namespace {
int usage() {
    std::fprintf(stderr,
                 "usage: nwiiu_pipeline_merge merge --out LIST [--gates G] [--add LIST]... [--keep-unresolved] SRC...\n"
                 "       nwiiu_pipeline_merge sigs --out FILE CACHE_DIR...\n"
                 "       nwiiu_pipeline_merge tiers --list LIST --out FILE.nwpr [--keep FILE.nwpr] [--hash-tags] TAG=CACHE_DIR...\n"
                 "       nwiiu_pipeline_merge tiers-use --list LIST --out FILE.nwpr [--keep FILE.nwpr] [--max N] [--hash-tags] TAG=USE_LOG...\n"
                 "       nwiiu_pipeline_merge translate-only --list LIST [--gates G] [--out FILE.nwtr] [--add FILE.nwtr]... [--index INDEX] [-v] CACHE_DIR...\n"
                 "       nwiiu_pipeline_merge stage-probe --target CACHE_DIR (--tr FILE.nwtr | --key HEX...) [-v] SRC_CACHE_DIR...\n"
                 "       nwiiu_pipeline_merge info LIST\n"
                 "       nwiiu_pipeline_merge coverage LIST LOG...\n"
                 "       nwiiu_pipeline_merge vsdiag LIST INDEX_FILE SIGS_FILE SRC_CACHE_DIR\n"
                 "       nwiiu_pipeline_merge check --list LIST --index INDEX_FILE [--variants F.nwvr] [--drop-unresolved] [--dry-run]\n"
                 "       nwiiu_pipeline_merge cemu-sigs --out FILE.nwsg [--add FILE.nwsg]... ENTRIES.nwce...\n"
                 "       nwiiu_pipeline_merge cemu-compare ENTRIES.nwce CACHE_DIR...\n");
    return 3;
}

// zshaders: vertex signatures from a Cemu cache export.
int cemu_sigs(int argc, char** argv) {
    std::filesystem::path out;
    std::vector<std::filesystem::path> inputs, lists;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--add" && i + 1 < argc) lists.push_back(argv[++i]);
        else inputs.push_back(a);
    }
    if (out.empty() || inputs.empty()) return usage();
    std::vector<plist::SigRecord> all;
    for (const auto& in : inputs) {
        std::vector<cemu::Entry> entries;
        if (const auto why = cemu::read_entries(in, entries); !why.empty()) {
            std::fprintf(stderr, "%s: %s\n", in.c_str(), why.c_str());
            return 1;
        }
        cemu::SigStats st;
        auto s = cemu::signatures(entries, &st);
        std::printf("%s: vertex entries=%zu signatures=%zu no_fetch=%zu fetch_unparsed=%zu\n", in.c_str(),
                    st.vertex_entries, st.signatures, st.no_fetch, st.fetch_failed);
        all.insert(all.end(), s.begin(), s.end());
    }
    for (const auto& l : lists) {
        std::vector<plist::SigRecord> s;
        if (const auto why = plist::read_signatures(l, s); !why.empty()) {
            std::fprintf(stderr, "%s: %s\n", l.c_str(), why.c_str());
            return 1;
        }
        all.insert(all.end(), s.begin(), s.end());
    }
    const auto uniq = plist::canonical_signatures(std::move(all));
    if (!plist::write_signatures(out, uniq)) { std::fprintf(stderr, "write failed\n"); return 1; }
    std::printf("signatures=%zu -> %s\n", uniq.size(), out.c_str());
    return 0;
}

// zshaders: a Cemu cache export against our own harvest of the same title (src/ blobs + journals).
int cemu_compare(int argc, char** argv) {
    std::vector<cemu::Entry> entries;
    if (const auto why = cemu::read_entries(argv[2], entries); !why.empty()) {
        std::fprintf(stderr, "%s: %s\n", argv[2], why.c_str());
        return 1;
    }
    using Key = shcache::ShaderKey;
    std::map<cemu::Link, const cemu::Entry*> by_link[3];
    std::set<Key> c_vs, c_ps;
    for (const auto& e : entries) {
        const int slot = e.kind == cemu::Kind::vertex ? 0 : e.kind == cemu::Kind::geometry ? 1 : e.kind == cemu::Kind::pixel ? 2 : -1;
        if (slot < 0) continue;
        by_link[slot][cemu::Link{e.base, e.aux}] = &e;
        if (const auto* p = e.program(cemu::Role::vertex)) c_vs.insert(shcache::program_id(*p));
        if (const auto* p = e.program(cemu::Role::pixel)) c_ps.insert(shcache::program_id(*p));
    }
    std::set<std::pair<Key, Key>> c_pairs;
    size_t c_pipes = 0, c_unlinked = 0;
    for (const auto& e : entries) {
        if (e.kind != cemu::Kind::pipeline) continue;
        ++c_pipes;
        const cemu::Entry* vs = e.links[0] ? by_link[0].count(*e.links[0]) ? by_link[0][*e.links[0]] : nullptr : nullptr;
        const cemu::Entry* ps = e.links[2] ? by_link[2].count(*e.links[2]) ? by_link[2][*e.links[2]] : nullptr : nullptr;
        if (vs == nullptr || ps == nullptr || !vs->program(cemu::Role::vertex) || !ps->program(cemu::Role::pixel)) {
            ++c_unlinked;
            continue;
        }
        c_pairs.insert({shcache::program_id(*vs->program(cemu::Role::vertex)),
                        shcache::program_id(*ps->program(cemu::Role::pixel))});
    }
    // ours: every src blob of every cache dir
    std::set<Key> o_vs, o_ps;
    std::set<std::pair<Key, Key>> o_pairs;
    using SigKey = std::vector<std::array<uint32_t, 6>>;  // (semantic, components, dst_sel) per input
    const auto sig_key = [](const std::vector<shcache::VertexSigEntry>& sig) {
        SigKey k;
        for (const auto& e : sig) k.push_back({e.semantic, e.components, e.dst_sel[0], e.dst_sel[1], e.dst_sel[2], e.dst_sel[3]});
        return k;
    };
    std::map<Key, std::set<SigKey>> o_sigs;
    std::map<Key, std::vector<shcache::ShaderSource>> o_vs_src;
    size_t blobs = 0;
    for (int i = 3; i < argc; ++i) {
        const std::filesystem::path dir = argv[i];
        shcache::ShaderDiskCache disk(dir);
        std::error_code ec;
        for (std::filesystem::directory_iterator it(dir / "src", ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().extension() != ".nwsrc") continue;
            Key key;
            const std::string stem = it->path().stem().string();
            if (stem.size() != 32) continue;
            key.hi = std::stoull(stem.substr(0, 16), nullptr, 16);
            key.lo = std::stoull(stem.substr(16), nullptr, 16);
            shcache::ShaderSource src;
            if (!disk.load_source(key, src)) continue;
            ++blobs;
            const Key v = shcache::program_id(src.vs_program), p = shcache::program_id(src.ps_program);
            o_vs.insert(v);
            o_ps.insert(p);
            o_pairs.insert({v, p});
            try {
                o_sigs[v].insert(sig_key(shcache::vertex_signature(latte_vertex_inputs(src.fetch_program, src.vs_regs))));
            } catch (const std::exception&) {
            }
            if (o_vs_src[v].size() < 4) o_vs_src[v].push_back(std::move(src));
        }
    }
    const auto both = [](const auto& a, const auto& b) {
        size_t n = 0;
        for (const auto& x : a) n += b.count(x);
        return n;
    };
    std::printf("cemu: vertex programs=%zu pixel programs=%zu pipelines=%zu (unlinked %zu) program pairs=%zu\n",
                c_vs.size(), c_ps.size(), c_pipes, c_unlinked, c_pairs.size());
    std::printf("ours: src blobs=%zu vertex programs=%zu pixel programs=%zu program pairs=%zu\n", blobs, o_vs.size(),
                o_ps.size(), o_pairs.size());
    std::printf("common: vertex programs=%zu pixel programs=%zu program pairs=%zu | cemu-only: vs=%zu ps=%zu pairs=%zu "
                "| ours-only: vs=%zu ps=%zu pairs=%zu\n",
                both(c_vs, o_vs), both(c_ps, o_ps), both(c_pairs, o_pairs), c_vs.size() - both(c_vs, o_vs),
                c_ps.size() - both(c_ps, o_ps), c_pairs.size() - both(c_pairs, o_pairs), o_vs.size() - both(o_vs, c_vs),
                o_ps.size() - both(o_ps, c_ps), o_pairs.size() - both(o_pairs, c_pairs));
    // zshaders2: name what the Cemu run saw that no harvest has (ids only: the areas to play next)
    const auto missing = cemu::missing_programs(entries, o_vs, o_ps);
    for (const auto& k : missing.vs) std::printf("cemu-only vs %s\n", k.hex().c_str());
    for (const auto& k : missing.ps) std::printf("cemu-only ps %s\n", k.hex().c_str());
    // per common vertex entry: signature with the full / our-count semantic table, fetch bytes, register words
    size_t checked = 0, sig_full = 0, sig_counted = 0, fetch_same = 0, words_same = 0;
    std::map<size_t, size_t> word_diff;  // index of a differing vertex register word -> entries
    for (const auto& e : entries) {
        if (e.kind != cemu::Kind::vertex || !e.program(cemu::Role::vertex)) continue;
        const Key v = shcache::program_id(*e.program(cemu::Role::vertex));
        const auto found = o_vs_src.find(v);
        if (found == o_vs_src.end()) continue;
        ++checked;
        const auto& ours = found->second.front();
        const uint32_t count = ours.vs_regs.size() > 16 ? ours.vs_regs[16] : 32;
        if (const auto w = cemu::vertex_words(e)) {
            if (const auto in = cemu::vertex_inputs(e, *w); in && o_sigs[v].count(sig_key(shcache::vertex_signature(*in)))) ++sig_full;
        }
        if (const auto w = cemu::vertex_words(e, count)) {
            if (const auto in = cemu::vertex_inputs(e, *w); in && o_sigs[v].count(sig_key(shcache::vertex_signature(*in)))) ++sig_counted;
            bool any_same = false;
            for (const auto& src : found->second) {
                any_same |= src.vs_regs == *w;
                if (src.fetch_program == *e.program(cemu::Role::fetch)) {
                    ++fetch_same;
                    break;
                }
            }
            words_same += any_same;
            if (!any_same) {
                for (size_t k = 0; k < w->size() && k < ours.vs_regs.size(); ++k)
                    if ((*w)[k] != ours.vs_regs[k]) ++word_diff[k];
            }
        }
    }
    std::printf("vertex entries with a program we harvested=%zu: signature matches ours (full table)=%zu (our table size)=%zu "
                "fetch bytes equal=%zu register words equal=%zu\n",
                checked, sig_full, sig_counted, fetch_same, words_same);
    for (const auto& [k, n] : word_diff) std::printf("  vertex word %zu differs in %zu entries\n", k, n);
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    // csshaderlist H: the stage ids (vs_id, ps_full) depend on the title's
    // gates (NWIIU_SPI_MAP, NWIIU_CUBE, NWIIU_SHADER_MASK). Apply the title
    // profile exactly as the game does, so harvested ids match the runtime's.
    nwii::runtime::envprofile::apply(
        std::getenv("NWIIU_PROFILE"), [](const char* k) { return std::getenv(k); },
        [](const char* k, const char* v) { setenv(k, v, 0); });
    const std::string cmd = argv[1];
    if (cmd == "merge" || cmd == "sigs") {
        // a named profile that loads nothing (no title config, no section, unreadable) would leave the gates
        // off and every id wrong without a word (Pushmo World shipped such a list once): refuse
        const char* profile = std::getenv("NWIIU_PROFILE");
        const auto source = nwii::runtime::envprofile::describe(profile);
        if (profile != nullptr && *profile != '\0' && (source.rfind("none", 0) == 0 || source.rfind("error", 0) == 0)) {
            std::fprintf(stderr, "NWIIU_PROFILE=%s: %s\n", profile, source.c_str());
            return 1;
        }
        std::filesystem::path out;
        plist::Gates gates{true, true};
        std::vector<std::filesystem::path> inputs, lists;
        bool keep_unresolved = false;
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--out" && i + 1 < argc) out = argv[++i];
            else if (a == "--keep-unresolved") keep_unresolved = true;
            else if (a == "--gates" && i + 1 < argc) {
                const auto g = plist::parse_gates(argv[++i]);
                if (!g) { std::fprintf(stderr, "bad --gates\n"); return 3; }
                gates = *g;
            } else if (a == "--add" && i + 1 < argc) lists.push_back(argv[++i]);
            else inputs.push_back(a);
        }
        if (out.empty()) return usage();
        // an input that is not there is a typo or a missing harvest dir: refuse, the output would be
        // written without it and look complete
        for (const auto& in : inputs) {
            std::error_code ec;
            if (!std::filesystem::exists(in, ec)) {
                std::fprintf(stderr, "%s: no such cache dir or journal\n", in.c_str());
                return 1;
            }
        }
        if (cmd == "sigs") {
            std::vector<plist::SigRecord> all;
            for (const auto& d : inputs) {
                auto s = plist::signatures_from_cache(d);
                all.insert(all.end(), s.begin(), s.end());
            }
            std::vector<plist::SigRecord> prior;
            for (const auto& l : lists) {
                std::vector<plist::SigRecord> s;
                const auto why = plist::read_signatures(l, s);
                if (!why.empty()) { std::fprintf(stderr, "%s: %s\n", l.c_str(), why.c_str()); return 1; }
                all.insert(all.end(), s.begin(), s.end());
            }
            // dedupe by (program, signature), sorted: input order does not change the bytes
            const auto uniq = plist::canonical_signatures(std::move(all));
            if (!plist::write_signatures(out, uniq)) { std::fprintf(stderr, "write failed\n"); return 1; }
            std::printf("signatures=%zu -> %s\n", uniq.size(), out.c_str());
            return 0;
        }
        std::vector<std::vector<shcache::PipelineRecord>> sources, from_lists;
        for (const auto& l : lists) {
            std::vector<shcache::PipelineRecord> recs;
            const auto why = plist::read_list(l, recs);
            // the harvest passes the current list as --add and replaces it with the output: skipping an
            // unreadable one (old version, damaged) would silently drop every record it carried
            if (!why.empty()) { std::fprintf(stderr, "%s: %s\n", l.c_str(), why.c_str()); return 1; }
            from_lists.push_back(std::move(recs));
        }
        std::printf("ids under profile=%s cube=%d shader_mask=%d spi_map=%d\n",
                    std::getenv("NWIIU_PROFILE") ? std::getenv("NWIIU_PROFILE") : "(none)",
                    latte_cube_enabled() ? 1 : 0, latte_shader_mask_enabled() ? 1 : 0,
                    latte_spi_map_enabled() ? 1 : 0);
        std::vector<std::filesystem::path> dirs;
        for (const auto& in : inputs)
            dirs.push_back(std::filesystem::is_directory(in) ? std::filesystem::path(in)
                                                             : std::filesystem::path(in).parent_path());
        size_t raw = 0, cross = 0, no_src = 0;
        for (size_t i = 0; i < inputs.size(); ++i) {
            const std::filesystem::path in = inputs[i];
            std::vector<shcache::PipelineRecord> recs;
            if (std::filesystem::is_directory(in)) {
                recs = plist::merge({shcache::PipelineJournal(in / "pipelines.nwj").read(),
                                     shcache::PipelineJournal(in / "pipelines2.nwj", true).read()});
            } else {
                recs = shcache::PipelineJournal(in, in.filename() == "pipelines2.nwj").read();
            }
            // ids always recomputed under the profile: own dir first, then any
            // input dir holding the same translation key (box 3 journal copies);
            // a record with no src blob anywhere can never match a player's
            // pipelines and is skipped (--keep-unresolved lists it anyway)
            raw += recs.size();
            const auto got = plist::resolve_harvest_ids(recs, i, dirs, !keep_unresolved);
            cross += got.cross;
            no_src += got.unresolved;
            sources.push_back(std::move(recs));
        }
        std::printf("ids from another dir's src: %zu, no src anywhere (%s): %zu\n", cross,
                    keep_unresolved ? "stored ids kept" : "skipped", no_src);
        // local cache dirs win a record an --add list holds too (their ids are recomputed under the
        // profile on this box); the output does not depend on the argument order
        const auto merged = plist::merge_canonical(sources, from_lists);
        const auto kept = plist::filter(merged, gates);
        size_t with_ids = 0, raster = 0, fmt = 0, with_full = 0;
        for (const auto& r : kept) {
            with_ids += (r.vs_id.lo | r.vs_id.hi | r.ps_id.lo | r.ps_id.hi) != 0;
            with_full += (r.ps_full.lo | r.ps_full.hi) != 0;
            raster += r.raster_key != 0;
            fmt += r.format_pack != 0;
        }
        if (!plist::write_list(out, kept, gates)) { std::fprintf(stderr, "write failed\n"); return 1; }
        std::printf("merged raw=%zu unique=%zu kept=%zu pruned_by_gates=%zu (gates raster=%d formats=%d) with_ids=%zu "
                    "with_ps_full=%zu raster=%zu formats=%zu -> %s\n",
                    raw, merged.size(), kept.size(), merged.size() - kept.size(), gates.raster, gates.formats,
                    with_ids, with_full, raster, fmt, out.c_str());
        return 0;
    }
    if (cmd == "translate-only") {
        // macyoshi-livecomp: translations the sessions made that no list record builds a pipeline for
        // (stream-out / skipped draws): a sidecar <list>.nwtr the prewarm translates too. Ids under the profile.
        std::filesystem::path list_file, out, index_file;
        std::vector<std::filesystem::path> adds, dirs;
        bool verbose = false;
        plist::Gates gates{true, true};
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--list" && i + 1 < argc) list_file = argv[++i];
            else if (a == "--gates" && i + 1 < argc) {
                const auto g = plist::parse_gates(argv[++i]);
                if (!g) { std::fprintf(stderr, "bad --gates\n"); return 3; }
                gates = *g;
            }
            else if (a == "--out" && i + 1 < argc) out = argv[++i];
            else if (a == "--add" && i + 1 < argc) adds.push_back(argv[++i]);
            else if (a == "--index" && i + 1 < argc) index_file = argv[++i];
            else if (a == "-v") verbose = true;
            else if (!a.empty() && a[0] == '-') return usage();
            else dirs.push_back(a);
        }
        // no input: --out would be replaced by an empty file (a forgotten --add drops every carried record)
        if (list_file.empty() || (dirs.empty() && adds.empty())) return usage();
        std::vector<shcache::PipelineRecord> list;
        if (const auto why = plist::read_list(list_file, list); !why.empty()) {
            std::fprintf(stderr, "%s: %s\n", list_file.c_str(), why.c_str());
            return 1;
        }
        // a pair only a gated-off record has is translated live under those gates: dedupe against active records
        list = plist::filter(std::move(list), gates);
        for (const auto& d : dirs) {
            std::error_code ec;
            if (!std::filesystem::is_directory(d / "src", ec)) {
                std::fprintf(stderr, "%s: no src/ dir (not a cache dir)\n", d.c_str());
                return 1;
            }
        }
        std::vector<std::vector<plist::TranslateRecord>> sources;
        for (const auto& a : adds) {  // an unreadable --add would silently drop what it carried: refuse
            std::vector<plist::TranslateRecord> t;
            if (const auto why = plist::read_translate_only(a, t); !why.empty()) {
                std::fprintf(stderr, "%s: %s\n", a.c_str(), why.c_str());
                return 1;
            }
            sources.push_back(std::move(t));
        }
        const auto scan = plist::translate_only_from_cache(dirs, list);
        sources.insert(sources.begin(), scan.records);  // this box's ids (recomputed) first
        const auto all = plist::merge_translate_only(sources, list);
        std::printf("ids under profile=%s cube=%d shader_mask=%d spi_map=%d\n",
                    std::getenv("NWIIU_PROFILE") ? std::getenv("NWIIU_PROFILE") : "(none)",
                    latte_cube_enabled() ? 1 : 0, latte_shader_mask_enabled() ? 1 : 0,
                    latte_spi_map_enabled() ? 1 : 0);
        std::printf("blobs=%zu covered_by_list=%zu no_ids=%zu new=%zu carried=%zu translate_only=%zu\n",
                    scan.blobs, scan.covered, scan.no_ids, scan.records.size(),
                    all.size() >= scan.records.size() ? all.size() - scan.records.size() : 0, all.size());
        if (!index_file.empty()) {  // how many the first-launch scan's stage index can resolve
            std::ifstream f(index_file, std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            const auto stamp = plist::StageIndex::stamp_of(text);
            plist::StageIndex idx;
            if (!stamp || !idx.parse(text, *stamp)) {
                std::fprintf(stderr, "%s: not a stage index\n", index_file.c_str());
                return 1;
            }
            size_t vs = 0, psf = 0;
            for (const auto& t : all) {
                const bool v = idx.vs(t.vs_id).has_value(), p = idx.psf(t.ps_full).has_value();
                vs += v;
                psf += p;
                if (verbose) {
                    std::printf("TR key=%s vs_indexed=%d psf_indexed=%d\n", t.key.hex().c_str(), v, p);
                }
            }
            std::printf("index: vs_id indexed %zu/%zu, ps_full indexed %zu/%zu (the rest needs the PS catalog)\n",
                        vs, all.size(), psf, all.size());
        } else if (verbose) {
            for (const auto& t : all) std::printf("TR key=%s\n", t.key.hex().c_str());
        }
        if (!out.empty()) {
            if (!plist::write_translate_only(out, all)) { std::fprintf(stderr, "write failed\n"); return 1; }
            std::printf("-> %s\n", out.c_str());
        }
        return 0;
    }
    if (cmd == "stage-probe") {
        // macyoshi-livecomp: would these translations be live on TARGET? For each key (a translate-only
        // file's records, or keys given with --key), its src blob from SRC_CACHE_DIRs gives the VS/PS stage keys under
        // TARGET's stamp (from its st_index.nwsi) and the profile's gates; both stages in TARGET/st = the draw
        // assembles without a live translate (stage_hits=2).
        std::filesystem::path target, tr_file;
        std::vector<std::filesystem::path> dirs;
        std::vector<shcache::ShaderKey> keys;
        bool verbose = false;
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--target" && i + 1 < argc) target = argv[++i];
            else if (a == "--tr" && i + 1 < argc) tr_file = argv[++i];
            else if (a == "--key" && i + 1 < argc) {
                const std::string h = argv[++i];
                shcache::ShaderKey k;
                if (h.size() != 32) return usage();
                k.hi = std::strtoull(h.substr(0, 16).c_str(), nullptr, 16);
                k.lo = std::strtoull(h.substr(16).c_str(), nullptr, 16);
                keys.push_back(k);
            } else if (a == "-v") verbose = true;
            else if (!a.empty() && a[0] == '-') return usage();
            else dirs.push_back(a);
        }
        if (target.empty() || dirs.empty() || (tr_file.empty() && keys.empty())) return usage();
        if (!tr_file.empty()) {
            std::vector<plist::TranslateRecord> tr;
            if (const auto why = plist::read_translate_only(tr_file, tr); !why.empty()) {
                std::fprintf(stderr, "%s: %s\n", tr_file.c_str(), why.c_str());
                return 1;
            }
            for (const auto& t : tr) keys.push_back(t.key);
        }
        std::ifstream f(plist::StageIndex::path(target), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const auto stamp = plist::StageIndex::stamp_of(text);
        if (!stamp) {
            std::fprintf(stderr, "%s: no stage index (stamp unknown)\n", target.c_str());
            return 1;
        }
        shcache::ShaderDiskCache tgt(target);
        size_t no_src = 0, both = 0, vs_only = 0, ps_only = 0, none = 0;
        for (const auto& k : keys) {
            shcache::ShaderSource src;
            bool got = false;
            for (const auto& d : dirs) {
                shcache::ShaderDiskCache disk(d);
                if (disk.has_source(k) && disk.load_source(k, src)) { got = true; break; }
            }
            if (!got) { ++no_src; if (verbose) std::printf("PROBE key=%s no_src\n", k.hex().c_str()); continue; }
            bool vh = false, ph = false;
            try {
                const auto inputs = latte_vertex_inputs(src.fetch_program, src.vs_regs);
                vh = tgt.has_stage(shcache::vs_stage_key(src.vs_program, src.vs_regs,
                                                         shcache::vertex_signature(inputs), *stamp));
                ph = tgt.has_stage(shcache::ps_stage_key(src.ps_program, *stamp, src.ps_regs, src.ps_cube_mask));
            } catch (const std::exception&) {
            }
            (vh && ph ? both : vh ? vs_only : ph ? ps_only : none) += 1;
            if (verbose) std::printf("PROBE key=%s vs=%d ps=%d\n", k.hex().c_str(), vh, ph);
        }
        std::printf("stage-probe stamp=%s keys=%zu both=%zu vs_only=%zu ps_only=%zu none=%zu no_src=%zu\n",
                    stamp->c_str(), keys.size(), both, vs_only, ps_only, none, no_src);
        return 0;
    }
    if (cmd == "tiers") {
        std::filesystem::path list_file, out, keep;
        bool hash_tags = false;
        std::vector<std::pair<std::string, std::filesystem::path>> tags;
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--list" && i + 1 < argc) list_file = argv[++i];
            else if (a == "--out" && i + 1 < argc) out = argv[++i];
            else if (a == "--keep" && i + 1 < argc) keep = argv[++i];
            else if (a == "--hash-tags") hash_tags = true;
            else if (const auto eq = a.find('='); eq != std::string::npos && eq > 0) {
                tags.emplace_back(a.substr(0, eq), a.substr(eq + 1));
            } else return usage();
        }
        if (list_file.empty() || out.empty()) return usage();
        std::vector<shcache::PipelineRecord> list;
        if (const auto why = plist::read_list(list_file, list); !why.empty()) {
            std::fprintf(stderr, "%s: %s\n", list_file.c_str(), why.c_str());
            return 1;
        }
        plist::PriorityTags all;
        if (!keep.empty()) {
            if (const auto why = plist::read_priority(keep, all); !why.empty()) {
                std::fprintf(stderr, "%s: %s\n", keep.c_str(), why.c_str());
                return 1;
            }
            if (const size_t gone = plist::prune_priority(all, list); gone != 0) {
                std::printf("kept tags: %zu ids not in the list dropped\n", gone);
            }
        }
        for (const auto& [tag, dir] : tags) {
            const auto recs = plist::merge({shcache::PipelineJournal(dir / "pipelines.nwj").read(),
                                            shcache::PipelineJournal(dir / "pipelines2.nwj", true).read()});
            const std::string stored = hash_tags ? plist::room_tag(tag) : tag;
            all[stored] = plist::priority_ids(recs, list);
            std::printf("tier %s: %zu journal records, %zu in the list\n", stored.c_str(), recs.size(),
                        all[stored].size());
        }
        if (!plist::write_priority(out, all)) { std::fprintf(stderr, "write failed\n"); return 1; }
        std::printf("tiers=%zu list=%zu -> %s\n", all.size(), list.size(), out.c_str());
        return 0;
    }
    if (cmd == "tiers-use") {  // nxprewarm: a tier from a PIPELINE-USED log (first N distinct pipelines in use order)
        std::filesystem::path list_file, out, keep;
        bool hash_tags = false;
        size_t max_n = 0;
        std::vector<std::pair<std::string, std::filesystem::path>> tags;
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--list" && i + 1 < argc) list_file = argv[++i];
            else if (a == "--out" && i + 1 < argc) out = argv[++i];
            else if (a == "--keep" && i + 1 < argc) keep = argv[++i];
            else if (a == "--max" && i + 1 < argc) max_n = std::strtoull(argv[++i], nullptr, 10);
            else if (a == "--hash-tags") hash_tags = true;
            else if (const auto eq = a.find('='); eq != std::string::npos && eq > 0) {
                tags.emplace_back(a.substr(0, eq), a.substr(eq + 1));
            } else return usage();
        }
        if (list_file.empty() || out.empty() || tags.empty()) return usage();
        std::vector<shcache::PipelineRecord> list;
        if (const auto why = plist::read_list(list_file, list); !why.empty()) {
            std::fprintf(stderr, "%s: %s\n", list_file.c_str(), why.c_str());
            return 1;
        }
        plist::PriorityTags all;
        if (!keep.empty()) {
            if (const auto why = plist::read_priority(keep, all); !why.empty()) {
                std::fprintf(stderr, "%s: %s\n", keep.c_str(), why.c_str());
                return 1;
            }
            plist::prune_priority(all, list);
        }
        for (const auto& [tag, logf] : tags) {
            std::ifstream in(logf, std::ios::binary);
            if (!in) { std::fprintf(stderr, "%s: cannot open\n", logf.c_str()); return 1; }
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const std::string stored = hash_tags ? plist::room_tag(tag) : tag;
            all[stored] = plist::priority_ids_from_use_log(list, text, max_n);
            std::printf("tier %s: %zu ids of %zu list records (max %zu)\n", stored.c_str(), all[stored].size(),
                        list.size(), max_n);
        }
        if (!plist::write_priority(out, all)) { std::fprintf(stderr, "write failed\n"); return 1; }
        return 0;
    }
    if (cmd == "info" && argc == 3) {
        std::vector<shcache::PipelineRecord> recs;
        plist::ListInfo info;
        const auto why = plist::read_list(argv[2], recs, &info);
        size_t with_ids = 0, with_full = 0, raster = 0, fmt = 0;
        for (const auto& r : recs) {
            with_ids += (r.vs_id.lo | r.vs_id.hi | r.ps_id.lo | r.ps_id.hi) != 0;
            with_full += (r.ps_full.lo | r.ps_full.hi) != 0;
            raster += r.raster_key != 0;
            fmt += r.format_pack != 0;
        }
        std::printf("list_version=%u key_version=%u format=%u gates=%u count=%llu with_ids=%zu with_ps_full=%zu "
                    "raster=%zu formats=%zu %s\n", info.list_version,
                    info.key_version, info.format_version, info.gate_bits,
                    static_cast<unsigned long long>(info.count), with_ids, with_full, raster, fmt,
                    why.empty() ? "ok" : why.c_str());
        return why.empty() ? 0 : 1;
    }
    if (cmd == "check") {
        std::filesystem::path list, index, vars;
        bool drop_unresolved = false, dry = false;
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--list" && i + 1 < argc) list = argv[++i];
            else if (a == "--index" && i + 1 < argc) index = argv[++i];
            else if (a == "--variants" && i + 1 < argc) vars = argv[++i];
            else if (a == "--drop-unresolved") drop_unresolved = true;
            else if (a == "--dry-run") dry = true;
            else return usage();
        }
        if (list.empty() || index.empty()) return usage();
        std::vector<shcache::PipelineRecord> recs;
        plist::ListInfo info;
        if (const auto why = plist::read_list(list, recs, &info); !why.empty()) {
            std::fprintf(stderr, "check: %s: %s\n", list.c_str(), why.c_str());
            return 1;
        }
        std::string text;
        {
            std::ifstream in(index, std::ios::binary);
            text.assign(std::istreambuf_iterator<char>(in), {});
        }
        plist::StageIndex idx;
        const auto stamp = plist::StageIndex::stamp_of(text);
        if (!stamp || !idx.parse(text, *stamp)) {
            std::fprintf(stderr, "check: %s is not a stage index: nothing changed\n", index.c_str());
            return 1;
        }
        const auto ids = idx.vs_ids();
        if (ids.empty()) {
            std::fprintf(stderr, "check: %s has no vertex stages (scan failed?): nothing changed\n", index.c_str());
            return 1;
        }
        std::vector<plist::VariantRecord> variants;
        if (!vars.empty() && std::filesystem::exists(vars)) {
            if (const auto why = plist::read_variants(vars, variants); !why.empty()) {
                std::fprintf(stderr, "check: %s: %s: nothing changed\n", vars.c_str(), why.c_str());
                return 1;
            }
        }
        const auto c = plist::check_variants(recs, variants, ids, drop_unresolved);
        for (const auto& l : c.lines) std::printf("check: %s\n", l.c_str());
        std::printf("check: index vs=%zu variants %zu -> %zu (dropped %zu, not rebuilt) records %zu -> %zu "
                    "(checked %zu, dropped with variants %zu, unresolved %zu, unresolved dropped %zu)%s\n",
                    ids.size(), c.variants_in, c.variants_in - c.variants_dropped, c.variants_dropped, c.records_in,
                    recs.size(), c.records_checked, c.records_dropped_variant, c.records_unresolved,
                    c.records_dropped_unresolved, dry ? " [dry run: files unchanged]" : "");
        if (dry || (c.variants_dropped == 0 && c.records_dropped_unresolved == 0)) return 0;
        if (!plist::write_list(list, recs, plist::Gates::from_bits(info.gate_bits))) {
            std::fprintf(stderr, "check: write %s failed\n", list.c_str());
            return 1;
        }
        if (c.variants_dropped != 0 && !plist::write_variants(vars, variants)) {
            std::fprintf(stderr, "check: write %s failed\n", vars.c_str());
            return 1;
        }
        return 0;
    }
    // csshaderlist R: why list records do not resolve their VS through the
    // first-launch scan's stage index (keys and counts only).
    if (cmd == "vsdiag" && argc == 6) {
        std::vector<shcache::PipelineRecord> recs;
        if (const auto why = plist::read_list(argv[2], recs); !why.empty()) {
            std::fprintf(stderr, "%s\n", why.c_str());
            return 1;
        }
        std::set<std::string> index_vs;
        {
            std::ifstream in(argv[3]);
            std::string tag, id, key;
            std::string line;
            while (std::getline(in, line)) {
                std::istringstream ls(line);
                if (ls >> tag >> id >> key && tag == "V") index_vs.insert(id);
            }
        }
        std::vector<plist::SigRecord> sigs;
        plist::read_signatures(argv[4], sigs);
        std::set<shcache::ShaderKey> sig_programs;
        for (const auto& r : sigs) sig_programs.insert(r.vs_program);
        shcache::ShaderDiskCache disk(argv[5]);
        struct Miss { size_t records = 0; bool in_sigs = false; uint32_t semantics = 0; size_t sig = 0; };
        std::map<shcache::ShaderKey, Miss> by_program;
        size_t current = 0, found = 0, missing = 0, no_src = 0, id_differs = 0;
        std::set<shcache::ShaderKey> distinct, distinct_found;
        for (const auto& r : recs) {
            if ((r.ps_full.lo | r.ps_full.hi) == 0) continue;
            ++current;
            distinct.insert(r.vs_id);
            if (index_vs.count(r.vs_id.hex())) {
                ++found;
                distinct_found.insert(r.vs_id);
                continue;
            }
            ++missing;
            shcache::ShaderSource src;
            if (!disk.load_source(r.key, src)) {
                ++no_src;
                continue;
            }
            const auto inputs = latte_vertex_inputs(src.fetch_program, src.vs_regs);
            const auto sig = shcache::vertex_signature(inputs);
            if (!(shcache::vs_stage_id(src.vs_program, src.vs_regs, sig) == r.vs_id)) ++id_differs;
            auto& m = by_program[shcache::program_id(src.vs_program)];
            ++m.records;
            m.in_sigs = sig_programs.count(shcache::program_id(src.vs_program)) != 0;
            m.semantics = src.vs_regs.size() > 16 ? src.vs_regs[16] : 0;
            m.sig = sig.size();
        }
        std::printf("records with ps_full=%zu vs found=%zu missing=%zu (no src here=%zu, stored id differs=%zu) "
                    "distinct vs ids=%zu found=%zu index V=%zu sig records=%zu sig programs=%zu\n",
                    current, found, missing, no_src, id_differs, distinct.size(), distinct_found.size(),
                    index_vs.size(), sigs.size(), sig_programs.size());
        for (const auto& [prog, m] : by_program)
            std::printf("  missing vs program %s records=%zu in_sigs=%d semantics=%u fetch_inputs=%zu\n",
                        prog.hex().c_str(), m.records, m.in_sigs ? 1 : 0, m.semantics, m.sig);
        return 0;
    }
    if (cmd == "cemu-sigs") return cemu_sigs(argc, argv);
    if (cmd == "cemu-compare" && argc >= 4) return cemu_compare(argc, argv);
    if (cmd == "coverage" && argc >= 4) {
        std::vector<shcache::PipelineRecord> recs;
        const auto why = plist::read_list(argv[2], recs);
        if (!why.empty()) { std::fprintf(stderr, "%s\n", why.c_str()); return 1; }
        // translate-only sidecar (<LIST>.nwtr) when present: its keys cover translate lines too
        std::error_code tr_ec;
        if (const auto tr_file = plist::translate_only_path(argv[2]); std::filesystem::exists(tr_file, tr_ec)) {
            std::vector<plist::TranslateRecord> tr;
            if (const auto w = plist::read_translate_only(tr_file, tr); !w.empty()) {
                std::fprintf(stderr, "%s: %s\n", tr_file.c_str(), w.c_str());
                return 1;
            }
            for (const auto& t : tr) recs.push_back(plist::as_prewarm_record(t));
            std::printf("translate-only sidecar: %zu records\n", tr.size());
        }
        for (int i = 3; i < argc; ++i) {
            std::ifstream in(argv[i]);
            std::stringstream ss;
            ss << in.rdbuf();
            const auto c = plist::coverage(plist::parse_live_lines(ss.str()), recs);
            std::printf("%s: live pipelines=%zu covered(base hash+blend)=%zu | exact=%zu covered=%zu | live translates=%zu covered=%zu\n",
                        argv[i], c.pipelines, c.pipelines_covered, c.pipelines_exact,
                        c.pipelines_exact_covered, c.translates, c.translates_covered);
        }
        return 0;
    }
    return usage();
}
