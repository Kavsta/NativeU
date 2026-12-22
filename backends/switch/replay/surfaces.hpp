#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>
#include <span>

namespace nativeu::replay {

// The caller serializes transitions. A submitted page stays immutable until
// the caller finishes its GPU fence and readback. Only one may be pending.
class SurfacePair {
public:
    using Page = std::vector<std::uint32_t>;

    explicit SurfacePair(std::size_t words) {
        require(words != 0);
        for (auto& p : pages_) p.resize(words);
    }
    SurfacePair(const SurfacePair&) = delete;
    SurfacePair& operator=(const SurfacePair&) = delete;

    std::span<std::uint32_t> acquire() {
        require(!active_);
        active_ = true;
        return pages_[next_];
    }

    std::span<const std::uint32_t> pending() const {
        require(queued_);
        return pages_[1 - next_];
    }

    // The next frame can be under construction when the prior proof retires.
    void verified() {
        require(queued_);
        queued_ = false;
    }

    void submit(bool deferred) {
        require(active_ && !queued_);
        active_ = false;
        queued_ = deferred;
        next_ = 1 - next_;
    }

    void complete() const { require(!active_ && !queued_); }

private:
    static void require(bool valid) {
        if (!valid) throw std::logic_error("invalid surface ownership transition");
    }
    std::array<Page, 2> pages_;
    unsigned next_ = 0;
    bool active_ = false;
    bool queued_ = false;
};

// Submit and flush GPU commands first. Only use independent host inputs
// inside work(). The fence exception takes precedence if both fail.
template<class Work, class Fence>
void while_in_flight(Work&& work, Fence&& finish) {
    try {
        work();
    } catch (...) {
        finish();
        throw;
    }
    finish();
}

} // namespace nativeu::replay
