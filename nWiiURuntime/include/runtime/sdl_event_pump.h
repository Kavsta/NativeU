#pragma once

#include <SDL3/SDL.h>
#include <atomic>
#include <cstdint>
#include <cstdlib>

namespace nwii::runtime {

// A CPU budget can expire several times per frame. Only coalesce redundant
// native event pumps. Queued SDL events and the first poll after every swap
// always run. No frame dependency during loads or when presentation stops.
class SdlEventPump {
    const bool coalesce_;
    std::atomic<bool> new_frame_{true};
    uint64_t last_ns_{}; // SDL main thread only

    static bool configured() {
        const auto* value = std::getenv("NWIIU_EVENT_COALESCE");
        return value && *value && *value != '0';
    }

public:
    explicit SdlEventPump(bool coalesce = configured()) : coalesce_(coalesce) {}
    void presented() { new_frame_.store(true, std::memory_order_relaxed); }

    template<class Pending>
    bool due(uint64_t now, Pending pending) {
        if (!coalesce_) return true;
        if (!new_frame_.exchange(false, std::memory_order_relaxed) &&
            now - last_ns_ < 2'000'000 && !pending()) return false;
        last_ns_ = now;
        return true;
    }

    bool due() {
        return !coalesce_ || due(SDL_GetTicksNS(), [] {
            return SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        });
    }
};

} // namespace nwii::runtime
