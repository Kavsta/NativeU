#pragma once

#include "runtime/thread_role.h"
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace nwii::runtime::framelog {

// Only verbose tracing starts a writer by default. Keep ordinary launches
// synchronous and leave unrelated stderr (including fatal errors) alone.
inline bool enabled(const char* override_value, const char* times, const char* scan) {
    if (override_value) return std::string_view(override_value) == "1";
    return (times && std::string_view(times) == "2") || (scan && scan[0] == '1');
}

// A single stream preserves trace order across producers. Keep a second
// preallocated block for the writer so even a blocked sink releases the lock.
class Writer {
public:
    using Sink = std::function<void(std::string_view)>;
    static constexpr size_t kCapacity = 1u << 20;

    explicit Writer(Sink sink) : sink_(std::move(sink)) {
        pending_.reserve(kCapacity);
        batch_.reserve(kCapacity);
        worker_ = std::thread([this] { ::nwii::runtime::threadrole::apply(::nwii::runtime::threadrole::Role::worker); run(); });
    }

    ~Writer() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_one();
        worker_.join();
    }

    void append(std::string_view record) {
        std::lock_guard lock(mutex_);
        ++submitted_;
        const size_t before = pending_.size();
        // Drop the rest of this batch after the first overflow so the
        // marker is ordered correctly even if a shorter line would fit.
        if (dropped_ || record.empty() || record.size() > kCapacity - before)
            ++dropped_;
        else
            pending_.append(record);
        if (!before || (before < kWake && pending_.size() >= kWake))
            ready_.notify_one();
    }

    // Only shutdown paths wait on the sink. A later producer cannot hold up
    // a flush that has already reached its target.
    void drain() {
        std::unique_lock lock(mutex_);
        const auto target = submitted_;
        if (completed_ >= target) return;
        flush_ = true;
        ready_.notify_one();
        drained_.wait(lock, [&] { return completed_ >= target; });
    }

private:
    void run() {
        std::unique_lock lock(mutex_);
        for (;;) {
            ready_.wait(lock, [&] { return stopping_ || submitted_ != completed_; });
            if (stopping_ && submitted_ == completed_) return;
            ready_.wait_for(lock, std::chrono::milliseconds(25), [&] {
                return stopping_ || flush_ || pending_.size() >= kWake;
            });
            batch_.swap(pending_);
            const auto dropped = std::exchange(dropped_, 0);
            const auto target = submitted_;
            flush_ = false;
            lock.unlock();
            if (!batch_.empty()) sink_(batch_);
            if (dropped)
                sink_("FRAME-LOG-DROPPED records=" + std::to_string(dropped) + "\n");
            batch_.clear();
            lock.lock();
            completed_ = target;
            drained_.notify_all();
        }
    }

    static constexpr size_t kWake = 8192;
    Sink sink_;
    std::string pending_, batch_;
    std::mutex mutex_;
    std::condition_variable ready_, drained_;
    bool stopping_{}, flush_{};
    uint64_t submitted_{}, completed_{}, dropped_{};
    std::thread worker_;
};

inline Writer* writer() {
    static const bool active = enabled(std::getenv("NWIIU_FRAME_LOG_ASYNC"),
                                       std::getenv("NWIIU_FRAME_TIMES"),
                                       std::getenv("NWIIU_SCAN_TIMING"));
    if (!active) return nullptr;
    static Writer output([](std::string_view bytes) {
        if (std::fwrite(bytes.data(), 1, bytes.size(), stderr) != bytes.size())
            std::fputs("\nFRAME-LOG-WRITE-ERROR\n", stderr);
    });
    return &output;
}

inline void drain() {
    if (auto* out = writer()) out->drain();
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 1, 2)))
#endif
inline void print(const char* format, ...) {
    va_list args;
    va_start(args, format);
    if (auto* out = writer()) {
        char line[1024];
        va_list copy;
        va_copy(copy, args);
        const int n = std::vsnprintf(line, sizeof line, format, copy);
        va_end(copy);
        if (n <= 0 || static_cast<size_t>(n) > Writer::kCapacity) {
            out->append({});
        } else if (static_cast<size_t>(n) < sizeof line) {
            out->append({line, static_cast<size_t>(n)});
        } else {
            std::string large(static_cast<size_t>(n), '\0');
            if (std::vsnprintf(large.data(), large.size() + 1, format, args) == n)
                out->append(large);
            else
                out->append({});
        }
    } else {
        std::vfprintf(stderr, format, args);
    }
    va_end(args);
}

}  // namespace nwii::runtime::framelog
