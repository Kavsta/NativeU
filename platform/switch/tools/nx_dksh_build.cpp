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
// nxshpack: --opt / --fastmul / --early-z=measure (anywhere on the line) build variant DKSH under the SAME names
// (shader_variant.h). A variant that fails spirv-val, spirv-cross or uam falls back to the plain build and says so
// in report.tsv (columns: maxwell instructions = code bytes / 8 and per-warp scratch, before and after).
// nxuamzw: --mulz = exact Latte multiply: latte_mul0 stays in the SPIR-V and uam (our fork, `-z latte`) emits
// FMUL/FFMA.FMZ for it; needs that uam (stock uam rejects -z: every such stage falls back). Report column mulz_hits
// = call sites uam matched (compare with the helper's call count in the .glsl).
// nxpredgate: --pred-table writes <out>/pred_table.tsv (uniform-only predicates per fragment DKSH, for
// NWIIU_NX_PRED_CENSUS; `nxpak pack` turns it into meta/pred_table) and report column upred = uniform-only / all
// predicates. Hash-named stages only (--hash / --spv); a second run into the same <out> merges its lines.
// --tex-gate moves texture fetches into the uniform-masked block that reads them (shader_preds.h), before --opt;
// report column gated = moved / sites (a note says why a shader was left alone).
// nxhwalpha: --alpha-strip=measure removes the translator's alpha-test block from every fragment shader with exactly
// one (then the --opt passes run), same names; measurement only (no alpha test at all on the console).
// --alpha-hw does the same and appends "<hash>\t<at offset>\t<native kill>" per removed shader to
// <out>/alpha_hw.tsv; nxpak pack turns that file into meta/alpha_hw, which NWIIU_NX_HW_ALPHA needs (and without
// which the console refuses the pack). Report columns astrip (1 = block removed) and alpha_matches.
// nxalphafold: --alpha-fold ALSO writes <name>.af.frag.dksh for every fragment shader whose one alpha-test branch
// (`at.x > 0.5`) folds away to a shader with no discard and no depth output (early_fragment_tests added); the
// plain DKSH stays byte-identical. Report columns af (1 = variant written), af_insns, af_note (why not).
// --only=<file>: only the jobs whose key (the hash in --hash / --spv mode) is listed, one per line (text after the
// first '.' ignored, so a list of DKSH names works).
// --pred-variants=<file> (item 1): lines "<hash16> <bits>" (bits as in the nxpred: census, table order). For each,
// one more fragment DKSH <hash16>.p<bits>.frag.dksh with those predicates fixed (same other options), listed in
// <out>/pred_variants.tsv (`nxpak pack` -> meta/pred_variants). A variant that falls back is not written.
// nxrswview: --litmul (plain multiply where one operand is a non-zero literal, column litmul) and --rsw-fold
// (latte_rsw() returns its texel; writes <out>/rsw_fold.marker for the packer, column rsw), shader_variant.h.
// nxmaskmerge: --mask-merge (needs --opt; mask_merge.h) merges selections on the same mask in the optimised fragment
// text and re-optimises; kept only when it compiles and is smaller. Columns merged_ifs, mm_moved, mm_insns_before
// (unmerged variant), mm_note. Also applies to the --alpha-fold variants. --class-report adds columns cls_insns,
// cls_mov, cls_flow (Maxwell instructions without schedule words, moves / selects, SSY / SYNC / BRA / BRK / PBK /
// PCNT / CONT) of the written DKSH and prints the totals per stage.
#include "dk_glsl.h"
#include "shader_variant.h"
#include "mask_merge.h"
#include "runtime/dksh_info.h"
#include "runtime/shader_optimizer.h"
#include "../include/nx/code_hash.h"  // not the include dir: it holds the Switch shaderc stand-in
#include "runtime/latte_shader.h"
#include "runtime/nxpak.h"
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

#include <array>
#include <atomic>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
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
bool run_uam(const std::string& uam, const char* stage, const fs::path& dksh, const fs::path& glsl, const fs::path& log, bool mulz) {
    const auto tmp = dksh.string() + ".tmp";
    fs::remove(tmp);
    std::vector<std::string> args{uam, "-s", stage};
    if (mulz) args.insert(args.end(), {"-z", "latte"});
    args.insert(args.end(), {"-o", tmp, glsl.string()});
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    std::vector<char*> env;
    char stats[] = "UAM_MULZ_STATS=1";
    if (mulz) {
        for (auto v = environ; *v; ++v)
            if (std::strncmp(*v, "UAM_MULZ_STATS=", 15) != 0) env.push_back(*v);
        env.push_back(stats);
        env.push_back(nullptr);
    }
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions)) return false;
    pid_t pid;
    const bool launched = !posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, log.c_str(),
                                                            O_CREAT | O_WRONLY | O_TRUNC, 0600) &&
                          !posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO) &&
                          !posix_spawnp(&pid, uam.c_str(), &actions, nullptr, argv.data(), mulz ? env.data() : environ);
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

// "uam mulz: N latte_mul0 -> FMUL.FMZ" (our uam with UAM_MULZ_STATS=1) -> N; 0 when absent.
static unsigned mulz_hits_of(const fs::path& log) {
    const auto bytes = read_all(log);
    const std::string text(bytes.begin(), bytes.end());
    const size_t at = text.find("uam mulz: ");
    return at == std::string::npos ? 0u : unsigned(std::strtoul(text.c_str() + at + 10, nullptr, 10));
}

int main(int argc, char** argv) {
    nwii::nx::VariantOptions variant;
    std::string only_file;  // --only=<file>: build only the jobs whose key (hash in --hash mode) is listed
    std::string variants_file;
    bool class_report = false;
    {
        int kept = 1;
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--opt") variant.opt = true;
            else if (a == "--fastmul") variant.fastmul = true;
            else if (a == "--early-z=measure") variant.early_z = true;
            else if (a == "--mulz") variant.mulz = true;
            else if (a == "--tex-gate") variant.tex_gate = true;
            else if (a == "--pred-table") variant.pred_table = true;
            else if (a == "--alpha-strip=measure") variant.alpha_strip = true;
            else if (a == "--alpha-hw") variant.alpha_hw = true;
            else if (a == "--alpha-fold") variant.alpha_fold = true;
            else if (a.rfind("--only=", 0) == 0) only_file = a.substr(7);
            else if (a.rfind("--pred-variants=", 0) == 0) variants_file = a.substr(16);
            else if (a == "--litmul") variant.litmul = true;
            else if (a == "--rsw-fold") variant.rsw_fold = true;
            else if (a == "--mask-merge") variant.mask_merge = true;
            else if (a == "--class-report") class_report = true;
            else argv[kept++] = argv[i];
        }
        argc = kept;
    }
    if (variant.mask_merge && !variant.opt) {
        std::cerr << "nx_dksh_build: --mask-merge works on the optimised text: add --opt\n";
        return 2;
    }
    if (variant.alpha_strip && variant.alpha_hw) {
        std::cerr << "nx_dksh_build: --alpha-strip=measure and --alpha-hw exclude each other\n";
        return 2;
    }
    if ((variant.opt || variant.alpha_strip || variant.alpha_hw || variant.alpha_fold) && !nwii::runtime::spirvopt::available()) {
        std::cerr << "nx_dksh_build: --opt / --alpha-strip / --alpha-hw / --alpha-fold need a build with SPIRV-Tools\n";
        return 2;
    }
    std::map<std::string, std::vector<std::string>> wanted;  // --pred-variants: hash -> bits
    if (!variants_file.empty()) {
        std::ifstream in(variants_file);
        if (!in) {
            std::cerr << "nx_dksh_build: cannot read " << variants_file << "\n";
            return 2;
        }
        std::string h, b;
        while (in >> h >> b) wanted[h].push_back(b);
        variant.pred_table = true;
    }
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
    if (variant.alpha_hw && !hash_names && !spv_mode && !glsl_mode) {
        std::cerr << "nx_dksh_build: --alpha-hw needs hash names (--hash / --spv / --glsl): the console looks shaders "
                     "up by SPIR-V hash\n";
        return 2;
    }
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
    // nxrswview: the packer turns this into meta/rsw_fold (copy it along with the DKSH)
    if (variant.rsw_fold) std::ofstream(out / nwii::runtime::nxpak::kRswFoldMarker) << "1\n";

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
    if (!only_file.empty()) {
        std::set<std::string> keep;
        std::ifstream in(only_file);
        for (std::string line; std::getline(in, line);)
            if (!line.empty()) keep.insert(line.substr(0, line.find('.')));
        std::vector<Job> kept;
        for (auto& job : work)
            if (keep.count(job.key)) kept.push_back(std::move(job));
        work = std::move(kept);
    }
    std::cerr << "nx_dksh_build: " << work.size() << " stages, " << unreadable << " unreadable records\n";

    std::mutex report_mutex;
    std::ofstream report(out / "report.tsv");
    report << "key\tstage\tglsl\tuam\tdksh_bytes\tnote\tinsns_before\tinsns_after\tscratch_before\tscratch_after"
              "\tmul0\tearly_z\tfallback\tmulz_hits\tupred\tgated\tastrip\talpha_matches\taf\taf_insns\taf_note\tlitmul\trsw"
              "\tmerged_ifs\tmm_moved\tmm_insns_before\tmm_note\tcls_insns\tcls_mov\tcls_flow\taf_merged\n";
    std::string pred_lines;     // --pred-table, guarded by report_mutex
    std::string variant_lines;  // --pred-variants, guarded by report_mutex
    // nxhwalpha: appended (the --hash and --spv passes of one pack share the out dir)
    std::ofstream alpha_hw;
    size_t alpha_rows = 0;
    if (variant.alpha_hw) {
        const bool fresh = !fs::exists(out / "alpha_hw.tsv");
        alpha_hw.open(out / "alpha_hw.tsv", std::ios::app);
        if (fresh) alpha_hw << "# alpha_hw 1: <fragment DKSH hash>\t<byte offset of at in PsRegs>\t<native kill>\n";
    }
    std::atomic<size_t> next{0}, glsl_ok{0}, uam_ok{0}, fallbacks{0}, af_made{0}, af_frag{0};
    // --class-report / --mask-merge totals per stage (guarded by report_mutex): insns, moves, flow, merged stages
    std::map<std::string, std::array<uint64_t, 6>> totals;
    std::atomic<uint64_t> dksh_bytes{0};
    auto worker = [&] {
        for (size_t i; (i = next.fetch_add(1)) < work.size();) {
            const Job& job = work[i];
            // uam on a scratch name, so a failed or half-written compile never takes the final name
            unsigned step = 0;
            std::string uam_log;
            const auto compile = [&](const std::string& text, DkGlslStage stage, bool mulz) {
                nwii::nx::Built built;
                const std::string tag = job.key + "." + nwii::nx::uam_stage_name(stage) + "." + std::to_string(step++);
                const fs::path glsl = out / (tag + ".tmp.glsl"), dksh = out / (tag + ".tmp.dksh"),
                               log = out / (tag + ".tmp.log");
                std::ofstream source(glsl);
                source << text;
                source.close();
                if (source && run_uam(uam, nwii::nx::uam_stage_name(stage), dksh, glsl, log, mulz)) {
                    built.dksh = read_all(dksh);
                    built.ok = !built.dksh.empty();
                    if (mulz) built.mulz_hits = mulz_hits_of(log);
                }
                if (!built.ok) {
                    built.error = "uam: " + first_line(log);
                    const auto text_log = read_all(log);
                    uam_log.assign(text_log.begin(), text_log.end());
                }
                std::error_code ec;
                for (const auto& f : {glsl, dksh, log}) fs::remove(f, ec);
                return built;
            };
            const auto r = nwii::nx::build_variant(job.spirv, variant, nwii::runtime::spirvopt::optimize_fragment,
                                                   compile, nwii::nx::glsl_to_spirv_fragment);
            const char* stage = nwii::nx::uam_stage_name(r.stage);
            std::string uam_state = "-";
            uint64_t bytes = 0;
            namespace dk = nwii::runtime::dksh;
            dk::Info before, after;
            if (r.glsl_ok) {
                ++glsl_ok;
                const std::string name = job.key + "." + stage;
                std::ofstream(out / (name + ".glsl")) << r.glsl;
                if (r.ok) {
                    ++uam_ok;
                    bytes = r.dksh.size();
                    dksh_bytes += bytes;
                    uam_state = "ok";
                    std::ofstream(out / (name + ".dksh"), std::ios::binary)
                        .write(reinterpret_cast<const char*>(r.dksh.data()), std::streamsize(r.dksh.size()));
                    before = dk::parse(r.base.data(), r.base.size());
                    after = dk::parse(r.dksh.data(), r.dksh.size());
                } else {
                    uam_state = "fail";
                    std::ofstream(out / (name + ".uam.txt")) << uam_log;
                }
            }
            if (r.fallback) ++fallbacks;
            nwii::nx::AlphaFoldResult af;
            uint32_t af_insns = 0;
            if (variant.alpha_fold && r.ok && r.stage == DkGlslStage::fragment) {
                ++af_frag;
                af = nwii::nx::build_alpha_fold(job.spirv, variant, nwii::runtime::spirvopt::optimize_fragment,
                                                compile, nwii::nx::glsl_to_spirv_fragment);
                if (af.made) {
                    ++af_made;
                    const std::string name = nwii::nx::alpha_fold_name(job.key, stage);
                    std::ofstream(out / (name + ".glsl")) << af.glsl;
                    std::ofstream(out / (name + ".dksh"), std::ios::binary)
                        .write(reinterpret_cast<const char*>(af.dksh.data()), std::streamsize(af.dksh.size()));
                    af_insns = nwii::runtime::dksh::parse(af.dksh.data(), af.dksh.size()).code_size / 8;
                }
            }
            std::lock_guard lock(report_mutex);
            report << job.key << '\t' << (stage ? stage : "?") << '\t' << (r.glsl_ok ? "ok" : "fail") << '\t'
                   << uam_state << '\t' << bytes << '\t' << r.note << '\t' << before.code_size / 8 << '\t'
                   << after.code_size / 8 << '\t' << before.scratch << '\t' << after.scratch << '\t' << r.mul0 << '\t'
                   << r.early_z << '\t' << r.fallback << '\t' << r.mulz_hits << '\t' << r.preds.uniform.size() << '/'
                   << r.preds.preds << '\t' << r.gated << '/' << r.gate_sites << '\t'
                   << r.alpha_removed << '\t' << r.alpha_matches << '\t' << af.made << '\t' << af_insns << '\t'
                   << (af.made ? "-" : af.why.empty() ? "-" : af.why.substr(0, 120)) << '\t'
                   << r.litmul << '\t' << r.rsw;
            nwii::nx::ClassCount cls;
            if (r.ok) cls = nwii::nx::class_count(r.dksh.data(), r.dksh.size());
            report << '\t' << r.merged_ifs << '\t' << r.mm_moved << '\t' << r.mm_insns_before << '\t'
                   << (r.mm_note.empty() ? "-" : r.mm_note.substr(0, 120)) << '\t' << cls.insns << '\t' << cls.moves
                   << '\t' << cls.flow << '\t' << af.merged_ifs << '\n';
            if (r.ok && stage) {
                auto& t = totals[stage];
                t[0] += cls.insns;
                t[1] += cls.moves;
                t[2] += cls.flow;
                t[3] += r.merged_ifs ? 1 : 0;
                t[4] += r.merged_ifs;
                t[5] += r.mm_fallback ? 1 : 0;
            }
            const bool hash_key = job.key.size() == 16 && job.key.find_first_not_of("0123456789abcdef") == std::string::npos;
            if (variant.pred_table && hash_key && r.ok) pred_lines += nwii::nx::pred_table_lines(job.key, r.preds);
            if (variant.alpha_hw && r.ok && r.alpha_removed && r.alpha_at >= 0) {
                alpha_hw << job.key << '\t' << r.alpha_at << '\t' << (r.native_kill ? 1 : 0) << '\n';
                ++alpha_rows;
            }
            const auto want = wanted.find(job.key);
            if (want == wanted.end() || !r.ok || r.stage != DkGlslStage::fragment) continue;
            for (const auto& bits : want->second) {
                nwii::nx::VariantOptions vo = variant;
                vo.pred_bits = bits;
                report_mutex.unlock();
                const auto v = nwii::nx::build_variant(job.spirv, vo, nwii::runtime::spirvopt::optimize_fragment, compile,
                                                       nwii::nx::glsl_to_spirv_fragment);
                report_mutex.lock();
                const std::string name = job.key + ".p" + bits + ".frag";
                const auto vi = dk::parse(v.dksh.data(), v.dksh.size());
                report << job.key << ".p" << bits << "\tfrag\tok\t" << (v.ok && !v.fallback ? "ok" : "skip") << '\t'
                       << v.dksh.size() << '\t' << v.note << '\t' << before.code_size / 8 << '\t' << vi.code_size / 8
                       << '\t' << before.scratch << '\t' << vi.scratch << "\t0\t0\t" << v.fallback << "\t0\t"
                       << v.preds.uniform.size() << '/' << v.preds.preds << '\t' << v.gated << '/' << v.gate_sites << '\t'
                       << v.alpha_removed << '\t' << v.alpha_matches << "\t0\t0\t\t0\t0";
                const auto vc = nwii::nx::class_count(v.dksh.data(), v.dksh.size());
                report << '\t' << v.merged_ifs << '\t' << v.mm_moved << '\t' << v.mm_insns_before << '\t'
                       << (v.mm_note.empty() ? "-" : v.mm_note.substr(0, 120)) << '\t' << vc.insns << '\t' << vc.moves
                       << '\t' << vc.flow << "\t0\n";
                if (!v.ok || v.fallback) continue;
                std::ofstream(out / (name + ".dksh"), std::ios::binary)
                    .write(reinterpret_cast<const char*>(v.dksh.data()), std::streamsize(v.dksh.size()));
                std::ofstream(out / (name + ".glsl")) << v.glsl;
                variant_lines += job.key + "\t" + bits + "\n";
            }
        }
    };
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < (jobs ? jobs : 1); ++t) threads.emplace_back(worker);
    for (auto& t : threads) t.join();
    if (variant.pred_table) {
        // merge with the lines of an earlier run into the same dir (--hash then --spv), each line once, sorted
        std::set<std::string> lines;
        auto add = [&](const std::string& text) {
            size_t at = 0;
            while (at < text.size()) {
                size_t nl = text.find('\n', at);
                if (nl == std::string::npos) nl = text.size();
                if (nl > at && text[at] != '#') lines.insert(text.substr(at, nl - at));
                at = nl + 1;
            }
        };
        const auto old = read_all(out / "pred_table.tsv");
        add(std::string(old.begin(), old.end()));
        add(pred_lines);
        std::ofstream table(out / "pred_table.tsv", std::ios::trunc);
        for (const auto& l : lines) table << l << '\n';
        std::printf("nx_dksh_build: pred_table.tsv %zu lines\n", lines.size());
    }
    if (!variants_file.empty()) {
        std::set<std::string> lines;
        const auto old = read_all(out / "pred_variants.tsv");
        std::string text(old.begin(), old.end());
        text += variant_lines;
        size_t at = 0;
        while (at < text.size()) {
            size_t nl = text.find('\n', at);
            if (nl == std::string::npos) nl = text.size();
            if (nl > at) lines.insert(text.substr(at, nl - at));
            at = nl + 1;
        }
        std::ofstream vt(out / "pred_variants.tsv", std::ios::trunc);
        for (const auto& l : lines) vt << l << '\n';
        std::printf("nx_dksh_build: pred_variants.tsv %zu variants\n", lines.size());
    }
    std::printf("nx_dksh_build: stages=%zu glsl_ok=%zu uam_ok=%zu fallbacks=%zu dksh_total=%.1f MB\n", work.size(),
                glsl_ok.load(), uam_ok.load(), fallbacks.load(), dksh_bytes.load() / 1e6);
    if (variant.alpha_hw) std::printf("nx_dksh_build: alpha_hw rows=%zu\n", alpha_rows);
    if (class_report || variant.mask_merge)
        for (const auto& [st, t] : totals)
            std::printf("nx_dksh_build: class %s insns=%llu mov=%llu (%.1f%%) flow=%llu (%.1f%%) merged_stages=%llu "
                        "merged_ifs=%llu mm_fallbacks=%llu\n",
                        st.c_str(), (unsigned long long)t[0], (unsigned long long)t[1], t[0] ? 100.0 * t[1] / t[0] : 0.0,
                        (unsigned long long)t[2], t[0] ? 100.0 * t[2] / t[0] : 0.0, (unsigned long long)t[3],
                        (unsigned long long)t[4], (unsigned long long)t[5]);
    if (variant.alpha_fold)
        std::printf("nx_dksh_build: alpha-fold variants=%zu of %zu fragment shaders\n", af_made.load(), af_frag.load());
    report.close();
    return report && unreadable == 0 && !work.empty() && uam_ok == work.size() ? 0 : 1;
}
