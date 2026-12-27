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
    // nxpresent: shares the SDL_GPU shim's DkDevice + DkQueue (opaque handles, see nx_gpu_native) so a GPU texture
    // of that device can be presented without a readback (present_gpu_image). The caller serialises queue use.
    Presenter(void* dk_device, void* dk_queue);
    ~Presenter();
    Presenter(const Presenter&) = delete;
    Presenter& operator=(const Presenter&) = delete;

    // Copies a width x height RGBA8 picture (top-left aligned, clipped to 1280x720, black elsewhere) into the
    // next swapchain image and presents it. Returns the swapchain slot used.
    int present_rgba(const uint8_t* pixels, uint32_t width, uint32_t height);
    // Shared mode only: copies a 1280x720 RGBA8 DkImage of the shared device into the next swapchain image and
    // presents it, ordered after everything already submitted on the shared queue. No CPU wait.
    int present_gpu_image(const void* dk_image);
    // plantfix NWIIU_NX_BADGE_PATCH: the same, plus a small opaque RGBA patch (tightly packed w x h rows, at most
    // badgepatch::kMaxW x kMaxH) copied over the image at (x, y) after it, before the overlay strip. No CPU wait.
    int present_gpu_image(const void* dk_image, const uint8_t* patch, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
    // Reads the last presented image back (RGBA8, 1280x720), for the self-capture.
    bool read_back(std::vector<uint8_t>& out);
    // nxsplash: reads any 1280x720 RGBA8 DkImage of the shared device back to the CPU (waits for the queue).
    bool read_gpu_image(const void* dk_image, std::vector<uint8_t>& out);
    uint64_t presents() const { return presents_; }

    // best6b nxspin (shared mode): the stall spinner's own queue on the shared device. None of these wait on the CPU:
    // aux_free_staging polls the two staging fences (-1 = both spinner frames still in flight), aux_present submits
    // the staging copy + present on the aux queue, aux_readback_start copies the last presented image to the readback
    // block on the aux queue after a GPU-side wait for that present's fence, aux_readback_poll copies it out once its
    // fence signalled. False / -1 when the aux queue could not be made (the caller skips the frame).
    int aux_free_staging();
    uint8_t* aux_staging(int i);
    int aux_present(int i);
    bool aux_readback_start();
    bool aux_readback_poll(std::vector<uint8_t>& out);

    struct Impl;

private:
    Impl* impl_;
    uint64_t presents_{};
};

// PPM (P6) writer with integer downscale; returns false on I/O error.
bool write_ppm(const char* path, const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t step);

}  // namespace nwii::nx
