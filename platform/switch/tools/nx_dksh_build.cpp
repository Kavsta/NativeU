// nxm1 host tool: NativeU shader cache (tr/*.nwtr pipelines, st/*.nwst stages: SPIR-V from the USER's own
// harvest) -> deko3d GLSL (dk_glsl) -> uam -> DKSH, keyed by the cache key. The output stays on the USER's
// machine; it is never shipped. Usage:
//   nx_dksh_build <shader cache dir> <out dir> [uam path] [jobs]
// Writes <out>/<key>.<vert|frag>.glsl/.dksh and <out>/report.tsv (key, stage, glsl, uam, bytes, first error line).
// nxm2: nx_dksh_build --spv <dir of <hash>.<stage>.spv> <out dir> [uam] [jobs]: the SPIR-V the Switch renderer
// dumped on a DKSH miss (sdmc:/nxport/spv); the output keeps the hash name the shim looks up
// (<hash>.<vert|frag>.dksh, hash = FNV-1a 64 of the SPIR-V bytes, nx/code_hash.h).
// nxm2: nx_dksh_build --glsl <glsl dir> <spv out dir> <dksh out dir> [uam] [jobs]: GLSL the console could not
// compile (sdmc:/nxport/glsl) -> SPIR-V for the console's shaderc stand-in + the DKSH of that SPIR-V.
#include "dk_glsl.h"
#include "../include/nx/code_hash.h"  // not the include dir: it holds the Switch shaderc stand-in
#include "runtime/latte_shader.h"
#include "runtime/shader_cache.h"

#include <shaderc/shaderc.hpp>

#include <atomic>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using nwii::nx::DkGlslStage;

namespace {
struct Job {
    std::string key;
    std::vector<uint32_t> spirv;
};

std::vector<uint8_t> read_all(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Cache record = 40-byte header (magic, version, key lo/hi, payload size, fnv64; shader_cache.cpp wrap())
// + payload. The tool only reads, so a bad record is counted and left alone.
std::span<const uint8_t> payload_of(const std::vector<uint8_t>& file) {
    constexpr size_t kHeader = 40;
    if (file.size() < kHeader) return {};
    uint64_t size = 0;
    std::memcpy(&size, file.data() + 24, sizeof size);
    if (size != file.size() - kHeader) return {};
    return std::span<const uint8_t>(file).subspan(kHeader);
}

std::string first_line(const fs::path& path) {
    std::ifstream in(path);
    std::string line, keep;
    while (std::getline(in, line)) {
        if (line.find("error") != std::string::npos) return line.substr(0, 160);
        if (keep.empty()) keep = line.substr(0, 160);
    }
    return keep;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "usage: nx_dksh_build <cache dir> <out dir> [uam] [jobs]\n";
        return 2;
    }
    // --hash <cache dir> <out>: the cache's tr/st SPIR-V, named by SPIR-V hash (what the Switch SDL_GPU shim
    // loads) instead of by cache key, duplicates built once.
    const bool hash_names = std::strcmp(argv[1], "--hash") == 0;
    if (hash_names) {
        ++argv;
        --argc;
    }
    const bool spv_mode = std::strcmp(argv[1], "--spv") == 0;
    const bool glsl_mode = std::strcmp(argv[1], "--glsl") == 0;
    fs::path glsl_spv_out;
    if (spv_mode || glsl_mode) {
        ++argv;
        --argc;
        if (glsl_mode) {
            if (argc < 4) {
                std::cerr << "usage: nx_dksh_build --glsl <glsl dir> <spv out dir> <dksh out dir> [uam] [jobs]\n";
                return 2;
            }
            glsl_spv_out = argv[2];
            argv[2] = argv[1];  // the GLSL dir takes the input slot below
            ++argv;
            --argc;
        } else if (argc < 3) {
            std::cerr << "usage: nx_dksh_build --spv <spv dir> <out dir> [uam] [jobs]\n";
            return 2;
        }
    }
    const fs::path cache = argv[1], out = argv[2];
    const std::string uam = argc > 3 ? argv[3] : "uam";
    const unsigned jobs = argc > 4 ? unsigned(std::atoi(argv[4])) : 4;
    fs::create_directories(out);

    std::vector<Job> work;
    size_t unreadable = 0;
    if (spv_mode) {
        for (const auto& entry : fs::directory_iterator(cache)) {
            if (entry.path().extension() != ".spv") continue;
            const std::string stem = entry.path().stem().string();  // <hash>.<stage>
            const std::string hash = stem.substr(0, stem.find('.'));
            const std::string stage = stem.substr(stem.find('.') + 1);
            if (fs::exists(out / (hash + "." + stage + ".dksh"))) continue;
            const auto bytes = read_all(entry.path());
            if (bytes.size() < 20 || bytes.size() % 4 != 0) { ++unreadable; continue; }
            std::vector<uint32_t> words(bytes.size() / 4);
            std::memcpy(words.data(), bytes.data(), bytes.size());
            work.push_back({hash, std::move(words)});
        }
    }
    if (glsl_mode) {
        // <glsl_key>.<stage>.glsl (dumped by the console's shaderc stand-in) -> <glsl_key>.spv with the
        // runtime's own compile options (latte_shader.cpp compile()), then -> DKSH named by the SPIR-V hash.
        fs::create_directories(glsl_spv_out);
        shaderc::Compiler compiler;
        shaderc::CompileOptions options;
        options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_0);
        options.SetTargetSpirv(shaderc_spirv_version_1_0);
        options.SetWarningsAsErrors();
        size_t failed = 0;
        for (const auto& entry : fs::directory_iterator(cache)) {
            if (entry.path().extension() != ".glsl") continue;
            const std::string stem = entry.path().stem().string();  // <key>.<stage>
            const std::string key = stem.substr(0, stem.find('.'));
            const std::string stage = stem.substr(stem.find('.') + 1);
            const auto bytes = read_all(entry.path());
            const std::string text(bytes.begin(), bytes.end());
            const auto kind = stage == "vert" ? shaderc_glsl_vertex_shader
                              : stage == "frag" ? shaderc_glsl_fragment_shader
                                                : shaderc_glsl_compute_shader;
            const auto r = compiler.CompileGlslToSpv(text, kind, key.c_str(), options);
            if (r.GetCompilationStatus() != shaderc_compilation_status_success) {
                std::cerr << key << ": " << r.GetErrorMessage().substr(0, 200) << "\n";
                ++failed;
                continue;
            }
            std::vector<uint32_t> words(r.cbegin(), r.cend());
            std::ofstream(glsl_spv_out / (key + ".spv"), std::ios::binary)
                .write(reinterpret_cast<const char*>(words.data()), std::streamsize(words.size() * 4));
            if (stage == "comp") continue;  // compute has no deko3d route yet
            char hex[17];
            nwii::nx::hex16(nwii::nx::fnv1a64(std::span<const uint8_t>(
                                reinterpret_cast<const uint8_t*>(words.data()), words.size() * 4)),
                            hex);
            if (fs::exists(out / (std::string(hex) + "." + stage + ".dksh"))) continue;
            work.push_back({hex, std::move(words)});
        }
        std::cerr << "nx_dksh_build --glsl: " << failed << " GLSL failed to compile\n";
    }
    if (!spv_mode && !glsl_mode && fs::exists(cache / "tr"))
        for (const auto& entry : fs::directory_iterator(cache / "tr")) {
            if (entry.path().extension() != ".nwtr") continue;
            nwii::runtime::LatteTranslation t;
            const auto bytes = read_all(entry.path());
            if (!nwii::runtime::shcache::deserialize_translation(payload_of(bytes), t)) { ++unreadable; continue; }
            const std::string key = entry.path().stem().string();
            if (!t.vertex_spirv.empty()) work.push_back({key + ".tr.vs", std::move(t.vertex_spirv)});
            if (!t.fragment_spirv.empty()) work.push_back({key + ".tr.ps", std::move(t.fragment_spirv)});
        }
    if (!spv_mode && !glsl_mode && fs::exists(cache / "st"))
        for (const auto& entry : fs::directory_iterator(cache / "st")) {
            if (entry.path().extension() != ".nwst") continue;
            nwii::runtime::LatteStage s;
            const auto bytes = read_all(entry.path());
            if (!nwii::runtime::shcache::deserialize_stage(payload_of(bytes), s)) { ++unreadable; continue; }
            if (!s.spirv.empty()) work.push_back({entry.path().stem().string() + ".st", std::move(s.spirv)});
        }
    if (hash_names) {
        std::vector<Job> named;
        std::set<std::string> seen;
        for (auto& job : work) {
            char hex[17];
            nwii::nx::hex16(nwii::nx::fnv1a64(std::span<const uint8_t>(
                                reinterpret_cast<const uint8_t*>(job.spirv.data()), job.spirv.size() * 4)),
                            hex);
            if (!seen.insert(hex).second) continue;
            named.push_back({hex, std::move(job.spirv)});
        }
        work = std::move(named);
    }
    std::cerr << "nx_dksh_build: " << work.size() << " stages, " << unreadable << " unreadable records\n";

    std::mutex report_mutex;
    std::ofstream report(out / "report.tsv");
    report << "key\tstage\tglsl\tuam\tdksh_bytes\tnote\n";
    std::atomic<size_t> next{0}, glsl_ok{0}, uam_ok{0};
    std::atomic<uint64_t> dksh_bytes{0};
    auto worker = [&] {
        for (size_t i; (i = next.fetch_add(1)) < work.size();) {
            const Job& job = work[i];
            const auto conv = nwii::nx::spirv_to_deko_glsl(job.spirv);
            std::string uam_state = "-", note = conv.error;
            uint64_t bytes = 0;
            const char* stage = nwii::nx::uam_stage_name(conv.stage);
            if (conv.ok) {
                ++glsl_ok;
                const fs::path glsl = out / (job.key + "." + stage + ".glsl");
                const fs::path dksh = out / (job.key + "." + stage + ".dksh");
                const fs::path log = out / (job.key + "." + stage + ".uam.txt");
                std::ofstream(glsl) << conv.glsl;
                const std::string cmd = "'" + uam + "' -s " + stage + " -o '" + dksh.string() + "' '" +
                                        glsl.string() + "' > '" + log.string() + "' 2>&1";
                if (std::system(cmd.c_str()) == 0 && fs::exists(dksh)) {
                    ++uam_ok;
                    bytes = fs::file_size(dksh);
                    dksh_bytes += bytes;
                    uam_state = "ok";
                    fs::remove(log);
                } else {
                    uam_state = "fail";
                    note = first_line(log);
                }
            }
            std::lock_guard lock(report_mutex);
            report << job.key << '\t' << (stage ? stage : "?") << '\t' << (conv.ok ? "ok" : "fail") << '\t'
                   << uam_state << '\t' << bytes << '\t' << note << '\n';
        }
    };
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < (jobs ? jobs : 1); ++t) threads.emplace_back(worker);
    for (auto& t : threads) t.join();
    std::printf("nx_dksh_build: stages=%zu glsl_ok=%zu uam_ok=%zu dksh_total=%.1f MB\n", work.size(),
                glsl_ok.load(), uam_ok.load(), dksh_bytes.load() / 1e6);
    return uam_ok == work.size() ? 0 : 1;
}
