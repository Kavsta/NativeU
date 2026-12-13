#pragma once

#include "runtime/submission_profile.h"
#include "runtime/render_thread.h"

#include <array>
#include <atomic>
#include <chrono>
#include <exception>
#include <functional>
#include <stdexcept>
#include <span>
#include <thread>
#include <utility>
#include <vector>
#include <cstdint>

namespace nwii::runtime {

// Whole-buffer exchange permits a scratch builder to reclaim the previous
// storage of a retired ring slot. No borrowed uniform or stream spans escape.
template<class Stream, class Texture>
struct PreparedDrawStorage {
    std::vector<uint32_t> vertex, fragment;
    std::vector<Stream> streams;
    std::vector<Texture> vertex_textures, textures;

    void exchange(PreparedDrawStorage& other) noexcept {
        vertex.swap(other.vertex);
        fragment.swap(other.fragment);
        streams.swap(other.streams);
        vertex_textures.swap(other.vertex_textures);
        textures.swap(other.textures);
    }
};

// A single producer supplies prepared commands. The consumer owns command
// encoding from acquisition through submission. No queued packet may borrow
// mutable guest data. A ticket retires host work only, not device execution.
template<class Packet, size_t BatchSize = 8, size_t Capacity = 16>
class PreparedSubmission {
    static_assert(BatchSize > 0);
    struct Batch {
        std::array<Packet, BatchSize> packets{};
        size_t count{};
        std::function<void()> barrier;
    };

    rthread::Ring<Batch> ring_;
    Batch* pending_{}; // producer only
    bool serial_;
    std::atomic<bool> stopping_{};
    std::exception_ptr failure_;
    std::thread thread_;

    void check() const {
        if (ring_.failed()) std::rethrow_exception(failure_);
    }

    Batch& begin() {
        check();
        if (!pending_) {
            submission_profile::Scope<submission_profile::Reserve> profile;
            auto& batch = ring_.begin();
            check(); // begin may have blocked behind a failed consumer
            pending_ = &batch;
        }
        return *pending_;
    }

    void publish() {
        if (!pending_) return;
        pending_ = nullptr;
        ring_.commit();
    }

    template<class Consume, class Cleanup>
    void run(Consume& consume, Cleanup& cleanup) noexcept {
        try {
            for (;;) {
                if (auto* batch = ring_.peek()) {
                    for (size_t i = 0; i < batch->count; ++i)
                        consume(batch->packets[i]);
                    batch->count = 0;
                    if (batch->barrier) {
                        auto task = std::move(batch->barrier);
                        batch->barrier = {};
                        task();
                    }
                    ring_.complete();
                } else if (stopping_.load(std::memory_order_acquire)) {
                    break;
                } else {
                    ring_.wait_work(std::chrono::steady_clock::now() +
                                    std::chrono::milliseconds(10));
                }
            }
        } catch (...) {
            failure_ = std::current_exception();
            ring_.fail();
        }
        cleanup(); // must not throw, including after an encoding failure
    }

public:
    template<class Consume, class Cleanup>
    PreparedSubmission(Consume consume, Cleanup cleanup, bool serial = false)
        : ring_(Capacity, 256), serial_(serial),
          thread_([this, consume = std::move(consume),
                   cleanup = std::move(cleanup)]() mutable { run(consume, cleanup); }) {}
    PreparedSubmission(const PreparedSubmission&) = delete;
    PreparedSubmission& operator=(const PreparedSubmission&) = delete;
    ~PreparedSubmission() {
        publish();
        ring_.drain();
        stopping_.store(true, std::memory_order_release);
        ring_.interrupt();
        thread_.join();
    }

    template<class Fill> void submit(Fill&& fill) {
        auto& batch = begin();
        fill(batch.packets[batch.count]);
        if (++batch.count == BatchSize) publish();
        if (serial_) drain();
    }

    uint64_t submitted() const { return ring_.submitted(); }

    void drain() {
        submission_profile::Scope<submission_profile::Drain> profile;
        publish();
        ring_.drain();
        check();
    }

    // A completed decode owns its pixels. Publish it behind all earlier draws
    // and ahead of the next one. Limit the storage retained by each ring slot,
    // including excess vector capacity. Larger inputs borrow through sync().
    template<class Encode>
    void upload(std::vector<uint8_t>&& pixels, Encode encode) {
        constexpr size_t limit = 4 * 1024 * 1024;
        if (serial_ || pixels.capacity() > limit) {
            sync([&] { encode(std::span<const uint8_t>{pixels}); });
            return;
        }
        auto& batch = begin();
        batch.barrier = [data = std::move(pixels), encode = std::move(encode)] {
            encode(std::span<const uint8_t>{data});
        };
        publish();
    }

    // A synchronous handoff for readbacks, flushes and operations that may
    // borrow host storage. No reference to that storage survives the wait.
    template<class Op> void sync(Op&& op) {
        begin().barrier = std::forward<Op>(op);
        drain();
    }
};

} // namespace nwii::runtime
