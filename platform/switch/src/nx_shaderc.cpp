#include "nx/paths.h"
// nxm2: shaderc stand-in for Horizon (see include/shaderc/shaderc.hpp): GLSL -> offline-built SPIR-V by name.
#include <shaderc/shaderc.hpp>

#include "nx/code_hash.h"
#include "nx/nx_platform.h"

#include <sys/stat.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <set>
#include <string>

namespace shaderc {
namespace {
std::mutex g_mutex;
std::set<uint64_t> g_dumped;
std::atomic<uint64_t> g_hits{0}, g_misses{0};

char stage_letter(shaderc_shader_kind kind) {
    return kind == shaderc_glsl_vertex_shader ? 'v' : kind == shaderc_glsl_fragment_shader ? 'f' : 'c';
}
const char* stage_name(shaderc_shader_kind kind) {
    return kind == shaderc_glsl_vertex_shader ? "vert" : kind == shaderc_glsl_fragment_shader ? "frag" : "comp";
}
}  // namespace

SpvCompilationResult Compiler::CompileGlslToSpv(const std::string& source, shaderc_shader_kind kind,
                                                const char* name, const CompileOptions&) const {
    SpvCompilationResult r;
    const uint64_t key = nwii::nx::glsl_key(stage_letter(kind), source);
    char hex[17];
    nwii::nx::hex16(key, hex);
    const char* dir = std::getenv("NWIIU_NX_SPV_DIR");
    const std::string path = std::string(dir && dir[0] ? dir : NX_GAME_ROOT "/spv") + "/" + hex + ".spv";
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (size > 0 && size % 4 == 0) {
            r.words_.resize(size_t(size) / 4);
            if (std::fread(r.words_.data(), 4, r.words_.size(), f) == r.words_.size())
                r.status_ = shaderc_compilation_status_success;
        }
        std::fclose(f);
        if (r.status_ == shaderc_compilation_status_success) {
            ++g_hits;
            return r;
        }
    }
    const uint64_t misses = ++g_misses;
    {
        std::lock_guard lock(g_mutex);
        if (g_dumped.insert(key).second) {
            mkdir(NX_GAME_LOG "/glsl", 0777);
            const std::string out = std::string(NX_GAME_LOG "/glsl/") + hex + "." + stage_name(kind) + ".glsl";
            if (FILE* o = std::fopen(out.c_str(), "wb")) {
                std::fwrite(source.data(), 1, source.size(), o);
                std::fclose(o);
            }
            if (misses <= 10 || misses % 100 == 0)
                nwii::nx::log("nxshaderc: no SPIR-V for %s (%s, miss %llu), GLSL dumped", hex, name ? name : "?",
                              static_cast<unsigned long long>(misses));
        }
    }
    r.error_ = std::string("nx: no offline SPIR-V for ") + hex;
    return r;
}

}  // namespace shaderc
