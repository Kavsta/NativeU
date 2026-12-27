// Offline shader cache prepare: replays the pipeline journal of a cache
// directory without running the game. Every journal entry's translation is
// loaded or (re)built from its source blob into the disk cache; with --gpu the
// GPU pipelines are created too (warms the driver's own shader cache).
//
//   nwiiu_shader_prepare [--cache DIR] [--threads N] [--gpu] [--max-s N]
//
// DIR defaults to the runtime's default (NWIIU_SHADER_CACHE_DIR, else
// $HOME/.cache/nwiiu/shaders/<NWIIU_SHADER_PROFILE|default>).
#include "runtime/compile_progress.h"
#include "runtime/env_profile.h"
#include "runtime/shader_cache.h"
#include "runtime/title_config.h"
#include "runtime/wiiu_gpu.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

int main(int argc, char** argv) {
    using namespace nwii::runtime;
    // nxspeed2: apply NWIIU_PROFILE (+ the NWIIU_TITLE_CONFIG shader list) as the game binary's constructor does
    // (gx2_runtime.cpp is not linked into this tool). Without it the pipeline gates (NWIIU_RASTER_STATE /
    // NWIIU_RT_FORMATS) and translator words of the profile are unset and the journal filter keeps almost nothing.
    if (const char* profile = std::getenv("NWIIU_PROFILE"); profile != nullptr && profile[0] != '\0') {
        const size_t set = envprofile::apply(
            profile, [](const char* k) { return std::getenv(k); },
            [](const char* k, const char* v) { setenv(k, v, 0); });
        std::fprintf(stderr, "ENV-PROFILE name=%s source=%s set=%zu\n", profile,
                     envprofile::describe(profile).c_str(), set);
    }
    titlecfg::apply_env();
    std::filesystem::path dir = shcache::ShaderCache::default_dir();
    unsigned threads = 0;
    uint64_t max_ms = 0;
    bool gpu = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--cache" && i + 1 < argc) {
            dir = argv[++i];
        } else if (a == "--threads" && i + 1 < argc) {
            threads = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
        } else if (a == "--max-s" && i + 1 < argc) {
            max_ms = std::strtoull(argv[++i], nullptr, 10) * 1000;
        } else if (a == "--gpu") {
            gpu = true;
        } else {
            std::fprintf(stderr,
                         "usage: nwiiu_shader_prepare [--cache DIR] [--threads N] "
                         "[--gpu] [--max-s N]\n");
            return 2;
        }
    }
    shcache::ShaderCache cache(dir, shcache::build_stamp());
    std::unique_ptr<WiiUGpu> device;
    if (gpu) {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            std::fprintf(stderr, "SDL_Init video failed: %s\n", SDL_GetError());
            return 3;
        }
        try {
            device = std::make_unique<WiiUGpu>();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "no GPU device: %s\n", e.what());
            return 3;
        }
    }
    const auto start = std::chrono::steady_clock::now();
    shcache::BuildFn build;
    if (device) {
        build = [&](const shcache::PipelineRecord& r, const LatteTranslation& t) {
            return device->prewarm_pipeline(r, t);
        };
    }
    auto job = cache.prewarm_async(build, threads, max_ms);
    while (!job->done()) {
        const auto s = progress::read();
        std::fprintf(stderr, "\rcompiling shaders %llu/%llu",
                     static_cast<unsigned long long>(s.replay_done),
                     static_cast<unsigned long long>(s.replay_total));
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    const auto r = job->wait();
    const double secs = std::chrono::duration<double>(
                            std::chrono::steady_clock::now() - start).count();
    std::printf("prepare: dir=%s entries=%llu built=%llu skipped=%llu "
                "failed=%llu gpu=%d secs=%.2f\n",
                dir.c_str(), static_cast<unsigned long long>(r.entries),
                static_cast<unsigned long long>(r.built),
                static_cast<unsigned long long>(r.skipped),
                static_cast<unsigned long long>(r.failed), gpu ? 1 : 0, secs);
    return r.failed == 0 ? 0 : 1;
}
