#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <cstdlib>

namespace nwii::runtime::visibility {
// One result per Begin, even when the guest recycles a query address.
// The last reference to the writer retires after End AND all GPU callbacks.
struct Result {
    std::atomic<uint64_t> samples{};
    std::atomic<bool> ready{};
    bool poll(uint64_t& value) const {
        if (!ready.load(std::memory_order_acquire)) return false;
        value = samples.load(std::memory_order_relaxed);
        return true;
    }
};
struct Writer {
    explicit Writer(std::shared_ptr<Result> r) : result(std::move(r)) {}
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    ~Writer() { result->ready.store(true, std::memory_order_release); }
    void add(uint64_t n) { result->samples.fetch_add(n, std::memory_order_relaxed); }
    const std::shared_ptr<Result> result;
};
using Token = std::shared_ptr<Writer>;
inline bool enabled() {
#ifdef __APPLE__
    static const bool on = [] {
        const char* flag = std::getenv("NWIIU_OCCLUSION_QUERY");
        const char* batch = std::getenv("NWIIU_GPU_BATCH");
        return flag && flag[0]=='1' && !flag[1] && batch && batch[0]=='2' && !batch[1];
    }();
    return on;
#else
    return false;
#endif
}
// Called only on the SDL renderer thread, inside a stream pass.
void begin_pass();
void select(const Token&);
void end_pass();
}
