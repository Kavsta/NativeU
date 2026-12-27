#pragma once
// nxperf: bounded line queue for the USB log channel (pure logic, unit-tested on the Mac).
// The runtime pushes every log line; a writer thread (nx_platform.cpp) drains it into libnx usbComms bulk writes.
// A write blocks until the laptop reads, so the queue must never block the game: when it is full the OLDEST
// lines are dropped and a single "[usb] dropped N lines" marker is emitted ahead of the next chunk.
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <string>

namespace nwii::nx {

class UsbLogQueue {
public:
    explicit UsbLogQueue(size_t max_bytes) : max_(max_bytes) {}

    void push(const std::string& line) {
        std::lock_guard lock(m_);
        q_.push_back(line + "\n");
        bytes_ += q_.back().size();
        while (bytes_ > max_ && q_.size() > 1) {
            bytes_ -= q_.front().size();
            q_.pop_front();
            ++dropped_;
        }
        cv_.notify_one();
    }

    // Up to max_chunk bytes of whole lines (a single longer line is returned whole); empty when nothing queued.
    std::string pop_chunk(size_t max_chunk) {
        std::lock_guard lock(m_);
        return take(max_chunk);
    }

    // Blocking variant for the writer thread; returns "" after stop().
    std::string wait_chunk(size_t max_chunk) {
        std::unique_lock lock(m_);
        cv_.wait(lock, [&] { return stop_ || !q_.empty(); });
        return take(max_chunk);
    }

    void stop() {
        std::lock_guard lock(m_);
        stop_ = true;
        cv_.notify_all();
    }
    size_t dropped_total() const {
        std::lock_guard lock(m_);
        return dropped_total_;
    }

private:
    std::string take(size_t max_chunk) {
        std::string out;
        if (dropped_ != 0) {
            out = "[usb] dropped " + std::to_string(dropped_) + " lines\n";
            dropped_total_ += dropped_;
            dropped_ = 0;
        }
        while (!q_.empty() && (out.empty() || out.size() + q_.front().size() <= max_chunk)) {
            bytes_ -= q_.front().size();
            out += q_.front();
            q_.pop_front();
        }
        return out;
    }

    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::string> q_;
    size_t bytes_{0}, max_;
    size_t dropped_{0}, dropped_total_{0};
    bool stop_{false};
};

}  // namespace nwii::nx
