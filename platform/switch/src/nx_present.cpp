// nxm1: deko3d presenter (see nx/nx_present.h). Structure after devkitPro's deko3d examples (Zlib).
#include "nx/selfbench_nx.h"
#include "nx/nx_present.h"
#include "nx/badge_patch.h"
#include "nx/nx_platform.h"
#include "nx/overlay_text.h"
#include "nx/present_iv.h"
#include "runtime/dynres.h"

#include <deko3d.h>
#include <switch.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace nwii::nx {
namespace {
constexpr unsigned kSlots = 2;
constexpr uint32_t kFrameBytes = Presenter::kWidth * Presenter::kHeight * 4;
constexpr uint32_t align_up(uint32_t value, uint32_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}
}  // namespace

struct Presenter::Impl {
    DkDevice device{};
    DkMemBlock framebuffer_block{};
    DkImage framebuffers[kSlots]{};
    DkSwapchain swapchain{};
    DkMemBlock cmd_block{};
    DkCmdBuf cmdbuf{};
    DkQueue queue{};
    DkMemBlock staging{};
    DkMemBlock readback{};
    int last_slot{-1};
    // nxpresent: shared mode (device + queue belong to the SDL_GPU shim). One command buffer per swapchain slot:
    // acquiring slot i means its previous copy finished, so its commands can be rewritten without a fence.
    bool shared{false};
    DkMemBlock slot_cmd_block{};
    DkCmdBuf slot_cmd[kSlots]{};
    DkCmdBuf rb_cmd{};
    // nxpadref: diagnostic text strip (overlay_text.h), one CPU-uncached buffer per swapchain slot (acquiring slot i
    // means its previous copy finished, so its strip can be rewritten), re-rendered only when the text changed.
    DkMemBlock strip_block{};
    DkMemBlock patch_block{};  // plantfix: badge patch, one kPatchBytes buffer per slot (made on first use)
    uint64_t strip_version[kSlots]{~0ull, ~0ull};
    std::vector<uint8_t> strip_cpu;
    uint64_t strip_cpu_version{~0ull};
    // best6b nxspin: fence per slot signalled on the shared queue right before each game present (the aux readback
    // waits on it GPU-side), and the spinner's own queue / staging / fences (made on first use).
    DkFence slot_fence[kSlots]{};
    bool slot_fence_set[kSlots]{};
    bool aux_tried{false};
    DkQueue aux_queue{};
    DkMemBlock aux_block{};      // 2 staging frames
    DkMemBlock aux_cmd_block{};
    DkCmdBuf aux_cmd[3]{};       // 2 staging copies + readback
    DkFence aux_fence[3]{};
    bool aux_used[3]{};
    DkMemBlock aux_readback{};
};

namespace {
constexpr uint32_t kStripBytes = Presenter::kWidth * overlay::kStripH * 4;
constexpr uint32_t kStripY = Presenter::kHeight - overlay::kStripH;
// Renders the current overlay text into strip_cpu when it changed since this slot last saw it; returns the bytes or
// nullptr (overlay off / unchanged for a target that keeps its own copy).
const uint8_t* overlay_pixels(Presenter::Impl& s, int slot, bool force) {
    if (!overlay::enabled()) return nullptr;
    char lines[overlay::kLines][overlay::kCols + 1];
    const uint64_t v = overlay::store().copy(lines);
    if (!force && s.strip_version[slot] == v) return nullptr;
    s.strip_version[slot] = v;
    if (s.strip_cpu_version != v || s.strip_cpu.size() != kStripBytes) {
        s.strip_cpu.resize(kStripBytes);
        overlay::render(s.strip_cpu.data(), Presenter::kWidth, Presenter::kWidth, overlay::kStripH, lines,
                        overlay::kLines);
        s.strip_cpu_version = v;
    }
    return s.strip_cpu.data();
}
}  // namespace

static void build_swapchain(Presenter::Impl& s, bool shared);

Presenter::Presenter() : impl_(new Impl) {
    auto& s = *impl_;
    DkDeviceMaker device_maker;
    dkDeviceMakerDefaults(&device_maker);
    s.device = dkDeviceCreate(&device_maker);
    build_swapchain(s, false);
}

Presenter::Presenter(void* dk_device, void* dk_queue) : impl_(new Impl) {
    auto& s = *impl_;
    s.shared = true;
    s.device = static_cast<DkDevice>(dk_device);
    s.queue = static_cast<DkQueue>(dk_queue);
    build_swapchain(s, true);
}

static void build_swapchain(Presenter::Impl& s, bool shared) {
    constexpr uint32_t kWidth = Presenter::kWidth, kHeight = Presenter::kHeight;

    DkImageLayoutMaker layout_maker;
    dkImageLayoutMakerDefaults(&layout_maker, s.device);
    layout_maker.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent;
    layout_maker.format = DkImageFormat_RGBA8_Unorm;
    layout_maker.dimensions[0] = kWidth;
    layout_maker.dimensions[1] = kHeight;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &layout_maker);
    const uint32_t fb_size = align_up(dkImageLayoutGetSize(&layout), dkImageLayoutGetAlignment(&layout));

    DkMemBlockMaker block_maker;
    dkMemBlockMakerDefaults(&block_maker, s.device, align_up(kSlots * fb_size, DK_MEMBLOCK_ALIGNMENT));
    block_maker.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    nwii::nx::boot_markf("present: framebuffer memblock %u KiB ...", align_up(kSlots * fb_size, DK_MEMBLOCK_ALIGNMENT) >> 10);
    s.framebuffer_block = dkMemBlockCreate(&block_maker);
    const DkImage* images[kSlots];
    for (unsigned i = 0; i < kSlots; ++i) {
        dkImageInitialize(&s.framebuffers[i], &layout, s.framebuffer_block, i * fb_size);
        images[i] = &s.framebuffers[i];
    }
    DkSwapchainMaker swapchain_maker;
    dkSwapchainMakerDefaults(&swapchain_maker, s.device, nwindowGetDefault(), images, kSlots);
    nwii::nx::boot_mark("present: dkSwapchainCreate (nwindow default) ...");
    s.swapchain = dkSwapchainCreate(&swapchain_maker);
    nwii::nx::boot_mark("present: swapchain created");

    constexpr uint32_t kCmdBytes = 64 * 1024;
    dkMemBlockMakerDefaults(&block_maker, s.device, kCmdBytes);
    block_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    s.cmd_block = dkMemBlockCreate(&block_maker);
    DkCmdBufMaker cmdbuf_maker;
    dkCmdBufMakerDefaults(&cmdbuf_maker, s.device);
    s.cmdbuf = dkCmdBufCreate(&cmdbuf_maker);
    dkCmdBufAddMemory(s.cmdbuf, s.cmd_block, 0, kCmdBytes);

    if (shared) {
        constexpr uint32_t kSlotCmd = 16 * 1024;
        dkMemBlockMakerDefaults(&block_maker, s.device, align_up((kSlots + 1) * kSlotCmd, DK_MEMBLOCK_ALIGNMENT));
        block_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        s.slot_cmd_block = dkMemBlockCreate(&block_maker);
        for (unsigned i = 0; i < kSlots + 1; ++i) {
            DkCmdBuf& c = i < kSlots ? s.slot_cmd[i] : s.rb_cmd;
            c = dkCmdBufCreate(&cmdbuf_maker);
            dkCmdBufAddMemory(c, s.slot_cmd_block, i * kSlotCmd, kSlotCmd);
        }
    }
    dkMemBlockMakerDefaults(&block_maker, s.device, align_up(kFrameBytes, DK_MEMBLOCK_ALIGNMENT));
    block_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    s.staging = dkMemBlockCreate(&block_maker);
    if (overlay::enabled()) {
        dkMemBlockMakerDefaults(&block_maker, s.device, align_up(kSlots * kStripBytes, DK_MEMBLOCK_ALIGNMENT));
        block_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        s.strip_block = dkMemBlockCreate(&block_maker);
    }
    if (shared) return;

    DkQueueMaker queue_maker;
    dkQueueMakerDefaults(&queue_maker, s.device);
    queue_maker.flags = DkQueueFlags_Graphics;
    s.queue = dkQueueCreate(&queue_maker);
}

Presenter::~Presenter() {
    auto& s = *impl_;
    if (s.shared) {
        {
            const nwii::nx::selfbench::GpuWait timed;  // nxbench
            dkQueueWaitIdle(s.queue);
        }
        if (s.aux_queue) {
            {
                const nwii::nx::selfbench::GpuWait timed;  // nxbench
                dkQueueWaitIdle(s.aux_queue);
            }
            dkQueueDestroy(s.aux_queue);
            for (auto c : s.aux_cmd) if (c) dkCmdBufDestroy(c);
            if (s.aux_cmd_block) dkMemBlockDestroy(s.aux_cmd_block);
            if (s.aux_block) dkMemBlockDestroy(s.aux_block);
            if (s.aux_readback) dkMemBlockDestroy(s.aux_readback);
        }
        if (s.readback) dkMemBlockDestroy(s.readback);
        for (auto c : s.slot_cmd) if (c) dkCmdBufDestroy(c);
        if (s.rb_cmd) dkCmdBufDestroy(s.rb_cmd);
        if (s.slot_cmd_block) dkMemBlockDestroy(s.slot_cmd_block);
        if (s.strip_block) dkMemBlockDestroy(s.strip_block);
        if (s.patch_block) dkMemBlockDestroy(s.patch_block);
        dkMemBlockDestroy(s.staging);
        dkCmdBufDestroy(s.cmdbuf);
        dkMemBlockDestroy(s.cmd_block);
        dkSwapchainDestroy(s.swapchain);
        dkMemBlockDestroy(s.framebuffer_block);
        delete impl_;
        return;
    }
    {
        const nwii::nx::selfbench::GpuWait timed;  // nxbench
        dkQueueWaitIdle(s.queue);
    }
    dkQueueDestroy(s.queue);
    if (s.readback) dkMemBlockDestroy(s.readback);
    if (s.strip_block) dkMemBlockDestroy(s.strip_block);
    if (s.patch_block) dkMemBlockDestroy(s.patch_block);
    dkMemBlockDestroy(s.staging);
    dkCmdBufDestroy(s.cmdbuf);
    dkMemBlockDestroy(s.cmd_block);
    dkSwapchainDestroy(s.swapchain);
    dkMemBlockDestroy(s.framebuffer_block);
    dkDeviceDestroy(s.device);
    delete impl_;
}

int Presenter::present_rgba(const uint8_t* pixels, uint32_t width, uint32_t height) {
    auto& s = *impl_;
    {
        const nwii::nx::selfbench::GpuWait timed;  // nxbench
        dkQueueWaitIdle(s.queue);
    }  // the staging block is reused every frame (M1: no pipelining)
    auto* staging = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(s.staging));
    const uint32_t w = std::min(width, kWidth), h = std::min(height, kHeight);
    if (w != kWidth || h != kHeight || pixels == nullptr) std::memset(staging, 0, kFrameBytes);
    if (pixels != nullptr) {
        for (uint32_t y = 0; y < h; ++y) {
            std::memcpy(staging + size_t{y} * kWidth * 4, pixels + size_t{y} * width * 4, size_t{w} * 4);
        }
    }
    if (const uint8_t* strip = overlay_pixels(s, 0, true))  // staging is rewritten every frame: always draw
        std::memcpy(staging + size_t{kStripY} * kWidth * 4, strip, kStripBytes);
    const int slot = dkQueueAcquireImage(s.queue, s.swapchain);
    DkCmdBuf cmd = s.shared ? s.slot_cmd[slot] : s.cmdbuf;
    if (s.shared) dkCmdBufClear(cmd);
    DkImageView view;
    dkImageViewDefaults(&view, &s.framebuffers[slot]);
    const DkCopyBuf source{dkMemBlockGetGpuAddr(s.staging), 0, 0};
    const DkImageRect rect{0, 0, 0, kWidth, kHeight, 1};
    dkCmdBufCopyBufferToImage(cmd, &source, &view, &rect, 0);
    dkQueueSubmitCommands(s.queue, dkCmdBufFinishList(cmd));
    dkQueueSignalFence(s.queue, &s.slot_fence[slot], false);
    s.slot_fence_set[slot] = true;
    dkQueuePresentImage(s.queue, s.swapchain, slot);
    if (!s.shared) dkCmdBufClear(s.cmdbuf);
    s.last_slot = slot;
    ++presents_;
    return slot;
}

// nxswhd49 NWIIU_NX_PRESENT_IV / NWIIU_NX_PRESENT_LATE (nx/present_iv.h): swapchain interval per game present.
static void present_iv_apply(DkSwapchain swapchain) {
    static presentiv::Pacer pacer(presentiv::parse_mode(std::getenv("NWIIU_NX_PRESENT_IV")),
                                  presentiv::parse_flag(std::getenv("NWIIU_NX_PRESENT_LATE")),
                                  presentiv::parse_late_us(std::getenv("NWIIU_NX_PRESENT_LATE_US")));
    if (!pacer.on()) return;
    const uint32_t guest_iv = nwii::runtime::dynres::intervals().load(std::memory_order_relaxed) & 0xFFu;
    const int64_t now = static_cast<int64_t>(armTicksToNs(armGetSystemTick()));
    bool changed = false;
    const uint32_t iv = pacer.decide(guest_iv, now, &changed);
    if (changed) dkSwapchainSetSwapInterval(swapchain, iv);
    if (pacer.stats().presents == 1 || pacer.stats().presents % 600 == 0) nwii::nx::log("%s", pacer.line().c_str());
}

int Presenter::present_gpu_image(const void* dk_image) { return present_gpu_image(dk_image, nullptr, 0, 0, 0, 0); }

int Presenter::present_gpu_image(const void* dk_image, const uint8_t* patch, uint32_t px, uint32_t py, uint32_t pw,
                                 uint32_t ph) {
    constexpr uint32_t kPatchBytes = uint32_t(badgepatch::kMaxW) * uint32_t(badgepatch::kMaxH) * 4;
    auto& s = *impl_;
    const int slot = dkQueueAcquireImage(s.queue, s.swapchain);
    DkCmdBuf c = s.slot_cmd[slot];
    dkCmdBufClear(c);
    dkCmdBufBarrier(c, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
    DkImageView src, dst;
    dkImageViewDefaults(&src, static_cast<const DkImage*>(dk_image));
    dkImageViewDefaults(&dst, &s.framebuffers[slot]);
    const DkImageRect rect{0, 0, 0, kWidth, kHeight, 1};
    dkCmdBufCopyImage(c, &src, &rect, &dst, &rect, 0);
    if (patch && pw > 0 && ph > 0 && pw <= uint32_t(badgepatch::kMaxW) && ph <= uint32_t(badgepatch::kMaxH) &&
        px + pw <= kWidth && py + ph <= kHeight) {
        if (!s.patch_block) {
            DkMemBlockMaker maker;
            dkMemBlockMakerDefaults(&maker, s.device, align_up(kSlots * kPatchBytes, DK_MEMBLOCK_ALIGNMENT));
            maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            s.patch_block = dkMemBlockCreate(&maker);
        }
        // acquiring the slot means its previous copy finished: its patch buffer can be rewritten
        auto* buf = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(s.patch_block)) + size_t(slot) * kPatchBytes;
        std::memcpy(buf, patch, size_t(pw) * ph * 4);
        dkCmdBufBarrier(c, DkBarrier_Full, 0);
        const DkCopyBuf source{dkMemBlockGetGpuAddr(s.patch_block) + uint64_t(slot) * kPatchBytes, 0, 0};
        const DkImageRect prect{px, py, 0, pw, ph, 1};
        dkCmdBufCopyBufferToImage(c, &source, &dst, &prect, 0);
    }
    if (s.strip_block) {
        auto* strip = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(s.strip_block)) + size_t(slot) * kStripBytes;
        if (const uint8_t* px = overlay_pixels(s, slot, false)) std::memcpy(strip, px, kStripBytes);
        dkCmdBufBarrier(c, DkBarrier_Full, 0);
        const DkCopyBuf source{dkMemBlockGetGpuAddr(s.strip_block) + uint64_t(slot) * kStripBytes, 0, 0};
        const DkImageRect srect{0, kStripY, 0, kWidth, overlay::kStripH, 1};
        dkCmdBufCopyBufferToImage(c, &source, &dst, &srect, 0);
    }
    dkQueueSubmitCommands(s.queue, dkCmdBufFinishList(c));
    dkQueueSignalFence(s.queue, &s.slot_fence[slot], false);  // nxspin: the aux readback waits on it GPU-side
    s.slot_fence_set[slot] = true;
    present_iv_apply(s.swapchain);  // nxswhd49 (default off)
    dkQueuePresentImage(s.queue, s.swapchain, slot);
    s.last_slot = slot;
    ++presents_;
    return slot;
}

static bool readback_image(Presenter::Impl& s, const DkImage* img, std::vector<uint8_t>& out) {
    constexpr uint32_t kWidth = Presenter::kWidth, kHeight = Presenter::kHeight;
    if (!s.readback) {
        DkMemBlockMaker maker;
        dkMemBlockMakerDefaults(&maker, s.device, align_up(kFrameBytes, DK_MEMBLOCK_ALIGNMENT));
        maker.flags = DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached;
        s.readback = dkMemBlockCreate(&maker);
    }
    DkImageView view;
    dkImageViewDefaults(&view, img);
    const DkImageRect rect{0, 0, 0, kWidth, kHeight, 1};
    const DkCopyBuf target{dkMemBlockGetGpuAddr(s.readback), 0, 0};
    DkCmdBuf rc = s.shared ? s.rb_cmd : s.cmdbuf;
    if (s.shared) dkCmdBufBarrier(rc, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
    dkCmdBufCopyImageToBuffer(rc, &view, &rect, &target, 0);
    dkQueueSubmitCommands(s.queue, dkCmdBufFinishList(rc));
    {
        const nwii::nx::selfbench::GpuWait timed;  // nxbench
        dkQueueWaitIdle(s.queue);
    }
    dkCmdBufClear(rc);
    dkMemBlockFlushCpuCache(s.readback, 0, kFrameBytes);
    const auto* bytes = static_cast<const uint8_t*>(dkMemBlockGetCpuAddr(s.readback));
    out.assign(bytes, bytes + kFrameBytes);
    return true;
}

bool Presenter::read_back(std::vector<uint8_t>& out) {
    auto& s = *impl_;
    if (s.last_slot < 0) return false;
    return readback_image(s, &s.framebuffers[s.last_slot], out);
}

// ---- best6b nxspin: the spinner's own queue (shared mode). Never waits on the CPU. ----
static bool aux_ensure(Presenter::Impl& s) {
    if (s.aux_queue) return true;
    if (s.aux_tried || !s.shared) return false;
    s.aux_tried = true;
    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, s.device);
    qm.flags = DkQueueFlags_Graphics;
    s.aux_queue = dkQueueCreate(&qm);
    if (!s.aux_queue) return false;
    DkMemBlockMaker bm;
    dkMemBlockMakerDefaults(&bm, s.device, align_up(2 * kFrameBytes, DK_MEMBLOCK_ALIGNMENT));
    bm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    s.aux_block = dkMemBlockCreate(&bm);
    dkMemBlockMakerDefaults(&bm, s.device, align_up(kFrameBytes, DK_MEMBLOCK_ALIGNMENT));
    bm.flags = DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached;
    s.aux_readback = dkMemBlockCreate(&bm);
    constexpr uint32_t kCmd = 4 * 1024;
    dkMemBlockMakerDefaults(&bm, s.device, align_up(3 * kCmd, DK_MEMBLOCK_ALIGNMENT));
    bm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    s.aux_cmd_block = dkMemBlockCreate(&bm);
    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, s.device);
    for (unsigned i = 0; i < 3; ++i) {
        s.aux_cmd[i] = dkCmdBufCreate(&cm);
        dkCmdBufAddMemory(s.aux_cmd[i], s.aux_cmd_block, i * kCmd, kCmd);
    }
    nwii::nx::log("nxspin: spinner aux queue on (2 staging frames, skip when in flight)");
    return true;
}
static bool aux_fence_free(Presenter::Impl& s, int i) {
    return !s.aux_used[i] || dkFenceWait(&s.aux_fence[i], 0) == DkResult_Success;
}

int Presenter::aux_free_staging() {
    auto& s = *impl_;
    if (!aux_ensure(s)) return -1;
    for (int i = 0; i < 2; ++i) if (aux_fence_free(s, i)) return i;
    return -1;
}

uint8_t* Presenter::aux_staging(int i) {
    auto& s = *impl_;
    return s.aux_block ? static_cast<uint8_t*>(dkMemBlockGetCpuAddr(s.aux_block)) + size_t(i) * kFrameBytes : nullptr;
}

int Presenter::aux_present(int i) {
    auto& s = *impl_;
    if (!s.aux_queue || i < 0 || i > 1) return -1;
    if (const uint8_t* strip = overlay_pixels(s, 0, true))
        std::memcpy(aux_staging(i) + size_t{kStripY} * kWidth * 4, strip, kStripBytes);
    const int slot = dkQueueAcquireImage(s.aux_queue, s.swapchain);
    DkCmdBuf c = s.aux_cmd[i];
    dkCmdBufClear(c);
    DkImageView view;
    dkImageViewDefaults(&view, &s.framebuffers[slot]);
    const DkCopyBuf source{dkMemBlockGetGpuAddr(s.aux_block) + uint64_t(i) * kFrameBytes, 0, 0};
    const DkImageRect rect{0, 0, 0, kWidth, kHeight, 1};
    dkCmdBufCopyBufferToImage(c, &source, &view, &rect, 0);
    dkQueueSubmitCommands(s.aux_queue, dkCmdBufFinishList(c));
    dkQueueSignalFence(s.aux_queue, &s.aux_fence[i], false);
    s.aux_used[i] = true;
    s.slot_fence_set[slot] = false;  // this slot now holds a spinner frame, not a game frame
    dkQueuePresentImage(s.aux_queue, s.swapchain, slot);
    s.last_slot = slot;
    ++presents_;
    return slot;
}

bool Presenter::aux_readback_start() {
    auto& s = *impl_;
    if (!aux_ensure(s) || s.last_slot < 0 || !s.slot_fence_set[s.last_slot]) return false;
    if (!aux_fence_free(s, 2)) return false;  // previous readback still in flight
    DkCmdBuf c = s.aux_cmd[2];
    dkCmdBufClear(c);
    dkQueueWaitFence(s.aux_queue, &s.slot_fence[s.last_slot]);  // GPU-side: after that game present's copy
    dkCmdBufBarrier(c, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
    DkImageView view;
    dkImageViewDefaults(&view, &s.framebuffers[s.last_slot]);
    const DkImageRect rect{0, 0, 0, kWidth, kHeight, 1};
    const DkCopyBuf target{dkMemBlockGetGpuAddr(s.aux_readback), 0, 0};
    dkCmdBufCopyImageToBuffer(c, &view, &rect, &target, 0);
    dkQueueSubmitCommands(s.aux_queue, dkCmdBufFinishList(c));
    dkQueueSignalFence(s.aux_queue, &s.aux_fence[2], true);
    s.aux_used[2] = true;
    return true;
}

bool Presenter::aux_readback_poll(std::vector<uint8_t>& out) {
    auto& s = *impl_;
    if (!s.aux_queue || !s.aux_used[2] || dkFenceWait(&s.aux_fence[2], 0) != DkResult_Success) return false;
    dkMemBlockFlushCpuCache(s.aux_readback, 0, kFrameBytes);
    const auto* bytes = static_cast<const uint8_t*>(dkMemBlockGetCpuAddr(s.aux_readback));
    out.assign(bytes, bytes + kFrameBytes);
    return true;
}

bool Presenter::read_gpu_image(const void* dk_image, std::vector<uint8_t>& out) {
    return dk_image != nullptr && readback_image(*impl_, static_cast<const DkImage*>(dk_image), out);
}

bool write_ppm(const char* path, const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t step) {
    // nxpadref: hw11 froze the guest thread inside the old writer (921,600 three-byte fwrites to the card at present
    // 300; file cut at 1.8 MB). Now: build the picture in memory, one fwrite to <path>.tmp, close, rename.
    if (step == 0) step = 1;
    char head[48];
    const int hn = std::snprintf(head, sizeof head, "P6\n%u %u\n255\n", width / step, height / step);
    std::vector<uint8_t> out;
    out.reserve(size_t(hn) + size_t{width / step} * (height / step) * 3);
    out.insert(out.end(), head, head + hn);
    for (uint32_t y = 0; y + step <= height; y += step) {
        for (uint32_t x = 0; x + step <= width; x += step) {
            const uint8_t* p = rgba + (size_t{y} * width + x) * 4;
            out.push_back(p[0]); out.push_back(p[1]); out.push_back(p[2]);
        }
    }
    char tmp[256];
    std::snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* file = std::fopen(tmp, "wb");
    if (file == nullptr) return false;
    const bool wrote = std::fwrite(out.data(), 1, out.size(), file) == out.size();
    if (std::fclose(file) != 0 || !wrote) { std::remove(tmp); return false; }
    std::remove(path);
    return std::rename(tmp, path) == 0;
}

}  // namespace nwii::nx
