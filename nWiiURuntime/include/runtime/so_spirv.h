#pragma once

// lock60c (2026-12-22) NWIIU_SO_SPIRV_LAZY=1|verify (default off): no shaderc compile of stream-out kernels
// on the render thread unless a GPU dispatch needs the SPIR-V.
//
// Every new stream-out kernel was translated to GLSL and compiled to SPIR-V (shaderc) in-line on the render
// thread, every run: 12 kernels at Yoshi's motorbike TIME'S UP scene = 228 + 351 ms frames (render-thread
// sampler, lock60c). With NWIIU_SO_CPU=1 the accepted kernels run on the CPU from the GLSL text and never
// use the SPIR-V. Mode 1: the kernel keeps only its text; the SPIR-V is produced when a GPU path first needs
// it (a rejected or refused CPU kernel, NWIIU_SO_CPU off), from the shader cache dir (<dir>/so/<key>.nwso,
// the full text stored and compared, so a hash collision is a miss) or by compiling and storing it.
// verify: compile in-line as before and compare with the stored file (counted), store when absent.
// Output identical: the same text gives the same SPIR-V words (compared in verify). Backend independent.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace nwii::runtime::sospirv {

inline int parse_mode(const char* v) {
    if (v == nullptr || v[0] == '\0' || std::strcmp(v, "0") == 0) return 0;
    return std::strcmp(v, "verify") == 0 ? 2 : 1;
}

inline uint64_t text_key(const std::string& text) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (const unsigned char c : text) { h ^= c; h *= 0x100000001b3ull; }
    return h ^ (static_cast<uint64_t>(text.size()) << 1);
}

inline std::string path_for(const std::string& dir, const std::string& text) {
    char name[40];
    std::snprintf(name, sizeof name, "%016llx.nwso", static_cast<unsigned long long>(text_key(text)));
    return (std::filesystem::path(dir) / "so" / name).string();
}

// File: "NWSO" u32 version(1) u64 text bytes, text, u32 words, words (host order).
inline bool load(const std::string& path, const std::string& text, std::vector<uint32_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    char magic[4];
    uint32_t version = 0, words = 0;
    uint64_t bytes = 0;
    if (!f.read(magic, 4) || std::memcmp(magic, "NWSO", 4) != 0) return false;
    if (!f.read(reinterpret_cast<char*>(&version), 4) || version != 1) return false;
    if (!f.read(reinterpret_cast<char*>(&bytes), 8) || bytes != text.size()) return false;
    std::string stored(bytes, '\0');
    if (!f.read(stored.data(), static_cast<std::streamsize>(bytes)) || stored != text) return false;
    if (!f.read(reinterpret_cast<char*>(&words), 4) || words == 0 || words > (64u << 20)) return false;
    std::vector<uint32_t> w(words);
    if (!f.read(reinterpret_cast<char*>(w.data()), static_cast<std::streamsize>(words) * 4)) return false;
    out = std::move(w);
    return true;
}

inline bool store(const std::string& path, const std::string& text, const std::vector<uint32_t>& spirv) {
    try {
        std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        const std::string tmp = path + ".tmp";
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            const uint32_t version = 1, words = static_cast<uint32_t>(spirv.size());
            const uint64_t bytes = text.size();
            f.write("NWSO", 4);
            f.write(reinterpret_cast<const char*>(&version), 4);
            f.write(reinterpret_cast<const char*>(&bytes), 8);
            f.write(text.data(), static_cast<std::streamsize>(text.size()));
            f.write(reinterpret_cast<const char*>(&words), 4);
            f.write(reinterpret_cast<const char*>(spirv.data()), static_cast<std::streamsize>(spirv.size()) * 4);
            if (!f) return false;
        }
        std::filesystem::rename(tmp, path);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

struct Stats {
    uint64_t lazy_skipped = 0, compiled = 0, disk_hits = 0, disk_stores = 0, verified = 0, mismatches = 0;
    uint64_t failed = 0;  // eatcrash: kernels whose late compile failed (NX: no offline SPIR-V in the pack)
};

// Mode 1: the SPIR-V for `text` from `dir` or compiled (and stored). dir "" = no disk.
inline std::vector<uint32_t> get(const std::string& text, const std::string& dir,
                                 const std::function<std::vector<uint32_t>(const std::string&)>& compile,
                                 Stats& stats) {
    std::vector<uint32_t> out;
    if (!dir.empty() && load(path_for(dir, text), text, out)) {
        ++stats.disk_hits;
        return out;
    }
    out = compile(text);
    ++stats.compiled;
    if (!dir.empty() && store(path_for(dir, text), text, out)) ++stats.disk_stores;
    return out;
}

// eatcrash (2026-12-26): the late compile for mode 1, never throws. The in-line path compiled inside translate's
// try (a failure became the kernel's error and the kernel was skipped); the late compile ran outside any try, so a
// failure (NX: the shaderc stand-in throws when the pack has no spv for the kernel) escaped the render thread ->
// std::terminate (card: crash when Yoshi gets eaten, a new CPU-rejected / refused stream-out kernel; rig b39 swap
// 3190 "Latte stream-out: nx: no offline SPIR-V for 42509d2b6f96bb91"). false = no SPIR-V: `error` holds the reason
// (kept, so a failed kernel is not recompiled on every job), stats.failed counts it; the caller skips the job.
inline bool ensure(std::vector<uint32_t>& spirv, std::string& error, const std::string& text, const std::string& dir,
                   const std::function<std::vector<uint32_t>(const std::string&)>& compile, Stats& stats) {
    if (!spirv.empty()) return true;
    if (!error.empty()) return false;
    try {
        spirv = get(text, dir, compile, stats);
    } catch (const std::exception& e) {
        spirv.clear();
        error = e.what();
    } catch (...) {
        spirv.clear();
        error = "stream-out SPIR-V compile failed";
    }
    if (spirv.empty() && error.empty()) error = "stream-out SPIR-V compile gave no words";
    if (!error.empty()) {
        ++stats.failed;
        return false;
    }
    return true;
}

// Verify: `compiled` (in-line result) against the stored file; stores it when there is none.
inline void verify(const std::string& text, const std::vector<uint32_t>& compiled, const std::string& dir,
                   Stats& stats) {
    if (dir.empty()) return;
    std::vector<uint32_t> stored;
    const std::string path = path_for(dir, text);
    if (load(path, text, stored)) {
        ++stats.verified;
        if (stored != compiled) ++stats.mismatches;
    } else if (store(path, text, compiled)) {
        ++stats.disk_stores;
    }
}

}  // namespace nwii::runtime::sospirv
