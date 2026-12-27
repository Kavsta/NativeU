// plantfix (2026-12-26): offline GLSL for the Switch shaderc stand-in. The console has no shader compiler: a stage
// whose GLSL has no offline SPIR-V (spv/<glsl_key>.spv in shaders.nxpak) cannot be drawn (HW best37 plant: 8 draw +
// 6 stream-out shaders, 53 live pipeline builds, ~1000 retried translates). This tool re-runs the translator on the
// source blobs (src/*.nwsrc) of any shader cache (Mac harvests, card pack caches), with the same env words as the
// console (NWIIU_PROFILE + NWIIU_TITLE_CONFIG + the card folder words), and writes each stage's GLSL under the name
// the console looks up: <glsl_key>.<vert|frag|comp>.glsl (glsl_key = nx/code_hash.h, FNV-1a 64 of stage letter +
// source). `nx_dksh_build --glsl` then turns them into spv/ + dksh_fc/ entries for `nxpak pack`.
//   nx_glsl_harvest <out dir> [--want <file of hex keys>] [--all] [--so-inputs <file.nwsi>]... <cache dir>...
// sopack: --so-inputs adds stream-out kernels from (vs regs, vs program, fetch program) triples (runtime/so_inputs.h)
// for programs that never reach a src/ blob (stream-out-only draws build no graphics pipeline).
// Without --all only the wanted keys are written; the summary line says how many wanted keys were found.
// Output is game-derived: local / card only, never in a repo.
#include "runtime/env_profile.h"
#include "runtime/latte_shader.h"
#include "runtime/shader_cache.h"
#include "runtime/so_inputs.h"
#include "runtime/title_config.h"
#include "nx/code_hash.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace nwii::runtime;

namespace {
bool parse_key(const std::string& stem, shcache::ShaderKey& k) {
    if (stem.size() != 32) return false;
    char* end = nullptr;
    const std::string hi = stem.substr(0, 16), lo = stem.substr(16);
    k.hi = std::strtoull(hi.c_str(), &end, 16);
    if (end == nullptr || *end != '\0') return false;
    k.lo = std::strtoull(lo.c_str(), &end, 16);
    return end != nullptr && *end == '\0';
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: nx_glsl_harvest <out dir> [--want keys.txt] [--all] <cache dir>...\n");
        return 64;
    }
    if (const char* profile = std::getenv("NWIIU_PROFILE"); profile != nullptr && profile[0] != '\0') {
        const size_t set = envprofile::apply(
            profile, [](const char* k) { return std::getenv(k); },
            [](const char* k, const char* v) { setenv(k, v, 0); });
        std::fprintf(stderr, "ENV-PROFILE name=%s set=%zu\n", profile, set);
    }
    titlecfg::apply_env();
    const fs::path out = argv[1];
    std::set<std::string> want;
    bool all = false;
    std::vector<fs::path> caches, so_inputs;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--want") && i + 1 < argc) {
            std::ifstream in(argv[++i]);
            for (std::string line; std::getline(in, line);) {
                if (line.size() >= 16) want.insert(line.substr(0, 16));
            }
        } else if (!std::strcmp(argv[i], "--so-inputs") && i + 1 < argc) {
            so_inputs.emplace_back(argv[++i]);
        } else if (!std::strcmp(argv[i], "--all")) {
            all = true;
        } else {
            caches.emplace_back(argv[i]);
        }
    }
    fs::create_directories(out);
    std::set<std::string> found, written;
    uint64_t blobs = 0, unreadable = 0, failed = 0, so_failed = 0, so_nowrite = 0;
    const auto emit = [&](char stage, const char* ext, const std::string& glsl) {
        if (glsl.empty()) return;
        char hex[17];
        nwii::nx::hex16(nwii::nx::glsl_key(stage, glsl), hex);
        const std::string h = hex;
        const bool wanted = want.count(h) != 0;
        if (wanted) found.insert(h);
        if (!(all || wanted) || !written.insert(h).second) return;
        std::ofstream(out / (h + "." + ext + ".glsl"), std::ios::binary) << glsl;
    };
    for (const auto& dir : caches) {
        shcache::ShaderDiskCache disk(dir);
        std::error_code ec;
        for (fs::directory_iterator it(dir / "src", ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().extension() != ".nwsrc") continue;
            shcache::ShaderKey key;
            if (!parse_key(it->path().stem().string(), key)) continue;
            shcache::ShaderSource src;
            if (!disk.load_source(key, src)) {
                ++unreadable;
                continue;
            }
            ++blobs;
            const LatteShaderInput input = src.input();
            try {
                const LatteTranslation t = translate_latte(input);
                emit('v', "vert", t.vertex_glsl);
                emit('f', "frag", t.fragment_glsl);
            } catch (const std::exception&) {
                ++failed;
            }
            // the stream-out kernel of the same vertex program (only some programs stream out; a failure is normal)
            // sopack: only programs with a MEM_STREAM write ever run a kernel (gx2_stream_out_plan)
            if (latte_streamout_write_mask(src.vs_program) == 0) {
                ++so_nowrite;
            } else try {
                const auto inputs = latte_vertex_inputs(src.fetch_program, src.vs_regs);
                const auto so = translate_streamout_compute(src.vs_program, src.vs_regs, inputs, false);
                emit('c', "comp", so.glsl);
            } catch (const std::exception&) {
                ++so_failed;
            }
        }
    }
    uint64_t so_entries = 0, so_bad = 0;
    for (const auto& f : so_inputs) {
        std::ifstream in(f, std::ios::binary);
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto entries = soinputs::read(bytes);
        if (!entries) {
            std::fprintf(stderr, "nx_glsl_harvest: %s: not an NWSI v1 file\n", f.string().c_str());
            ++so_bad;
            continue;
        }
        for (const auto& e : *entries) {
            ++so_entries;
            if (latte_streamout_write_mask(e.vs) == 0) {
                ++so_nowrite;
                continue;
            }
            try {
                const auto inputs = latte_vertex_inputs(e.fs, e.vs_regs);
                const auto so = translate_streamout_compute(e.vs, e.vs_regs, inputs, false);
                emit('c', "comp", so.glsl);
            } catch (const std::exception&) {
                ++so_failed;
            }
        }
    }
    if (!so_inputs.empty())
        std::printf("nx_glsl_harvest: so_inputs files=%zu bad=%llu entries=%llu\n", so_inputs.size(),
                    (unsigned long long)so_bad, (unsigned long long)so_entries);
    std::printf("nx_glsl_harvest: blobs=%llu unreadable=%llu translate_failed=%llu so_failed=%llu written=%zu "
                "wanted=%zu found=%zu so_no_stream_write=%llu\n",
                (unsigned long long)blobs, (unsigned long long)unreadable, (unsigned long long)failed,
                (unsigned long long)so_failed, written.size(), want.size(), found.size(), (unsigned long long)so_nowrite);
    for (const auto& w : want) {
        if (!found.count(w)) std::printf("missing %s\n", w.c_str());
    }
    return 0;
}
