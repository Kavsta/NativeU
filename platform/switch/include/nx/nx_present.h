// nxm1: minimal deko3d presenter. M1 shows the guest's TV scan buffer (RGBA8, filled by the runtime's
// guest-memory paths) by a buffer->image copy into the swapchain image; the full GX2 draw backend is M2.
#pragma once

#include <cstdint>
#include <vector>

namespace nwii::nx {

class Presenter {
public:
    static constexpr uint32_t kWidth = 1280;
    static constexpr uint32_t kHeight = 720;

    Presenter();
    ~Presenter();
    Presenter(const Presenter&) = delete;
    Presenter& operator=(const Presenter&) = delete;

    // Copies a width x height RGBA8 picture (top-left aligned, clipped to 1280x720, black elsewhere) into the
    // next swapchain image and presents it. Returns the swapchain slot used.
    int present_rgba(const uint8_t* pixels, uint32_t width, uint32_t height);
    // Reads the last presented image back (RGBA8, 1280x720), for the self-capture.
    bool read_back(std::vector<uint8_t>& out);
    uint64_t presents() const { return presents_; }

private:
    struct Impl;
    Impl* impl_;
    uint64_t presents_{};
};

// PPM (P6) writer with integer downscale; returns false on I/O error.
bool write_ppm(const char* path, const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t step);

}  // namespace nwii::nx
