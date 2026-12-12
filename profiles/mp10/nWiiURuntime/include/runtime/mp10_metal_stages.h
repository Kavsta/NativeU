#pragma once

#include "runtime/latte_shader.h"
#include "runtime/mp10_cutout.h"
#include "runtime/msl_convert.h"

#include <SDL3/SDL.h>
#include <zlib.h>
#include <algorithm>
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
            if (journal_) queue_cutouts();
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
        // Only retain predicted variants that were actually requested.
        // The journal and the prediction set are owned by the render thread.
        if (!background && !vertex && !predicted_.empty() &&
            predicted_.erase(header(flags, glsl))) record(flags, glsl);
        const auto key = std::pair{flags, words};
        {
            std::lock_guard guard(lock_);
            if (auto it = cache_.find(key); it != cache_.end()) {
                if (!background) ++hits_;
                return it->second;
            }
        }
        const auto start = std::getenv("NWIIU_SWAP_TIMINGS") ? SDL_GetTicksNS() : 0;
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
        if (start && !background) {
            std::fprintf(stderr, "MP10-LIVE flags=%u ms=%.3f\n", flags,
                         (SDL_GetTicksNS() - start) / 1e6);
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

    // The earlier renderer recorded these Mushroom Park shaders before it
    // implemented alpha testing. Each hint pairs two journal headers from
    // the same draw and specifies the GX2 comparison (7 for no color export).
    // No shader text is shipped. Only the user's validated sources are used.
    // Hints affect compilation order only. Draws still match exact SPIR-V.
    void queue_cutouts() {
        struct Hint { Header original, variant; uint32_t compare; };
        static constexpr Hint hints[] = {
            {{13, 11140, 0x250b9af1u}, {13, 11200, 0x6fff8154u}, 6},
            {{25, 15805, 0xad1369cau}, {25, 15865, 0x85e290b2u}, 6},
            {{29, 19683, 0x56445c6bu}, {29, 19743, 0xa0d583bfu}, 6},
            {{ 9,  4165, 0xeff492e3u}, { 9,  4225, 0x25865d4fu}, 6},
            {{ 9,  4165, 0x337f318du}, { 9,  4225, 0xcd52db11u}, 6},
            {{ 9, 10237, 0xe5cf5dddu}, { 9, 10297, 0xd1088ce5u}, 6},
            {{13, 11170, 0xaa3fa79au}, {13, 11230, 0x3035ad58u}, 6},
            {{17, 11995, 0x1e5a70a2u}, {17, 12055, 0x486916f2u}, 6},
            {{21, 11355, 0xe8418126u}, {21, 11415, 0x4c57c53eu}, 6},
            {{ 4,  5675, 0x845a0104u}, { 4,  5734, 0x3617ba58u}, 4},
            {{ 9, 10237, 0xd72b4b38u}, { 9, 10297, 0x52457ea3u}, 6},
            {{21, 15394, 0x2a533b19u}, {21, 15454, 0x011c650bu}, 6},
            {{13, 11239, 0x53b82b2eu}, {13, 11299, 0x728d0bd5u}, 6},
            {{17, 10777, 0xd0aae0d1u}, {17, 10837, 0x565a6407u}, 6},
            {{ 1,  2128, 0x0f04e079u}, { 1,  2143, 0xab3f1f9eu}, 7},
        };
        // Journals retain first-use order. Bring each variant up to its
        // base shader, including upgrades recorded at the end on a prior run.
        for (size_t i = 0; i < pending_.size(); ++i) {
            const auto& [flags, source] = pending_[i];
            if (flags & 2u) continue;
            const auto h = header(flags, source);
            for (const auto& hint : hints) {
                if (hint.original != h) continue;
                const auto next = pending_.begin() + i + 1;
                if (known_.contains(hint.variant)) {
                    const auto hit = std::find_if(next, pending_.end(), [&](const auto& item) {
                        return item.first == hint.variant[0] && item.second.size() == hint.variant[1] &&
                               header(item.first, item.second) == hint.variant;
                    });
                    if (hit != pending_.end()) std::rotate(next, hit, hit + 1);
                } else if (pending_.size() < max_entries) {
                    auto variant = mp10_cutout_source(source, hint.compare);
                    if (header(flags, variant) != hint.variant) break;
                    predicted_.insert(hint.variant);
                    pending_.emplace(next, h[0], std::move(variant));
                }
                break;
            }
        }
        if (!predicted_.empty() && std::getenv("NWIIU_SWAP_TIMINGS"))
            std::fprintf(stderr, "MP10-CUTOUT queued=%zu\n", predicted_.size());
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
    std::set<Header> known_, predicted_;
    size_t bytes_{}, hits_{}, live_{}, warmed_{}, failed_{};
    std::atomic<bool> stopping_{false};
    std::thread worker_;
};
} // namespace nwii::runtime
