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
#include "runtime/msl_convert.h"
#include "runtime/shader_cache.h"
#include "runtime/zcache.h"
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;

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
std::span<const uint8_t> payload_of(const std::vector<uint8_t>& file, const fs::path& path, uint32_t magic) {
    using namespace nwii::runtime::shcache;
    constexpr size_t kHeader = 40;
    if (file.size() < kHeader) return {};
    uint32_t tag, version;
    ShaderKey key;
    uint64_t size, checksum;
    std::memcpy(&tag, file.data(), 4);
    std::memcpy(&version, file.data() + 4, 4);
    std::memcpy(&key.lo, file.data() + 8, 8);
    std::memcpy(&key.hi, file.data() + 16, 8);
    std::memcpy(&size, file.data() + 24, 8);
    std::memcpy(&checksum, file.data() + 32, 8);
    if (tag != magic || version != kFormatVersion || key.hex() != path.stem().string() ||
        size != file.size() - kHeader || fnv64(file.data() + kHeader, size) != checksum) return {};
    return std::span<const uint8_t>(file).subspan(kHeader);
}

bool valid_dksh(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    char sig[4];
    return f.read(sig, 4) && std::memcmp(sig, "DKSH", 4) == 0 && fs::file_size(path) > 16;
}

// Pass the compiler and filenames as argv, including paths with quotes or spaces.
bool run_uam(const std::string& uam, const char* stage, const fs::path& dksh, const fs::path& glsl, const fs::path& log) {
    const auto tmp = dksh.string() + ".tmp";
    fs::remove(tmp);
    std::string args[]{uam, "-s", stage, "-o", tmp, glsl.string()};
    char* argv[]{args[0].data(), args[1].data(), args[2].data(), args[3].data(), args[4].data(), args[5].data(), nullptr};
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions)) return false;
    pid_t pid;
    const bool launched = !posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, log.c_str(),
                                                            O_CREAT | O_WRONLY | O_TRUNC, 0600) &&
                          !posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO) &&
                          !posix_spawnp(&pid, uam.c_str(), &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    int status = 0;
    pid_t done = -1;
    if (launched) do { done = waitpid(pid, &status, 0); } while (done < 0 && errno == EINTR);
    if (done > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && valid_dksh(tmp)) {
        fs::rename(tmp, dksh);
        return true;
    }
    fs::remove(tmp);
    return false;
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
        std::cerr << "usage: nx_dksh_build <cache dir> <out dir> [uam] [jobs]\n"
                     "       nx_dksh_build [--variants] --hash <cache dir> <out dir> [uam] [jobs]\n"
                     "       nx_dksh_build [--variants] --spv <spv dir> <out dir> [uam] [jobs]\n"
                     "       nx_dksh_build [--variants] --glsl <glsl dir> <spv out dir> <out dir> [uam] [jobs]\n";
        return 2;
    }
    // Optional offline expansion of the exact post-translation variants used
    // by WiiUGpu. On Horizon there is no runtime compiler to catch a new hash.
    const bool variants = std::strcmp(argv[1], "--variants") == 0;
    if (variants) {
        if (argc < 5 || (std::strcmp(argv[2], "--hash") && std::strcmp(argv[2], "--spv") &&
                         std::strcmp(argv[2], "--glsl"))) return 2;
        ++argv;
        --argc;
    }
    // --hash <cache dir> <out>: the cache's tr/st SPIR-V, named by SPIR-V hash (what the Switch SDL_GPU shim
    // loads) instead of by cache key, duplicates built once.
    const bool hash_names = std::strcmp(argv[1], "--hash") == 0;
    if (hash_names) {
        if (argc < 4) return 2;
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
    const int jobs = argc > 4 ? std::atoi(argv[4]) : 4;
    if (jobs < 1 || jobs > 64 || !fs::is_directory(cache)) return 2;
    fs::create_directories(out);

    std::vector<Job> work;
    size_t unreadable = 0;
    if (spv_mode) {
        for (const auto& entry : fs::directory_iterator(cache)) {
            if (entry.path().extension() != ".spv") continue;
            const std::string stem = entry.path().stem().string();  // <hash>.<stage>
            const std::string hash = stem.substr(0, stem.find('.'));
            const std::string stage = stem.substr(stem.find('.') + 1);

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
            std::ofstream spv(glsl_spv_out / (key + ".spv"), std::ios::binary);
            spv.write(reinterpret_cast<const char*>(words.data()), std::streamsize(words.size() * 4));
            spv.close();
            if (!spv) { ++failed; continue; }
            char hex[17];
            nwii::nx::hex16(nwii::nx::fnv1a64(std::span<const uint8_t>(
                                reinterpret_cast<const uint8_t*>(words.data()), words.size() * 4)),
                            hex);

            work.push_back({hex, std::move(words)});
        }
        unreadable += failed;
        std::cerr << "nx_dksh_build --glsl: " << failed << " GLSL failed to compile\n";
    }
    if (!spv_mode && !glsl_mode && fs::exists(cache / "tr"))
        for (const auto& entry : fs::directory_iterator(cache / "tr")) {
            if (entry.path().extension() != ".nwtr") continue;
            nwii::runtime::LatteTranslation t;
            std::vector<uint8_t> bytes;
            if (!nwii::runtime::zcache::read_entry(cache, entry.path(), bytes) ||
                !nwii::runtime::shcache::deserialize_translation(payload_of(bytes, entry.path(), 0x43535754u), t)) { ++unreadable; continue; }
            const std::string key = entry.path().stem().string();
            if (!t.vertex_spirv.empty()) work.push_back({key + ".tr.vs", std::move(t.vertex_spirv)});
            if (!t.fragment_spirv.empty()) work.push_back({key + ".tr.ps", std::move(t.fragment_spirv)});
        }
    if (!spv_mode && !glsl_mode && fs::exists(cache / "st"))
        for (const auto& entry : fs::directory_iterator(cache / "st")) {
            if (entry.path().extension() != ".nwst") continue;
            nwii::runtime::LatteStage s;
            std::vector<uint8_t> bytes;
            if (!nwii::runtime::zcache::read_entry(cache, entry.path(), bytes) ||
                !nwii::runtime::shcache::deserialize_stage(payload_of(bytes, entry.path(), 0x54535357u), s)) { ++unreadable; continue; }
            if (!s.spirv.empty()) work.push_back({entry.path().stem().string() + ".st", std::move(s.spirv)});
        }
    if (variants) {
        using namespace nwii::runtime;
        std::vector<Job> extra;
        for (const auto& job : work) {
            const auto& words = job.spirv;
            bool fragment = false;
            for (size_t i = 5; i < words.size();) {
                const size_t n = words[i] >> 16;
                if (!n || n > words.size() - i) break;
                if ((words[i] & 65535u) == 15 && n >= 4 && words[i + 1] == 4) {
                    fragment = true; // OpEntryPoint Fragment
                    break;
                }
                i += n;
            }
            if (!fragment) continue;
            auto add_alpha = [&](const auto& input) {
                for (bool on : {false, true}) {
                    auto folded = msl::fold_alpha_test(input, on, kLatteAlphaFoldSpecId);
                    if (folded != input) extra.push_back({{}, std::move(folded)});
                }
            };
            add_alpha(words);
            if (msl::fragdepth_is_fragcoord_z_only(words)) {
                auto stripped = msl::strip_injected_fragdepth(words);
                if (stripped != words) {
                    add_alpha(stripped);
                    extra.push_back({{}, std::move(stripped)});
                }
            }
        }
        for (auto& job : extra) work.push_back(std::move(job));
    }
    if (hash_names || spv_mode || glsl_mode) {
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
                std::ofstream source(glsl);
                source << conv.glsl;
                source.close();
                if (source && stage && ((spv_mode || glsl_mode) && valid_dksh(dksh) ||
                                        run_uam(uam, stage, dksh, glsl, log))) {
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
    report.close();
    return report && unreadable == 0 && !work.empty() && uam_ok == work.size() ? 0 : 1;
}
