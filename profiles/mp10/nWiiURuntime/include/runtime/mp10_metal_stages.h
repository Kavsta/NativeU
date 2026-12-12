#pragma once

#include "runtime/latte_shader.h"
#include "runtime/msl_convert.h"

#include <SDL3/SDL.h>
#include <zlib.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string_view>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <tuple>

namespace nwii::runtime {

// Keep Metal functions alive across pipelines with different blend/raster
// states. A local journal allows the *next* launch to prepare known stages.
// Only generated GLSL is persisted. All native objects belong to this device.
class Mp10MetalStages {
public:
    using Shader = std::shared_ptr<SDL_GPUShader>;

    void start(SDL_GPUDevice* device) {
        device_ = device;
        const char* setting = std::getenv("NWIIU_MP10_PREWARM");
        if (!setting || std::string_view(setting) != "1") return;
        try {
            std::filesystem::path path;
            const char* root = std::getenv("NWIIU_USER_DIR");
            if (root && *root) {
                path = std::filesystem::path(root) / "mp10-metal-v1";
            } else if (const char* home = std::getenv("HOME"); home && *home) {
                path = std::filesystem::path(home) / "Library/Caches/WiiURecompMac/mp10-metal-v1";
            } else return;
            std::filesystem::create_directories(path);
            const int fd = open((path / "stages.bin").c_str(),
                                O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
            if (fd < 0) return;
            struct stat st{};
            if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != getuid() ||
                st.st_nlink != 1 || st.st_size > static_cast<off_t>(max_bytes) ||
                flock(fd, LOCK_EX | LOCK_NB) || !(journal_ = fdopen(fd, "r+b"))) {
                close(fd);
                return; // another instance can still use its own in-memory cache
            }
            load(static_cast<size_t>(st.st_size));
            if (!pending_.empty()) worker_ = std::thread([this] { warm(); });
        } catch (const std::exception& e) {
            std::fprintf(stderr, "MP10 warmup disabled: %s\n", e.what());
            close_journal();
        }
    }

    void stop() {
        stopping_ = true;
        if (worker_.joinable()) worker_.join();
        if (device_ && std::getenv("NWIIU_SWAP_TIMINGS")) {
            std::fprintf(stderr, "MP10-STAGES hits=%zu live=%zu warm=%zu failed=%zu\n",
                         hits_, live_, warmed_, failed_);
        }
        close_journal();
        cache_.clear();
        device_ = nullptr;
    }
    ~Mp10MetalStages() { stop(); }

    Shader get(const std::vector<uint32_t>& words, const std::string& glsl,
               bool vertex, uint32_t samplers, bool depth, bool background = false) {
        const uint32_t flags = (samplers << 2) | (vertex ? 2u : 0u) | (depth ? 1u : 0u);
        const auto key = std::pair{flags, words};
        {
            std::lock_guard guard(lock_);
            if (auto it = cache_.find(key); it != cache_.end()) {
                if (!background) ++hits_;
                return it->second;
            }
        }
        const auto source = msl::spirv_to_msl(words, vertex ? msl::Stage::vertex :
                                              msl::Stage::fragment, samplers, depth);
        SDL_GPUShaderCreateInfo info{
            source.size() + 1, reinterpret_cast<const uint8_t*>(source.c_str()),
            "main0", SDL_GPU_SHADERFORMAT_MSL,
            vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT,
            samplers, 0, 0, 1, 0};
        auto* raw = SDL_CreateGPUShader(device_, &info);
        if (!raw) throw std::runtime_error(std::string("Metal shader: ") + SDL_GetError());
        Shader result(raw, [device = device_](auto* shader) { SDL_ReleaseGPUShader(device, shader); });
        {
            std::lock_guard guard(lock_);
            if (cache_.size() < max_entries) {
                result = cache_.try_emplace(key, result).first->second;
            }
        }
        if (background) {
            ++warmed_;
        } else {
            ++live_;
            record(flags, glsl);
        }
        return result;
    }

private:
    static constexpr size_t max_entries = 512, max_bytes = 16u << 20, max_source = 512u << 10;
    using Header = std::array<uint32_t, 3>; // flags, source length and checksum
    static Header header(uint32_t flags, const std::string& source) {
        const auto seed = crc32(0, reinterpret_cast<const Bytef*>(&flags), sizeof(flags));
        return {flags, static_cast<uint32_t>(source.size()),
                static_cast<uint32_t>(crc32(seed, reinterpret_cast<const Bytef*>(source.data()),
                                            static_cast<uInt>(source.size())))};
    }

    void close_journal() {
        if (journal_) std::fclose(journal_);
        journal_ = nullptr;
    }

    void load(size_t length) {
        while (bytes_ < length && known_.size() < max_entries) {
            Header h{};
            if (std::fread(h.data(), sizeof(h), 1, journal_) != 1 ||
                (h[0] >> 2) > 32 || !h[1] || h[1] > max_source ||
                bytes_ + sizeof(h) + h[1] > length) break;
            std::string source(h[1], '\0');
            if (std::fread(source.data(), 1, h[1], journal_) != h[1] ||
                h != header(h[0], source)) break;
            bytes_ += sizeof(h) + source.size();
            if (known_.insert(h).second) pending_.emplace_back(h[0], std::move(source));
        }
        // A partial record can follow a crash. Use the validated prefix
        // and leave the file untouched instead of appending past corruption.
        if (bytes_ != length || std::fseek(journal_, 0, SEEK_END)) close_journal();
    }

    void record(uint32_t flags, const std::string& source) {
        if (!journal_ || source.empty() || source.size() > max_source ||
            known_.size() >= max_entries || bytes_ + sizeof(Header) + source.size() > max_bytes) return;
        const auto h = header(flags, source);
        if (!known_.insert(h).second) return;
        if (std::fwrite(h.data(), sizeof(h), 1, journal_) != 1 ||
            std::fwrite(source.data(), 1, source.size(), journal_) != source.size() ||
            std::fflush(journal_)) close_journal();
        bytes_ += sizeof(h) + source.size();
    }

    void warm() noexcept {
        const auto start = SDL_GetTicksNS();
        for (const auto& [flags, source] : pending_) {
            if (stopping_) break;
            try {
                const bool vertex = flags & 2u;
                auto words = compile_latte_stage(source, vertex);
                if (stopping_) break;
                get(words, source, vertex, flags >> 2, flags & 1u, true);
            } catch (...) {
                ++failed_; // the live path remains authoritative
            }
        }
        pending_.clear();
        if (std::getenv("NWIIU_SWAP_TIMINGS"))
            std::fprintf(stderr, "MP10-WARM stages=%zu failed=%zu ms=%.1f\n",
                         warmed_, failed_, (SDL_GetTicksNS() - start) / 1e6);
    }

    SDL_GPUDevice* device_{};
    std::mutex lock_;
    std::map<std::pair<uint32_t, std::vector<uint32_t>>, Shader> cache_;
    std::FILE* journal_{};
    std::vector<std::pair<uint32_t, std::string>> pending_;
    std::set<Header> known_;
    size_t bytes_{}, hits_{}, live_{}, warmed_{}, failed_{};
    std::atomic<bool> stopping_{false};
    std::thread worker_;
};
} // namespace nwii::runtime
