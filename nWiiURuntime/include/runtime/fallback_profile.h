#pragma once

#include "runtime/exec_profile.h"
#include "runtime/host_pc_sample.h"
#include <string_view>

namespace nwii::runtime::execprofile {

// Count only the interpreter work left after native compilation. The render
// thread publishes a swap number, but only the cooperative guest writes here.
// A new profiling session always uses a fresh process.
class FallbackProfile {
    std::string path_;
    std::unique_ptr<ExecProfile> hits_;
    uint32_t from_ = 0, end_ = UINT32_MAX;
public:
    FallbackProfile(const char* path, const char* window, const char* host_threads) {
        if (!path || !*path) return;
        if (host_threads && std::strtoul(host_threads, nullptr, 10) != 0) {
            std::fprintf(stderr, "Fallback profiling needs cooperative guest execution\n");
            return;
        }
        if (window && !hostpc::parse_window(window, from_, end_)) {
            std::fprintf(stderr, "Invalid NWIIU_FALLBACK_WINDOW, expected start-end\n");
            return;
        }
        path_ = path;
        hits_ = std::make_unique<ExecProfile>();
    }
    bool enabled() const { return bool(hits_); }
    ExecProfile* begin_slice(uint32_t swap) {
        if (swap >= end_) finish();
        return swap >= from_ ? hits_.get() : nullptr;
    }
    void finish() {
        if (!hits_) return;
        if (!hits_->write(path_))
            std::fprintf(stderr, "Cannot write fallback profile %s\n", path_.c_str());
        hits_.reset();
    }
    ~FallbackProfile() { finish(); }
};

} // namespace nwii::runtime::execprofile
