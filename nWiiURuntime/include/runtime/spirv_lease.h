#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace nwii::runtime::spirvlease {

// nxm4 (Switch host heap): a translation's SPIR-V is only needed while a pipeline is built; the renderer keeps
// every translation for the metadata (inputs, sampler slots) for the whole run, which pinned ~330 MiB of
// SPIR-V on the console. A Lease reloads the SPIR-V from the disk cache when it was released, and releases it
// again when the build ends, but only for a translation whose tr/ record exists on disk (so a reload cannot
// fail) and that carries a cache key. Everything else is left alone. One process-wide recursive mutex serialises
// leases (prewarm workers and the render thread can build pipelines from the same translation).
//
// T needs vertex_spirv / fragment_spirv (std::vector<uint32_t>) and std::array<uint64_t,2> cache_key.
// Load(key, T& out) -> bool fills `out` from the cache; Exists(key) -> bool.
inline std::recursive_mutex& mutex() {
    static std::recursive_mutex m;
    return m;
}

// Drops the SPIR-V (and diagnostic GLSL) of a translation that can be reloaded from the disk cache. Returns true
// when it did. Used where a translation enters the renderer's memos: nothing reads the words until a pipeline
// is built, and a Lease reloads them then.
template <class T, class Exists>
bool make_lean(T& t, Exists&& exists) {
    if (t.cache_key[0] == 0 && t.cache_key[1] == 0) return false;
    if (t.vertex_spirv.empty() && t.fragment_spirv.empty()) return false;
    if (!exists(t.cache_key)) return false;
    std::vector<uint32_t>().swap(t.vertex_spirv);
    std::vector<uint32_t>().swap(t.fragment_spirv);
    t.vertex_glsl = std::string();
    t.fragment_glsl = std::string();
    return true;
}

template <class T, class Load, class Exists>
class Lease {
public:
    Lease(const T& t, Load load, Exists exists, bool enabled)
        : t_(const_cast<T&>(t)), exists_(std::move(exists)) {
        if (!enabled || (t.cache_key[0] == 0 && t.cache_key[1] == 0)) return;
        lock_ = std::unique_lock(mutex());
        active_ = true;
        if (t_.vertex_spirv.empty() || t_.fragment_spirv.empty()) {
            T tmp;
            if (!load(t_.cache_key, tmp) || tmp.vertex_spirv.empty() || tmp.fragment_spirv.empty()) {
                active_ = false;
                lock_.unlock();
                throw std::runtime_error("spirv lease: translation SPIR-V could not be reloaded");
            }
            t_.vertex_spirv = std::move(tmp.vertex_spirv);
            t_.fragment_spirv = std::move(tmp.fragment_spirv);
            ++reloads;
        }
    }
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    ~Lease() {
        if (!active_) return;
        if (exists_(t_.cache_key)) {
            std::vector<uint32_t>().swap(t_.vertex_spirv);
            std::vector<uint32_t>().swap(t_.fragment_spirv);
            ++releases;
        }
    }
    static inline uint64_t reloads = 0, releases = 0;  // diagnostics / tests (guarded by the mutex)

private:
    T& t_;
    Exists exists_;
    std::unique_lock<std::recursive_mutex> lock_;
    bool active_{false};
};

template <class T, class Load, class Exists>
Lease(const T&, Load, Exists, bool) -> Lease<T, Load, Exists>;

}  // namespace nwii::runtime::spirvlease
