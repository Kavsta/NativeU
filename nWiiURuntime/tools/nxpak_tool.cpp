// nxpak: pack/list/verify/unpack a .nxpak shader set. Host tool; pack files are local/SD only (never in the repo).
//   nxpak pack <base> <out.nxpak> <dir>... [--raw] [--level N] [--align N]   (default zstd level 19 per entry)
//   nxpak list <file> | verify <file> | unpack <file> <dest>
// sopack: `pack` also takes --layer <in.nxpak> [--rename FROM=TO]... [--drop PREFIX]... (repeatable; apply to the layer before
// them): every layer entry is copied verbatim, later layers and then the <dir> files replace same-key entries
// (runtime/nxpak.h pack_layers). <dir> may be omitted when layers are given.
// relsize: `recompress <in> <out> [--dict-mb N] [--level N] [--no-dedupe] [--drop PREFIX]... [--min-class-mb N]`
// rewrites a pack without unpacking it: identical blobs stored once, and with --dict-mb N (default 0 = none) one pack
// dictionary per entry class (top folder + file suffix, e.g. shcache_cg/ *.nwtr) of at least --min-class-mb (default 8)
// stored MB (identical blobs counted once): raw content sampled evenly from the class, at most N MB and at most a
// quarter of what the class occupies now (a dictionary is RAM on the console once its class is looked up, so it has to
// pay for itself several times over), every entry of the class re-encoded with it when that is smaller (method 2,
// runtime/nxpak.h). `stat` prints the dictionary sizes (meta/zdict/*). `stat <file>` = size per class and method. `pack` takes --no-dedupe too.
#include "runtime/nxpak.h"

#include <algorithm>
#include <map>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <tuple>
#include <filesystem>
#include <vector>

using namespace nwii::runtime::nxpak;

namespace {
struct ClassKey {
    std::string prefix, suffix;
    bool operator<(const ClassKey& o) const { return std::tie(prefix, suffix) < std::tie(o.prefix, o.suffix); }
};
ClassKey class_of(const std::string& key) {
    const size_t slash = key.find('/'), dot = key.rfind('.');
    ClassKey c;
    c.prefix = slash == std::string::npos ? std::string() : key.substr(0, slash + 1);
    c.suffix = dot == std::string::npos || (slash != std::string::npos && dot < key.rfind('/')) ? std::string() : key.substr(dot);
    return c;
}

int cmd_stat(const char* file) {
    auto r = Reader::open(file);
    if (!r) { std::fprintf(stderr, "not a pack\n"); return 1; }
    struct Row { uint64_t n = 0, raw = 0, stored = 0, unique = 0, m[3] = {0, 0, 0}; };
    std::map<ClassKey, Row> rows;
    std::map<uint64_t, bool> seen;
    Row all;
    for (size_t i = 0; i < r->count(); ++i) {
        const Entry& e = r->entry(i);
        const bool first = seen.emplace(e.off, true).second || e.stored_len == 0;
        for (Row* row : {&rows[class_of(r->key_of(i))], &all}) {
            ++row->n;
            row->raw += e.raw_len;
            row->stored += e.stored_len;
            if (first) row->unique += e.stored_len;
            ++row->m[e.method <= 2 ? e.method : 0];
        }
    }
    std::printf("%s: version %u, %zu entries, file %llu B\n", file, r->version(), r->count(), (unsigned long long)r->file_size());
    std::printf("%-28s %7s %12s %12s %12s  raw/zstd/dict\n", "class", "entries", "raw B", "stored B", "on disk B");
    for (const auto& [k, row] : rows)
        std::printf("%-28s %7llu %12llu %12llu %12llu  %llu/%llu/%llu\n", (k.prefix + "*" + k.suffix).c_str(),
                    (unsigned long long)row.n, (unsigned long long)row.raw, (unsigned long long)row.stored,
                    (unsigned long long)row.unique, (unsigned long long)row.m[0], (unsigned long long)row.m[1],
                    (unsigned long long)row.m[2]);
    std::printf("%-28s %7llu %12llu %12llu %12llu  %llu/%llu/%llu\n", "TOTAL", (unsigned long long)all.n,
                (unsigned long long)all.raw, (unsigned long long)all.stored, (unsigned long long)all.unique,
                (unsigned long long)all.m[0], (unsigned long long)all.m[1], (unsigned long long)all.m[2]);
    return 0;
}

int cmd_recompress(int argc, char** argv) {
    PackOptions o;
    uint64_t dict_mb = 0, min_class_mb = 8;
    Layer layer{argv[2], {}};
    for (int i = 4; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--dict-mb") && i + 1 < argc) dict_mb = std::strtoull(argv[++i], nullptr, 10);
        else if (!std::strcmp(argv[i], "--min-class-mb") && i + 1 < argc) min_class_mb = std::strtoull(argv[++i], nullptr, 10);
        else if (!std::strcmp(argv[i], "--level") && i + 1 < argc) o.level = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--no-dedupe")) o.dedupe = false;
        else if (!std::strcmp(argv[i], "--drop") && i + 1 < argc) layer.drops.push_back(argv[++i]);
        else { std::fprintf(stderr, "recompress: bad argument %s\n", argv[i]); return 64; }
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto r = Reader::open(argv[2]);
    if (!r) { std::fprintf(stderr, "not a pack\n"); return 1; }
    if (dict_mb > 0) {
        struct Members { std::vector<size_t> idx; uint64_t raw = 0, stored = 0; };
        std::map<uint64_t, bool> seen_off;
        std::map<ClassKey, Members> classes;
        for (size_t i = 0; i < r->count(); ++i) {
            const std::string key = r->key_of(i);
            if (key.compare(0, 5, "meta/") == 0 || r->entry(i).raw_len == 0) continue;
            bool dropped = false;
            for (const auto& d : layer.drops) dropped = dropped || key.compare(0, d.size(), d) == 0;
            if (dropped) continue;
            const ClassKey c = class_of(key);
            if (c.prefix.empty() || c.suffix.empty()) continue;
            classes[c].idx.push_back(i);
            classes[c].raw += r->entry(i).raw_len;
            // identical content counted once (the input may not be deduplicated yet)
            if (seen_off.emplace(r->entry(i).hash ^ (uint64_t(r->entry(i).raw_len) << 40), true).second) classes[c].stored += r->entry(i).stored_len;
        }
        for (const auto& [c, m] : classes) {
            if (m.stored < (min_class_mb << 20) || m.idx.size() < 16) continue;
            const uint64_t budget = std::min<uint64_t>(dict_mb << 20, m.stored / 4);
            const uint64_t avg = m.raw / m.idx.size();
            const size_t want = size_t(std::max<uint64_t>(1, budget / std::max<uint64_t>(avg, 1)));
            const size_t stride = std::max<size_t>(1, m.idx.size() / want);
            PackOptions::Dict d{c.prefix, c.suffix, {}};
            std::vector<uint8_t> raw;
            for (size_t k = 0; k < m.idx.size() && d.bytes.size() < budget; k += stride) {
                if (!r->read(r->entry(m.idx[k]), raw, true)) { std::fprintf(stderr, "damaged entry %s\n", r->key_of(m.idx[k]).c_str()); return 2; }
                const size_t take = size_t(std::min<uint64_t>(raw.size(), budget - d.bytes.size()));
                d.bytes.insert(d.bytes.end(), raw.begin(), raw.begin() + std::ptrdiff_t(take));
            }
            std::printf("dictionary %zu: %s*%s  %zu entries, %.1f MB raw, %.1f MB stored -> %.1f MB dictionary\n", o.dicts.size() + 1,
                        c.prefix.c_str(), c.suffix.c_str(), m.idx.size(), double(m.raw) / 1e6, double(m.stored) / 1e6,
                        double(d.bytes.size()) / 1e6);
            if (o.dicts.size() == 255) break;
            o.dicts.push_back(std::move(d));
        }
        o.recode_layers = true;
    }
    r.reset();
    const std::filesystem::path out = argv[3];
    std::error_code ec;
    const auto empty = std::filesystem::temp_directory_path() / ("nxpak-empty-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(empty, ec);
    const PackResult res = pack_layers({layer}, empty, {}, out, o);
    std::filesystem::remove(empty, ec);
    if (!res.ok) { std::fprintf(stderr, "recompress failed: %s\n", res.error.c_str()); return 1; }
    std::printf("recompressed %llu entries, raw %llu B -> pack %llu B (%llu dictionary entries with %llu B of dictionaries, "
                "%llu shared blobs saving %llu B) in %.1fs\n",
                (unsigned long long)res.files, (unsigned long long)res.raw_bytes, (unsigned long long)res.file_bytes,
                (unsigned long long)res.dict_entries, (unsigned long long)res.dict_bytes,
                (unsigned long long)res.dedup_entries, (unsigned long long)res.dedup_bytes,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "pack" && argc >= 5) {
        PackOptions o;
        std::vector<std::string> dirs;
        std::vector<Layer> layers;
        for (int i = 4; i < argc; ++i) {
            if (!std::strcmp(argv[i], "--layer") && i + 1 < argc) layers.push_back({argv[++i], {}});
            else if (!std::strcmp(argv[i], "--rename") && i + 1 < argc) {
                const std::string r = argv[++i];
                const size_t eq = r.find('=');
                if (layers.empty() || eq == std::string::npos) { std::fprintf(stderr, "--rename FROM=TO after a --layer\n"); return 64; }
                layers.back().renames.push_back({r.substr(0, eq), r.substr(eq + 1)});
            }
            else if (!std::strcmp(argv[i], "--drop") && i + 1 < argc) {
                if (layers.empty()) { std::fprintf(stderr, "--drop PREFIX after a --layer\n"); return 64; }
                layers.back().drops.push_back(argv[++i]);
            }
            else if (!std::strcmp(argv[i], "--raw")) o.zstd = false;
            else if (!std::strcmp(argv[i], "--no-dedupe")) o.dedupe = false;
            else if (!std::strcmp(argv[i], "--level") && i + 1 < argc) o.level = std::atoi(argv[++i]);
            else if (!std::strcmp(argv[i], "--align") && i + 1 < argc) o.align = uint32_t(std::atoi(argv[++i]));
            else dirs.push_back(argv[i]);
        }
        const auto t0 = std::chrono::steady_clock::now();
        const PackResult r = pack_layers(layers, argv[2], dirs, argv[3], o);
        if (!r.ok) { std::fprintf(stderr, "pack failed: %s\n", r.error.c_str()); return 1; }
        std::printf("packed %llu files, raw %llu B -> pack %llu B (%llu zstd entries, %llu B padding, %llu shared blobs saving %llu B) in %.1fs\n",
                    (unsigned long long)r.files, (unsigned long long)r.raw_bytes, (unsigned long long)r.file_bytes,
                    (unsigned long long)r.zstd_entries, (unsigned long long)r.pad_bytes,
                    (unsigned long long)r.dedup_entries, (unsigned long long)r.dedup_bytes,
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        return 0;
    }
    if (cmd == "recompress" && argc >= 4) return cmd_recompress(argc, argv);
    if (cmd == "stat" && argc == 3) return cmd_stat(argv[2]);
    if (cmd == "list" && argc == 3) {
        auto r = Reader::open(argv[2]);
        if (!r) { std::fprintf(stderr, "not a pack\n"); return 1; }
        for (size_t i = 0; i < r->count(); ++i) {
            const Entry& e = r->entry(i);
            std::printf("%u %u %u %016llx %s\n", e.method, e.stored_len, e.raw_len, (unsigned long long)e.hash,
                        r->key_of(i).c_str());
        }
        return 0;
    }
    if (cmd == "verify" && argc == 3) {
        std::string first;
        const auto t0 = std::chrono::steady_clock::now();
        const int64_t bad = verify_pack(argv[2], &first);
        if (bad < 0) { std::fprintf(stderr, "not a pack\n"); return 1; }
        if (bad) std::printf("BAD: %lld entries (first %s)\n", (long long)bad, first.c_str()); else std::printf("ok\n");
        // relsize: every entry read + decoded + hashed once, one thread (compare packs: prewarm decode cost)
        std::fprintf(stderr, "verify: %.2f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        return bad ? 2 : 0;
    }
    if (cmd == "unpack" && argc == 4) {
        const int64_t n = unpack_to(argv[2], argv[3]);
        if (n < 0) { std::fprintf(stderr, "not a pack\n"); return 1; }
        std::printf("unpacked %lld files\n", (long long)n);
        return 0;
    }
    std::fprintf(stderr, "usage: nxpak pack <base> <out> <dir>... [--raw] [--level N] [--align N] [--no-dedupe] | list|verify|stat <f> | unpack <f> <dest>\n"
                         "       nxpak recompress <in> <out> [--dict-mb N] [--level N] [--no-dedupe] [--drop PREFIX]... [--min-class-mb N]\n");
    return 64;
}
