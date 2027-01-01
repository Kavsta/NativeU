// The deko3d renderer's device, presentation and host loop, and its entry in the renderer table (dk.h).
// Every GX2 swap presents the game's TV picture (present_source, dk_surfaces.h) with the picture adjustments,
// the FPS counter and the settings overlay (hold Minus); black until the game has copied a picture to the TV
// scan buffer. Also here: submits, the statistics, hitch log and trace.
#include "yexp/lab_frames.h"
#include "yexp/yexp_stats.h"
#include "yexp/yexp_loadscreen.h"  // (swhd-base) YEXP_LOADSCREEN
#include "yexp/yexp_hudload.h"  // (swhd-base) YEXP_HUD_LOAD
#include "yexp/yexp_word_defaults.h"  // (base/p6) the WWHD_DYNAMIC_RES rules
#include <unistd.h>
extern "C" char* fake_heap_end;  // libnx: the end of the heap malloc grows into (sbrk)
#include "platform/bench_switch.h"  // (this fork) the performance test
#include <switch.h>

#include "dk.h"
#include "dk_capture.h"
#include "dk_shcap.h"  // (yexpshbench)
#include "dk_draw.h"
#include "render_prof.h"
#include "dk_shaders.h"
#include "dk_surfaces.h"
#include "dk_sync.h"
#include "frame_pacing.h"  // (this fork, #23) vblank statistics and pacing modes
#include "gpu_census.h"  // (yoshi-exp-gpu) YEXP_GPU_CENSUS, YEXP_DYNRES_60
#include "gpucut.h"  // (yexpgpucut) YEXP_CENSUS_SPLIT, YEXP_PRESENT_TRIM, YEXP_COPY_DEAD
#include "dynres_steady.h"  // (base/steady) YEXP_DYNRES_STEADY, YEXP_DYNRES_SAMPLE, YEXP_DYNRES_FRAME_MS
#ifdef YEXP_HOME
namespace yexp { std::string run_file(const std::string& name); }  // (swhd-base) yexp_home.h: YEXP_LOADSCREEN_PROOF
namespace gx2 { uint32_t game_swap_interval(); }  // (yoshi-exp) gx2_core.cpp: the rate the game asked for
#endif
#include "../../platform/background_shaders_switch.h"  // (this fork) the counter's shader line
#include "../../platform/thread_sampler.h"  // (this fork) the sampler's hitch mode
#include "../../platform/saltynx_switch.h"  // (this fork) the overlays' frame rate

#include <algorithm>
#include <stdexcept>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "audio_out.h"
#include "gfx/renderer.h"
#include "platform/pad_popup.h"
#include "gfx/renderer_ext.h"
#include "gx2/shader_key_dirty.h"
#include "gfx/switch_renderer.h"
#include "gx2/gx2.h"
#include "imgui.h"
#include "input.h"
#include "overlay/hostui.h"
#include "overlay/overlay.h"
#include "platform/debug_switch.h"
#include "platform/host.h"
#include "platform/input_switch.h"
#include "platform/settings_switch.h"
#include "runtime.h"
#include "scbl/pgo_scbl.h"
#ifdef YEXP_HOME
namespace yexp { bool exit_shown(); void overlay_lines(std::vector<std::string>& lines); }  // yexp/yexp_exit_switch.cpp, yexp_level30_switch.cpp
#endif
namespace gx2 { extern bool g_flush_forced; }  // (gx2_core.cpp)
#include "lockstep.h"  // (this fork, #67)

// the renderer's own shaders, compiled by uam at build time (CMakeLists.txt, gfx/deko/shaders)
#include "depth_fsh_dksh.h"
#include "detail_fsh_dksh.h"
#include "phase_fsh_dksh.h"
#include "diagonal_fsh_dksh.h"
#include "softlimit_fsh_dksh.h"
#include "fxaa_fsh_dksh.h"
#include "imgui_fsh_dksh.h"
#include "imgui_vsh_dksh.h"
#include "present_fsh_dksh.h"
#include "presentplain_fsh_dksh.h"  // (yoshi-post-1231) YEXP_PRESENT_PLAIN
#include "postcut.h"                 // (yoshi-post-1231) YEXP_PAD_MIRROR, YEXP_PRESENT_PLAIN
#include "present_vsh_dksh.h"
#include "text_fsh_dksh.h"
#include "text_vsh_dksh.h"
#include "platform/cores_switch.h"  // (scbl-nx) the fourth core's load

namespace gfxdk {
Renderer R;

namespace {
constexpr uint32_t kSwapImages = 3;
// the window (swapchain images): 1280x720 handheld, 1920x1080 docked (window_wanted below); the game's picture is
// scaled into it by the present pass. Render thread only once the device exists.
uint32_t g_winW = 1280, g_winH = 720;
uint64_t g_windowResizes = 0;  // swapchains recreated for a new window size (the stats line)
// the console's operation mode as the host loop last read it (run_main_loop: appletGetOperationMode, which libnx
// updates on AppletMessage_OperationModeChanged): 1 docked (TV), 0 handheld, -1 not read yet
std::atomic<int> g_opMode{-1};

// WWHD_DK_DOCKED_1080 (on unless =0): docked, the window is 1920x1080 (the TV's output); handheld 1280x720 (the
// screen). =0: 1280x720 always (the old path; the system scales it to the TV). WWHD_DK_WINDOW=WxH (at most
// 1920x1080) forces that size in both modes, for A/B tests in handheld. The game renders its picture at the
// internal resolution of the mode's picture profile (settings_switch.h; docked 1.5x = 1920x1080 by default, lower
// while dynamic resolution needs it): the present pass scales it into the window.
struct WindowConfig {
    int mode = 1;  // 0 always 1280x720, 1 by the operation mode, 2 forced
    uint32_t w = 0, h = 0;
};
const WindowConfig& window_config() {
    static const WindowConfig c = [] {
        WindowConfig c;
        if (const char* e = getenv("WWHD_DK_WINDOW"); e && *e) {
            unsigned w = 0, h = 0;
            if (sscanf(e, "%ux%u", &w, &h) == 2 && w >= 320 && h >= 180 && w <= 1920 && h <= 1080) {
                c.mode = 2;
                c.w = w;
                c.h = h;
            } else
                LOG("[dk] WWHD_DK_WINDOW=%s ignored: WxH from 320x180 to 1920x1080", e);
        }
        if (c.mode != 2)
            if (const char* e = getenv("WWHD_DK_DOCKED_1080"); e && *e == '0') c.mode = 0;
        if (c.mode == 2)
            LOG("[dk] window: %ux%u in both modes (WWHD_DK_WINDOW); the game's 1280x720 picture is scaled into it", c.w, c.h);
        else if (c.mode == 1)
            LOG("[dk] window: docked 1920x1080, handheld 1280x720, the swapchain recreated when the mode changes; the game's "
                "1280x720 picture is scaled into it (WWHD_DK_DOCKED_1080=0: 1280x720 always, the old path)");
        else
            LOG("[dk] window: 1280x720 in both modes (WWHD_DK_DOCKED_1080=0, the old path; docked the system scales it)");
        return c;
    }();
    return c;
}
void window_wanted(uint32_t& w, uint32_t& h) {
    const WindowConfig& c = window_config();
    if (c.mode == 2) {
        w = c.w;
        h = c.h;
        return;
    }
    const bool big = c.mode == 1 && g_opMode.load(std::memory_order_relaxed) == 1;
    w = big ? 1920 : 1280;
    h = big ? 1080 : 720;
}
// the host loop: the operation mode, logged when it changes (appletMainLoop handled the applet message)
void poll_operation_mode() {
    const int docked = appletGetOperationMode() == AppletOperationMode_Console ? 1 : 0;
    const int before = g_opMode.exchange(docked, std::memory_order_relaxed);
    if (before == docked) return;
    uint32_t w, h;
    window_wanted(w, h);
    if (before < 0)
        LOG("[dk] operation mode: %s; window %ux%u", docked ? "docked (TV)" : "handheld", w, h);
    else
        LOG("[dk] operation mode changed (AppletMessage_OperationModeChanged): now %s; window %ux%u from the next present",
            docked ? "docked (TV)" : "handheld", w, h);
}
#ifdef WWHD_DEKO3D_DEBUG_LIB
constexpr bool kDebugLib = true;  // linked against libdeko3dd (CMakeLists.txt)
#else
constexpr bool kDebugLib = false;
#endif

DkSwapchain g_swapchain = nullptr;
DkImage g_swapImages[kSwapImages];
DkImage g_depth;
DkShader g_shaders[kShaderCount];
bool g_shaderOk[kShaderCount] = {};
DkShader g_presentShaders[2];  // the present pass of the game's picture (vertex, fragment)
bool g_presentOk = false;
// (yoshi-post-1231) YEXP_PRESENT_PLAIN=1: the plain fragment shader for pictures without FSR / sRGB / adjustments
DkShader g_presentPlainFs;
bool g_presentPlainOk = false;
// (read at its first use, the renderer's start: after the env file and --set= words are in the environment)
bool present_plain_word() {
    static const bool on = postcut::word_on(getenv("YEXP_PRESENT_PLAIN"));
    return on;
}
std::atomic<int> g_debugMessages{0};

// deko3d's messages. Only the debug library (libdeko3dd, WWHD_DEKO3D_DEBUG_LIB) calls this: its checks of
// every call, warnings (result DkResult_Success) and errors, after which it traps. The release library calls
// nothing on an error: it aborts with result 2359-xxxx (diagAbortWithResult), the log writer thread's last
// lines lost; hence the log_flush() before each creation and the queue checks in present().
void debug_message(void*, const char* context, DkResult result, const char* message) {
    if (result != DkResult_Success)  // a trap follows: the error ends the process here, readably
        fatal("[dk] deko3d error in %s: result %d: %s (frame %llu)", context ? context : "?", int(result),
              message ? message : "", (unsigned long long)R.frame + 1);
    const int n = g_debugMessages.fetch_add(1);
    if (n < 200) LOG("[dk] deko3d %s: %s", context ? context : "?", message ? message : "");
    else if (n == 200) LOG("[dk] deko3d: more messages, not logged");
}

// deko3d aborts on any call that touches a queue in an error state (a GPU fault: submit, acquire, present,
// flush): checked before each, the error ends the process with the frame and the counts in the log
void check_queue(const char* before, uint64_t frame) {
    if (!dkQueueIsInErrorState(R.queue)) return;
    const Renderer::Counts& c = R.counts;
    fatal("[dk] the deko3d queue is in an error state (a GPU fault) before %s of frame %llu; deko3d messages %d; "
          "GX2 so far: %llu draws (%llu executed), %llu clears, %llu surface copies, %llu scan copies",
          before, (unsigned long long)frame, g_debugMessages.load(), (unsigned long long)c.draws,
          (unsigned long long)R.drawCount, (unsigned long long)c.clears, (unsigned long long)c.copies,
          (unsigned long long)c.scans);
}

void load_shaders() {
    static const struct {
        const uint8_t* data;
        size_t size;
        const char* name;
    } kEmbedded[kShaderCount] = {
        {text_vsh_dksh, text_vsh_dksh_size, "text_vsh"},          {text_fsh_dksh, text_fsh_dksh_size, "text_fsh"},
        {imgui_vsh_dksh, imgui_vsh_dksh_size, "imgui_vsh"},       {imgui_fsh_dksh, imgui_fsh_dksh_size, "imgui_fsh"},
        {depth_fsh_dksh, depth_fsh_dksh_size, "depth_fsh"},        {fxaa_fsh_dksh, fxaa_fsh_dksh_size, "fxaa_fsh"},
        {detail_fsh_dksh, detail_fsh_dksh_size, "detail_fsh"},
        {phase_fsh_dksh, phase_fsh_dksh_size, "phase_fsh"},
        {diagonal_fsh_dksh, diagonal_fsh_dksh_size, "diagonal_fsh"},
        {softlimit_fsh_dksh, softlimit_fsh_dksh_size, "softlimit_fsh"},
    };
    size_t bytes = 0;
    int ok = 0;
    for (int i = 0; i < kShaderCount; i++) {
        g_shaderOk[i] = code_load(g_shaders[i], kEmbedded[i].data, uint32_t(kEmbedded[i].size), kEmbedded[i].name);
        ok += g_shaderOk[i];
        bytes += kEmbedded[i].size;
    }
    g_presentOk = code_load(g_presentShaders[0], present_vsh_dksh, uint32_t(present_vsh_dksh_size), "present_vsh") &&
                  code_load(g_presentShaders[1], present_fsh_dksh, uint32_t(present_fsh_dksh_size), "present_fsh");
    bytes += present_vsh_dksh_size + present_fsh_dksh_size;
    if (present_plain_word() && g_presentOk) {  // (yoshi-post-1231) loaded only with the word: off, nothing changes
        g_presentPlainOk = code_load(g_presentPlainFs, presentplain_fsh_dksh, uint32_t(presentplain_fsh_dksh_size), "presentplain_fsh");
        bytes += presentplain_fsh_dksh_size;
        LOG("[dk] YEXP_PRESENT_PLAIN: the plain present shader %s", g_presentPlainOk ? "loaded" : "NOT loaded: present_fsh for every picture");
    }
    LOG("[dk] embedded shaders: %d of %d loaded, present pass %s (%zu bytes of DKSH)", ok, int(kShaderCount),
        g_presentOk ? "loaded" : "NOT loaded: the game's picture cannot be shown", bytes);
}

ImageAlloc g_swapMem[kSwapImages], g_depthMem;

void init_image(DkImage& image, ImageAlloc& mem, DkImageFormat format, uint32_t flags, const char* what) {
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, R.device);
    m.flags = flags;
    m.format = format;
    m.dimensions[0] = g_winW;
    m.dimensions[1] = g_winH;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &m);
    mem = image_alloc(uint32_t(dkImageLayoutGetSize(&layout)), dkImageLayoutGetAlignment(&layout));
    dkImageInitialize(&image, &layout, mem.block, mem.offset);
    LOG("[dk] %s: %ux%u, %u KiB at image heap offset 0x%X", what, g_winW, g_winH, mem.size >> 10, mem.offset);
}

void init_swapchain() {
    const DkImage* images[kSwapImages];
    for (uint32_t i = 0; i < kSwapImages; i++) {
        char what[48];
        snprintf(what, sizeof what, "swapchain image %u (RGBA8)", i);
        init_image(g_swapImages[i], g_swapMem[i], DkImageFormat_RGBA8_Unorm,
                   DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_HwCompression, what);
        images[i] = &g_swapImages[i];
    }
    init_image(g_depth, g_depthMem, DkImageFormat_Z24S8, DkImageFlags_UsageRender | DkImageFlags_HwCompression,
               "present pass depth buffer (Z24S8)");
    DkSwapchainMaker m;
    dkSwapchainMakerDefaults(&m, R.device, nwindowGetDefault(), images, kSwapImages);
    LOG("[dk] creating the swapchain on the default window");
    log_flush();  // a failed creation aborts (debug_message)
    g_swapchain = dkSwapchainCreate(&m);
    dkSwapchainSetSwapInterval(g_swapchain, 1);
    u32 nw = 0, nh = 0;
    nwindowGetDimensions(nwindowGetDefault(), &nw, &nh);
    LOG("[dk] swapchain: %u RGBA8 images of %ux%u on the default window (%ux%u), swap interval 1 until the first present (frame_pacing)", kSwapImages, g_winW,
        g_winH, nw, nh);
}

// a new window size (the operation mode changed): the GPU finishes what was submitted (the previous present
// passes into the old images), the old swapchain releases the window's buffers (nwindowReleaseBuffers), and new
// images and a new swapchain of the new size take their place (deko3d sets the window's dimensions from them,
// nwindowSetDimensions). The old images' memory is freed once the GPU is done with this frame. The next present
// sets the swap interval again (frame_pacing, #23: the game's, 2 at 30 fps); relaxed vsync is gx2_core's own
// pacing (steady clock, 59.94 Hz), the same in both modes.
void resize_window(uint32_t w, uint32_t h, uint64_t frame) {
    const uint64_t t0 = now_ns();
    const uint32_t ow = g_winW, oh = g_winH;
    check_queue("recreating the swapchain", frame);
    dkQueueWaitIdle(R.queue);
    const uint64_t t1 = now_ns();
    dkSwapchainDestroy(g_swapchain);
    g_swapchain = nullptr;
    for (uint32_t i = 0; i < kSwapImages; i++) image_free_later(g_swapMem[i]);
    image_free_later(g_depthMem);
    g_winW = w;
    g_winH = h;
    init_swapchain();
    g_windowResizes++;
    LOG("[dk] frame %llu: window %ux%u -> %ux%u: swapchain recreated in %.1f ms (GPU idle wait %.1f ms), swap interval set again at the next present",
        (unsigned long long)frame, ow, oh, w, h, double(now_ns() - t0) / 1e6, double(t1 - t0) / 1e6);
}

// ---- state for the renderer's own passes
// (swhd-base) into any command buffer: the loading screen's start-up frames record into their own
void bind_pass_state_on(DkCmdBuf cmd, bool blend, bool depthTest) {
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmd, &rs);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkColorStateSetBlendEnable(&cs, 0, blend);
    dkCmdBufBindColorState(cmd, &cs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    dkCmdBufBindColorWriteState(cmd, &cw);
    DkBlendState bs;
    dkBlendStateDefaults(&bs);
    dkBlendStateSetFactors(&bs, DkBlendFactor_SrcAlpha, DkBlendFactor_InvSrcAlpha, DkBlendFactor_One,
                           DkBlendFactor_InvSrcAlpha);
    dkCmdBufBindBlendStates(cmd, 0, &bs, 1);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = depthTest;
    ds.depthWriteEnable = depthTest;
    ds.depthCompareOp = DkCompareOp_Less;
    dkCmdBufBindDepthStencilState(cmd, &ds);
}
void bind_pass_state(bool blend, bool depthTest) { bind_pass_state_on(R.cmd, blend, depthTest); }

void set_view(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    const DkViewport vp = {float(x), float(y), float(w), float(h), 0.0f, 1.0f};
    const DkScissor sc = {x, y, w, h};
    dkCmdBufSetViewports(R.cmd, 0, &vp, 1);
    dkCmdBufSetScissors(R.cmd, 0, &sc, 1);
}

bool bind_shaders(ShaderId vs, ShaderId fs) {
    if (!g_shaderOk[vs] || !g_shaderOk[fs]) return false;
    const DkShader* sh[] = {&g_shaders[vs], &g_shaders[fs]};
    dkCmdBufBindShaders(R.cmd, DkStageFlag_GraphicsMask, sh, 2);
    return true;
}

// ---- text: the FPS counter's 3x5 pixel font (as the OpenGL renderer's), one draw per text box
uint32_t glyph_bits(char c) {
    static const struct { char c; const char* rows; } kFont[] = {
        {'0', "111101101101111"}, {'1', "010110010010111"}, {'2', "111001111100111"}, {'3', "111001111001111"},
        {'4', "101101111001001"}, {'5', "111100111001111"}, {'6', "111100111101111"}, {'7', "111001001001001"},
        {'8', "111101111101111"}, {'9', "111101111001111"}, {'A', "010101111101101"}, {'B', "110101110101110"},
        {'C', "011100100100011"}, {'D', "110101101101110"}, {'E', "111100110100111"}, {'F', "111100110100100"},
        {'G', "011100101101011"}, {'H', "101101111101101"}, {'I', "111010010010111"}, {'J', "001001001101010"},
        {'K', "101101110101101"}, {'L', "100100100100111"}, {'M', "101111111101101"}, {'N', "110101101101101"},
        {'O', "010101101101010"}, {'P', "110101110100100"}, {'Q', "010101101110011"}, {'R', "110101110101101"},
        {'S', "011100010001110"}, {'T', "111010010010010"}, {'U', "101101101101111"}, {'V', "101101101101010"},
        {'W', "101101111111101"}, {'X', "101101010101101"}, {'Y', "101101010010010"}, {'Z', "111001010100111"},
        {'%', "101001010100101"}, {':', "000010000010000"}, {'/', "001001010100100"}, {'-', "000000111000000"},
        {'.', "000000000000010"}, {',', "000000000010100"}, {'=', "000111000111000"}, {'(', "010100100100010"},
        {')', "010001001001010"}, {'>', "100010001010100"}, {'<', "001010100010001"}, {'+', "000010111010000"},
    };
    for (auto& g : kFont)
        if (g.c == c) {
            uint32_t bits = 0;
            for (int i = 0; i < 15; i++) bits = bits << 1 | uint32_t(g.rows[i] == '1');
            return bits;
        }
    return 0;  // space and anything else
}

struct TextUbo {  // text_fsh.glsl, std140
    float box[4];
    int32_t grid[4];
    float fg[4], bg[4];
    uint32_t glyphs[768];  // uvec4 glyphs[192]: character i in component i & 3 of entry i >> 2
};
static_assert(offsetof(TextUbo, box) == 0 && offsetof(TextUbo, grid) == 16 && offsetof(TextUbo, fg) == 32 &&
                  offsetof(TextUbo, bg) == 48 && offsetof(TextUbo, glyphs) == 64 && sizeof(TextUbo) == 64 + 768 * 4,
              "TextUbo must match text_fsh.glsl's std140 block");

// start-up self-test of the FPS counter's data: the glyph bits of the characters it shows, the TextUbo
// offsets next to the std140 offsets text_fsh.glsl reads, and the shader's lookup replayed on the CPU for
// a sample line (the characters read back from the packed words, as text_fsh selects them)
void text_self_test() {
    std::string bits;
    for (const char* c = "0123456789FPS."; *c; c++) {
        char b[16];
        snprintf(b, sizeof b, " %c=%04X", *c, glyph_bits(*c));
        bits += b;
    }
    LOG("[dk] FPS counter self-test: glyph bits (3x5, row 0 in bits 14-12)%s", bits.c_str());
    const size_t off[5] = {offsetof(TextUbo, box), offsetof(TextUbo, grid), offsetof(TextUbo, fg), offsetof(TextUbo, bg),
                           offsetof(TextUbo, glyphs)};
    static const size_t kStd140[5] = {0, 16, 32, 48, 64};
    const bool layoutOk = !memcmp(off, kStd140, sizeof off);
    LOG("[dk] FPS counter self-test: TextUbo offsets box %zu grid %zu fg %zu bg %zu glyphs %zu, size %zu (text_fsh.glsl "
        "std140: 0 16 32 48 64, size 3136): %s", off[0], off[1], off[2], off[3], off[4], sizeof(TextUbo),
        layoutOk ? "match" : "MISMATCH");
    // the shader's lookup: entry i >> 2, component i & 3, bit (4 - row) * 3 + (2 - column)
    const std::string sample = "30.0 FPS";
    TextUbo t{};
    for (size_t i = 0; i < sample.size(); i++) t.glyphs[i] = glyph_bits(sample[i]);
    std::string back;
    for (int i = 0; i < int(sample.size()); i++) {
        const uint32_t* q = &t.glyphs[(i >> 2) * 4];
        const uint32_t g = q[i & 3];
        char found = '?';
        for (const char* c = " 0123456789FPS."; *c; c++)
            if (glyph_bits(*c) == g) {
                found = *c;
                break;
            }
        back += found;
    }
    LOG("[dk] FPS counter self-test: \"%s\" packed and read back as \"%s\": %s", sample.c_str(), back.c_str(),
        back == sample ? "ok" : "MISMATCH");
}

// lines at (left, top) in window pixels, `scale` window pixels per font pixel
void draw_text(int left, int top, int scale, const std::vector<std::string>& lines, const float fg[4], const float bg[4]) {
    if (lines.empty() || !bind_shaders(kTextVs, kTextFs)) return;
    int columns = 0;
    for (auto& l : lines) columns = std::max(columns, int(l.size()));
    const int rows = std::min(int(lines.size()), 768 / std::max(columns, 1));
    constexpr uint32_t kUboSize = (sizeof(TextUbo) + 255) & ~255u;
    StreamAlloc u = stream_alloc(kUboSize, DK_UNIFORM_BUF_ALIGNMENT);
    if (!u) return;
    TextUbo t{};
    t.box[0] = float(left);
    t.box[1] = float(top);
    t.box[2] = float(scale);
    t.grid[0] = columns;
    t.grid[1] = rows;
    memcpy(t.fg, fg, sizeof t.fg);
    memcpy(t.bg, bg, sizeof t.bg);
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < int(lines[size_t(r)].size()); c++) t.glyphs[r * columns + c] = glyph_bits(lines[size_t(r)][size_t(c)]);
    memcpy(u.cpu, &t, sizeof t);
    const int w = (columns * 4 + 1) * scale, h = (rows * 6 + 1) * scale;
    bind_pass_state(true, false);
    set_view(uint32_t(left), uint32_t(top), uint32_t(std::min<int>(w, int(g_winW) - left)),
             uint32_t(std::min<int>(h, int(g_winH) - top)));
    const DkBufExtents ubo = {u.gpu, kUboSize};
    dkCmdBufBindUniformBuffers(R.cmd, DkStage_Fragment, 0, &ubo, 1);
    dkCmdBufBindVtxAttribState(R.cmd, nullptr, 0);
    dkCmdBufBindVtxBufferState(R.cmd, nullptr, 0);
    dkCmdBufDraw(R.cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
}

// ---- performance overlay in the top-left corner (WWHD_FPS, the OpenGL renderer's counter)
std::atomic<int> g_fpsMode{-1};  // -1: not read yet
int overlay_mode() {
    int mode = g_fpsMode.load(std::memory_order_relaxed);
    if (mode < 0) {
        const char* e = getenv("WWHD_FPS");
        if (!(e && *e)) e = getenv("SCBL_SHOW_FPS");  // (scbl-nx) the same: 1 the frame rate, 2 also the loads
        mode = e && *e ? atoi(e) : 0;  // off for players; the Switch tab or WWHD_FPS turn it on
        int expected = -1;
        if (!g_fpsMode.compare_exchange_strong(expected, mode)) mode = expected;
    }
    return mode;
}

#ifdef YEXP_HOME
// (swhd-base) YEXP_HUD_LOAD (yexp/yexp_hudload.h): one timestamp at the frame's first command and one at its last, in a
// ring of slots; a slot is read when its turn comes again (8 frames on: its frame's fence passed long before). The time
// between the two includes the GPU's waits for the frame's later submits, so with a slow CPU it reads high.
struct HudGpu {
    uint64_t n = 0;          // frames started
    uint32_t slot = 0;
    bool open = false;
    yexp::hud::Window window;
    yexp::hud::Values shown;
    std::vector<std::string> text;
    uint64_t roleNs[yexp::kRoles] = {};
    uint64_t costNs = 0;
    uint32_t updates = 0;
    static size_t offset(uint32_t s) { return kQuerySize + kOcclusionQuerySize + size_t(s) * 32; }
    static void report(uint32_t s, uint32_t which) {
        dkCmdBufReportCounter(R.cmd, DkCounter_Timestamp, query_memory().gpu + DkGpuAddr(offset(s) + which * 16));
    }
    void frame_start(double tickScale) {
        static_assert(yexp::hud::kGpuSlots * 32 <= kHudQuerySize);
        const uint64_t t0 = now_ns();
        const bool used = yexp::hud::slot_written(n);
        slot = uint32_t(n++ % yexp::hud::kGpuSlots);
        uint8_t* const p = query_memory().cpu + offset(slot);
        uint64_t a, b, ticks;
        memcpy(&a, p + 8, 8);
        memcpy(&b, p + 24, 8);
        if (used && yexp::hud::gpu_span(a, b, ticks)) window.gpu(double(ticks) * tickScale / 1e6);
        memset(p, 0, 32);
        report(slot, 0);
        open = true;
        costNs += now_ns() - t0;
    }
    void frame_end() {
        if (!open) return;
        const uint64_t t0 = now_ns();
        report(slot, 1);
        open = false;
        window.frame();
        if (!window.startNs) {
            window.restart(t0);
            yexp::role_cpu_ns(roleNs);
            yexp::hud::start();
        } else if (window.due(t0))
            update(t0);
        costNs += now_ns() - t0;
    }
    void update(uint64_t now) {
        const double frames = double(window.frames), frameMs = window.frame_ms(now), gpuMs = window.gpu_ms();
        uint64_t ns[yexp::kRoles];
        yexp::role_cpu_ns(ns);
        auto perFrame = [&](int r) {
            const int64_t d = yexp::hud::advance(roleNs[r], ns[r]);
            return d < 0 ? -1.0 : double(d) / 1e6 / frames;
        };
        yexp::hud::Values v;
        yexp::hud::fill(v);
        v.mainMs = yexp::hud::smooth(shown.mainMs, perFrame(yexp::kRoleMain));
        v.renderMs = yexp::hud::smooth(shown.renderMs, perFrame(yexp::kRoleRender));
        v.guestMs = yexp::hud::smooth(shown.guestMs, perFrame(yexp::kRoleGuest));
        v.gpuMs = yexp::hud::smooth(shown.gpuMs, gpuMs);
        v.gpuPct = yexp::hud::smooth(shown.gpuPct, yexp::hud::gpu_percent(gpuMs, frameMs));
        memcpy(roleNs, ns, sizeof roleNs);
        shown = v;
        text = yexp::hud::lines(v);
        window.restart(now);
        if (++updates % 10 == 1) {  // every 5 s: the lines in the log, with what gathering them cost the render thread
            std::string all;
            for (const std::string& l : text) all += (all.empty() ? "" : " | ") + l;
            LOG("[hud] %s | render thread cost %.4f ms/frame", all.c_str(), double(costNs) / 1e6 / double(n));
        }
    }
} hudGpu;
#endif

struct OverlayStats {
    double renderBusy = -1, gpuBusyPct = -1, draws = 0;
} overlayStats;

void draw_fps() {
    const int mode = overlay_mode();
    if (mode <= 0) return;
    static uint64_t windowStart = now_ns(), windowFrame = R.frame;
    static double fps = 0;
    const uint64_t now = now_ns();
    if (now - windowStart >= 500'000'000) {
        fps = double(R.frame - windowFrame) * 1e9 / double(now - windowStart);
        windowStart = now;
        windowFrame = R.frame;
    }
    std::vector<std::string> lines;
    char b[32];
#ifdef YEXP_HOME  // (yoshi-exp) with the mean time between presented frames; at the start also how to leave
    snprintf(b, sizeof b, "%.1f FPS %.1f MS", fps, fps > 0 ? 1000.0 / fps : 0.0);
    lines.push_back(b);
    yexp::overlay_lines(lines);  // (yexp30fix) the frame mode, the key hints all the time, a chord's count down
    if (yexp::exit_shown()) lines.push_back("EXITING...");
#else
    snprintf(b, sizeof b, "%.1f FPS", fps);
    lines.push_back(b);
#endif
    if (mode >= 2) {
        auto& s = overlayStats;
        if (s.renderBusy >= 0) {
            snprintf(b, sizeof b, "RT %.0f%% DR %.0f", s.renderBusy / 10, s.draws);
            lines.push_back(b);
        }
        if (s.gpuBusyPct >= 0) {
            snprintf(b, sizeof b, "GPU BUSY %.0f%%", s.gpuBusyPct);
            lines.push_back(b);
        }
    }
    {  // (this fork) shaders being compiled: for the draws of this place, and the background list
        size_t forDraws = 0, background = 0;
        shader_queue(forDraws, background);
        if (forDraws) {
            snprintf(b, sizeof b, "SHADERS %zu", forDraws);
            lines.push_back(b);
        }
        if (background_shaders::running()) {
            const background_shaders::CardState c = background_shaders::card();
            const char* wait = background_shaders::paused() ? " WAIT" : "";
            if (c.phase == background_shaders::CardState::kCompiling && c.total)
                snprintf(b, sizeof b, "BG SHADERS %.0f%%%s", 100.0 * double(c.done) / double(c.total), wait);
            else
                snprintf(b, sizeof b, "BG SHADERS READ%s", wait);
            lines.push_back(b);
        } else if (background) {
            snprintf(b, sizeof b, "BG SHADERS %zu", background);
            lines.push_back(b);
        }
    }
    static const float fg[4] = {1.0f, 0.95f, 0.35f, 1.0f}, bg[4] = {0, 0, 0, 0.6f};
    const int scale = std::max(2, int(g_winH) / 180), margin = std::max(4, int(g_winH) / 90);  // 4 and 8 at 720, 6 and 12 at 1080
    draw_text(margin, margin, scale, lines, fg, bg);
#ifdef YEXP_HOME  // (swhd-base) the load lines in a smaller box under the counter's
    if (yexp::hud::enabled() && !hudGpu.text.empty()) {
        const uint64_t t0 = now_ns();
        draw_text(margin, margin + (int(lines.size()) * 6 + 1) * scale, std::max(2, scale - 1), hudGpu.text, fg, bg);
        hudGpu.costNs += now_ns() - t0;
    }
#endif
}

// ---- picture adjustments (gfx/switch_renderer.h): kept for the present pass of the game's picture
// (P2)
std::mutex g_gradeMu;
gfxsw::PictureGrade g_gradeSet;
bool g_gradeChanged = false;
gfxsw::PictureGrade picture_grade() {
    {
        std::lock_guard<std::mutex> lk(g_gradeMu);
        if (g_gradeChanged) return g_gradeSet;
    }
    static const gfxsw::PictureGrade g = [] {
        gfxsw::PictureGrade g;
        auto read = [](const char* name, float& v, float lo, float hi) {
            const char* e = getenv(name);
            if (!e || !*e) return;
            v = std::clamp(strtof(e, nullptr), lo, hi);
            LOG("[dk] %s=%.2f", name, v);
        };
        read("WWHD_EXPOSURE", g.exposure, 0.25f, 4.0f);
        read("WWHD_CONTRAST", g.contrast, 0.0f, 2.0f);
        read("WWHD_SATURATION", g.saturation, 0.0f, 3.0f);
        read("WWHD_GAMMA", g.gamma, 0.5f, 2.0f);
        return g;
    }();
    return g;
}

// ---- the game's TV picture into the window: fit 16:9 (bars around other shapes), row 0 at the top, with
// the picture adjustments and, for an sRGB TV format, sRGB encoding (as gfx/gl present)
struct PresentUbo {  // present_fsh.glsl, std140
    float grade[4];
    int32_t encode[4];  // x: encode as sRGB (sRGB TV format); y: the image is sRGB (sampling decoded it); z: FSR 1 (1 EASU, 2 RCAS)
};
// where the picture went in the window (GamePad touch, gfxsw::gamepad_touch): x, y, w, h; w 0 while the
// GamePad picture is not the one shown
std::atomic<int> g_padRect[4] = {0, 0, 0, 0};
std::atomic<bool> g_gamepadView{true};  // the GamePad picture (the controller acts as the GamePad by default)
// FSR 1 (gfxsw::fsr; SCBL_FSR in env.txt or the pause menu's row, scbl/settings_menu.cpp): RCAS sharpening. (scbl-nx) A
// picture smaller than the window goes through it too, its taps filtered: EASU took 6.3 ms of a 33 ms frame at the
// handheld's 460 MHz, this 2.7, and from 0.75 on they look alike. SCBL_FSR=2: EASU for those, as before 2026-12-23
const bool g_easu = [] {
    const char* e = getenv("SCBL_FSR");
    return e && atoi(e) == 2;
}();
std::atomic<bool> g_fsr{[] {
    const char* e = getenv("SCBL_FSR");
    return !(e && *e && atoi(e) == 0);  // (on unless SCBL_FSR=0, 2026-12-01)
}()};
std::atomic<bool> g_gamepadPip{false};  // the GamePad picture in a corner of the TV's (gfxsw::gamepad_pip)
// (asa-look) the GamePad picture popped up in the middle, 80 % (gfxsw::toggle_gamepad_popup; platform/pad_popup.h)
std::atomic<bool> g_gamepadPopup{false};
std::atomic<const char*> g_popupButton{nullptr};  // the toggle's button while the word is on (the hint names it)
std::atomic<float> g_popupProgress{0.0f};          // how far a hold of it is
std::atomic<uint64_t> g_popupToggles{0};           // toggles so far (the first-use hint goes once one happened)
// (input-lib) the pointer's cursor and the last touch's dot over the GamePad panel (gfxsw::set_gamepad_pointer)
std::atomic<bool> g_pointerShown{false};
std::atomic<float> g_pointerPos[2] = {0.5f, 0.5f};
std::atomic<float> g_touchMark[3] = {0.0f, 0.0f, 0.0f};  // alpha, u, v
// FSR's taps expect values in 0..1 and the exposure after them (present_fsh.glsl): UNORM and sRGB pictures only.
// (FormatInfo::FLOAT is the type the shader sees: UNORM, SNORM and float formats alike)
bool unorm_picture(const Surface& s) {
    if (s.fmt.kind != FormatInfo::FLOAT || (s.format & 0x200)) return false;  // integer, or SNORM (GX2 flag 0x200)
    switch (s.fmt.image) {
    case DkImageFormat_R16_Float: case DkImageFormat_R32_Float: case DkImageFormat_RG16_Float: case DkImageFormat_RG32_Float:
    case DkImageFormat_RG11B10_Float: case DkImageFormat_RGBA16_Float: case DkImageFormat_RGBA32_Float: return false;
    default: return true;
    }
}
// (asa-look) the GamePad pop-up's hint, bottom left over the TV picture: what the held button does, for the first 12 s
// the TV picture is shown and until the first toggle; while the button is held (any time), how far the hold is.
void draw_popup_hint(bool tvShown) {
    const char* button = g_popupButton.load(std::memory_order_relaxed);
    if (!button || !tvShown) return;
    static uint64_t firstShown = 0;
    const uint64_t now = now_ns();
    if (!firstShown) firstShown = now;
    const float progress = g_popupProgress.load(std::memory_order_relaxed);
    const bool intro = g_popupToggles.load(std::memory_order_relaxed) == 0 && now - firstShown < 12'000'000'000ull;
    if (!intro && progress <= 0.0f) return;
    char b[64];
    const bool popped = g_gamepadPopup.load(std::memory_order_relaxed);
    if (progress > 0.0f)
        snprintf(b, sizeof b, "%s GAMEPAD PANEL %.0f%%", popped ? "SMALLER" : "BIGGER", double(progress) * 100.0);
    else
        snprintf(b, sizeof b, "HOLD %s: BIG GAMEPAD PANEL", button);
    std::string line = b;
    for (char& c : line) c = char(toupper((unsigned char)c));
    static const float fg[4] = {1.0f, 1.0f, 1.0f, 1.0f}, bg[4] = {0, 0, 0, 0.6f};
    const int scale = std::max(2, int(g_winH) / 240), margin = std::max(4, int(g_winH) / 90);
    draw_text(margin, int(g_winH) - margin - 7 * scale, scale, {line}, fg, bg);
}

// (input-lib) over the GamePad panel where it was drawn (g_padRect): the dot where the guest got its last touch
// (fading), and the pointer's cursor on top of it. Glyphs of the overlay font (a cell is 4 x 6 font pixels).
void draw_pad_pointer() {
    const int rx = g_padRect[0], ry = g_padRect[1], rw = g_padRect[2], rh = g_padRect[3];
    if (rw <= 0 || rh <= 0) return;
    static const float none[4] = {0, 0, 0, 0};
    const int scale = std::max(3, int(g_winH) / 180);
    const auto glyph = [&](float u, float v, const char* g, const float fg[4]) {
        const int x = rx + int(u * float(rw)) - (5 * scale) / 2, y = ry + int(v * float(rh)) - (7 * scale) / 2;
        if (x < 0 || y < 0 || x + 5 * scale > int(g_winW) || y + 7 * scale > int(g_winH)) return;
        draw_text(x, y, scale, {std::string(g)}, fg, none);
    };
    if (const float a = g_touchMark[0].load(std::memory_order_relaxed); a > 0.0f) {
        const float fg[4] = {1.0f, 0.85f, 0.1f, std::min(a, 1.0f)};
        glyph(g_touchMark[1].load(std::memory_order_relaxed), g_touchMark[2].load(std::memory_order_relaxed), "O", fg);
    }
    if (g_pointerShown.load(std::memory_order_relaxed)) {
        static const float fg[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        glyph(g_pointerPos[0].load(std::memory_order_relaxed), g_pointerPos[1].load(std::memory_order_relaxed), "+", fg);
    }
}

// `corner`: the picture in the window's bottom right corner, a third of its width (the GamePad picture-in-picture)
bool draw_picture(const PresentSource& src, bool capture, bool corner = false) {
    if (!g_presentOk || !src.surface || !src.width || !src.height) return false;
    commit_descriptors();  // present_source wrote the picture's view into kPresentImageId
    // (yexpgpucut) the place as before, computed by gpucut::picture_rect (present() asks it too: YEXP_PRESENT_TRIM)
    gpucut::Rect place = gpucut::picture_rect(src.width, src.height, g_winW, g_winH, corner);
    const bool popup = g_gamepadPopup.load(std::memory_order_relaxed);
    if (corner && popup) {  // (asa-look) the popped-up GamePad panel instead of the corner
        const padpopup::Rect r = padpopup::popped_rect(src.width, src.height, float(g_winW), float(g_winH));
        place = {int(r.x), int(r.y), int(r.w), int(r.h)};
    }
    const int x = place.x, y = place.y, w = place.w, h = place.h;
    const bool pad = src.imageId == kGamepadImageId;
    // (asa review) the TV picture under a GamePad corner leaves the corner's touch rectangle alone: the corner draw that
    // follows sets it (the present clears it when no corner is drawn), so the input thread never reads a zero width
    // for a frame and drops a corner touch (touchtv::route_corner latches the first sample)
    if (pad || corner || !(g_gamepadPip.load(std::memory_order_relaxed) || popup)) {
        g_padRect[0] = x, g_padRect[1] = y, g_padRect[3] = h;
        g_padRect[2] = pad ? w : 0;
    }
    constexpr uint32_t kUboSize = (sizeof(PresentUbo) + 255) & ~255u;
    StreamAlloc u = stream_alloc(kUboSize, DK_UNIFORM_BUF_ALIGNMENT);
    if (!u) return false;
    const gfxsw::PictureGrade g = picture_grade();
    const bool encode = R.tvSrgb.load(std::memory_order_relaxed);
    // a picture of the window's size is copied pixel for pixel; others are filtered (or, with FSR, upscaled by EASU
    // when the picture is smaller than its place in the window)
    const bool exact = src.pw == uint32_t(w) && src.ph == uint32_t(h);
    const bool unorm = unorm_picture(*src.surface);
    const int fsr = g_fsr.load(std::memory_order_relaxed) && unorm
                        ? (exact ? 2 : src.pw < uint32_t(w) && src.ph < uint32_t(h) ? (g_easu ? 1 : 2) : 0)
                        : 0;
    static int fsrLogged = -1;
    if (!corner && fsr != fsrLogged) {
        fsrLogged = fsr;
        LOG("[dk] present: FSR 1 %s (%s picture %ux%u%s in %dx%d)",
            fsr == 1 ? "EASU upscale" : fsr == 2 ? (exact ? "RCAS sharpening" : "filtered upscale with RCAS sharpening") : "not applied", pad ? "GamePad" : "TV", src.pw, src.ph,
            unorm ? "" : ", not UNORM", w, h);
    }
    PresentUbo p{{g.exposure, g.contrast, g.saturation, g.gamma}, {encode ? 1 : 0, src.srgb ? 1 : 0, fsr, 0}};
    memcpy(u.cpu, &p, sizeof p);
    static int encoded = -1;
    if (!pad && int(encode) * 2 + int(src.srgb) != encoded) {
        encoded = int(encode) * 2 + int(src.srgb);
        LOG("[dk] presenting the game's picture (%ux%u, GX2 format %03X%s) with %s", src.width, src.height,
            src.surface->format, src.srgb ? ", sRGB" : "", encode ? "sRGB encoding (sRGB TV format)" : "no encoding");
    }
    const bool integer = src.surface->fmt.kind != FormatInfo::FLOAT;
    const DkResHandle tex =
        dkMakeTextureHandle(src.imageId, exact || integer ? kPresentNearestSamplerId : kPresentLinearSamplerId);
    bind_pass_state(false, false);
    set_view(uint32_t(x), uint32_t(y), uint32_t(w), uint32_t(h));
    // (yoshi-post-1231) YEXP_PRESENT_PLAIN: the same pixels from the small shader when nothing but the exposure applies
    const float gradeV[4] = {g.exposure, g.contrast, g.saturation, g.gamma};
    const bool plain = g_presentPlainOk && postcut::present_plain(true, fsr, encode, src.srgb, gradeV);
    static int plainLogged = -1;
    if (g_presentPlainOk && int(plain) != plainLogged) {
        plainLogged = int(plain);
        LOG("[dk] present: %s shader (%s picture)", plain ? "the plain" : "the full", pad ? "GamePad" : "TV");
    }
    const DkShader* sh[] = {&g_presentShaders[0], plain ? &g_presentPlainFs : &g_presentShaders[1]};
    dkCmdBufBindShaders(R.cmd, DkStageFlag_GraphicsMask, sh, 2);
    const DkBufExtents ubo = {u.gpu, kUboSize};
    dkCmdBufBindUniformBuffers(R.cmd, DkStage_Fragment, 0, &ubo, 1);
    dkCmdBufBindTextures(R.cmd, DkStage_Fragment, 0, &tex, 1);
    dkCmdBufBindVtxAttribState(R.cmd, nullptr, 0);
    dkCmdBufBindVtxBufferState(R.cmd, nullptr, 0);
    dkCmdBufDraw(R.cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
    if (capture)
        LOG("[dk] capture frame %llu: presented %s (image %ux%u, descriptor %u) at %d,%d %dx%d", (unsigned long long)R.frame + 1,
            trace_name(src.surface).c_str(), src.pw, src.ph, src.imageId, x, y, w, h);
    return true;
}

// ---- (swhd-base) YEXP_LOADSCREEN: the title's boot picture (meta/bootTvTex.tga) until the game's first picture,
// as the Wii U shows it (yexp/yexp_loadscreen.h). Image descriptor kLoadscreenImageId, sampler 1 (linear, clamped),
// drawn by the present shaders with a neutral grade. Its memory goes at the first game picture.
yexp_loadscreen::State g_load;
DkImage g_loadImage;
ImageAlloc g_loadMem;
DkMemBlock g_loadUbo = nullptr;  // the present shaders' uniforms for it (neutral grade, no encoding), 4 KiB
uint32_t g_loadW = 0, g_loadH = 0;
uint64_t g_loadStartNs = 0, g_loadBootEndNs = 0;
uint64_t g_loadUboFreeFrame = 0;  // the frame from which the uniform block is no longer read (Done + frames in flight)

// in init(), after the swapchain, before the shader pack: reads and uploads the picture (waits for the GPU once)
void loadscreen_init() {
    using namespace yexp_loadscreen;
    g_loadStartNs = now_ns();
    const bool on = enabled(getenv("YEXP_LOADSCREEN"));
    if (!on) {
        LOG("[loadscreen] off (YEXP_LOADSCREEN=0): black start-up screen with the bar mid-screen");
        g_load.start(false, false);
        return;
    }
    const std::string path = boot_picture_path(config::game_dir, getenv("YEXP_LOADSCREEN_FILE"));
    std::vector<uint8_t> bytes;
    Image im;
    const char* why = nullptr;
    try {  // (a big or odd file: the black screen, never the end of the start-up)
        why = path.empty() ? "no meta/bootTvTex.tga in the game folder"
              : !read_file(path, bytes) ? "cannot be read (or over 32 MiB)"
              : !decode_tga(bytes.data(), bytes.size(), im) ? "not a TGA this reader takes"
              : !g_presentOk ? "the present shaders did not load"
              : uint64_t(im.w) * im.h > 1920ull * 1080 ? "larger than 1920x1080" : nullptr;
    } catch (const std::exception&) {
        why = "out of memory reading it";
    }
    if (why) {
        LOG("[loadscreen] none: %s (%s): black start-up screen", path.empty() ? config::game_dir.c_str() : path.c_str(), why);
        g_load.start(true, false);
        return;
    }
    bytes = {};
    const uint64_t t1 = now_ns();
    // the picture: an RGBA8 image in the image heap, filled from a staging block by the copy engine
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, R.device);
    m.format = DkImageFormat_RGBA8_Unorm;
    m.dimensions[0] = im.w;
    m.dimensions[1] = im.h;
    image_tile_size_fix(m, im.h);
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &m);
    g_loadMem = image_alloc(uint32_t(dkImageLayoutGetSize(&layout)), dkImageLayoutGetAlignment(&layout));
    dkImageInitialize(&g_loadImage, &layout, g_loadMem.block, g_loadMem.offset);
    const uint32_t bytesRgba = uint32_t(im.rgba.size());
    const uint32_t stageSize = (bytesRgba + DK_MEMBLOCK_ALIGNMENT - 1) & ~(DK_MEMBLOCK_ALIGNMENT - 1);
    constexpr uint32_t kCmdSize = 16u << 10;
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, R.device, stageSize);
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    log_flush();  // (a failed creation aborts)
    DkMemBlock stage = dkMemBlockCreate(&mm);
    memcpy(dkMemBlockGetCpuAddr(stage), im.rgba.data(), bytesRgba);
    dkMemBlockMakerDefaults(&mm, R.device, kCmdSize);
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    DkMemBlock cmdMem = dkMemBlockCreate(&mm);
    dkMemBlockMakerDefaults(&mm, R.device, DK_MEMBLOCK_ALIGNMENT);
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    g_loadUbo = dkMemBlockCreate(&mm);
    const PresentUbo ubo{{1.0f, 1.0f, 1.0f, 1.0f}, {0, 0, 0, 0}};  // as stored: the TGA's bytes are the picture
    memcpy(dkMemBlockGetCpuAddr(g_loadUbo), &ubo, sizeof ubo);
    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, R.device);
    DkCmdBuf cmd = dkCmdBufCreate(&cm);
    dkCmdBufAddMemory(cmd, cmdMem, 0, kCmdSize);
    DkImageView view;
    dkImageViewDefaults(&view, &g_loadImage);
    const DkCopyBuf src = {dkMemBlockGetGpuAddr(stage), 0, 0};
    const DkImageRect rect = {0, 0, 0, im.w, im.h, 1};
    dkCmdBufCopyBufferToImage(cmd, &src, &view, &rect, 0);
    // its descriptor in the reserved slot, and sampler 1 as begin_commands writes it (linear, clamped): the
    // start-up frames come before the first frame's begin_commands
    DkImageDescriptor d;
    dkImageDescriptorInitialize(&d, &view, false, false);
    dkCmdBufPushData(cmd, image_descriptors() + DkGpuAddr(kLoadscreenImageId) * sizeof(DkImageDescriptor), &d, sizeof d);
    DkSampler smp;
    dkSamplerDefaults(&smp);
    smp.minFilter = smp.magFilter = DkFilter_Linear;
    smp.wrapMode[0] = smp.wrapMode[1] = smp.wrapMode[2] = DkWrapMode_ClampToEdge;
    DkSamplerDescriptor sd;
    dkSamplerDescriptorInitialize(&sd, &smp);
    dkCmdBufPushData(cmd, sampler_descriptors() + DkGpuAddr(kPresentLinearSamplerId) * sizeof(DkSamplerDescriptor), &sd, sizeof sd);
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    dkQueueSubmitCommands(R.queue, dkCmdBufFinishList(cmd));
    dkQueueWaitIdle(R.queue);
    dkCmdBufDestroy(cmd);
    dkMemBlockDestroy(cmdMem);
    dkMemBlockDestroy(stage);
    g_loadW = im.w;
    g_loadH = im.h;
    g_load.start(true, true);
    LOG("[loadscreen] on: %s %ux%u (read + decode %.1f ms, upload %.1f ms): the boot picture until the game's first picture",
        path.c_str(), im.w, im.h, double(t1 - g_loadStartNs) / 1e6, double(now_ns() - t1) / 1e6);
}

// the picture fitted into the window (black bars around another shape), into the render target bound on cmd.
// bindSets: cmd is a start-up command buffer (begin_commands has not bound the descriptor sets on it).
void loadscreen_draw(DkCmdBuf cmd, bool bindSets) {
    if (!g_presentOk || !g_loadUbo) return;
    if (bindSets) {
        dkCmdBufBindImageDescriptorSet(cmd, image_descriptors(), kImageDescriptors);
        dkCmdBufBindSamplerDescriptorSet(cmd, sampler_descriptors(), kSamplerDescriptors);
        // the present shaders' code was just copied to code memory (no dkQueueFlush since: draw.cpp's invalidate)
        dkCmdBufBarrier(cmd, DkBarrier_None, DkInvalidateFlags_Shader | DkInvalidateFlags_Descriptors);
    }
    const yexp_loadscreen::Rect r = yexp_loadscreen::fit(g_loadW, g_loadH, g_winW, g_winH);
    bind_pass_state_on(cmd, false, false);
    const DkViewport vp = {float(r.x), float(r.y), float(r.w), float(r.h), 0.0f, 1.0f};
    const DkScissor sc = {r.x, r.y, r.w, r.h};
    dkCmdBufSetViewports(cmd, 0, &vp, 1);
    dkCmdBufSetScissors(cmd, 0, &sc, 1);
    const DkShader* sh[] = {&g_presentShaders[0], &g_presentShaders[1]};
    dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, sh, 2);
    const DkBufExtents ubo = {dkMemBlockGetGpuAddr(g_loadUbo), (sizeof(PresentUbo) + 255) & ~255u};
    dkCmdBufBindUniformBuffers(cmd, DkStage_Fragment, 0, &ubo, 1);
    const DkResHandle tex = dkMakeTextureHandle(kLoadscreenImageId, kPresentLinearSamplerId);
    dkCmdBufBindTextures(cmd, DkStage_Fragment, 0, &tex, 1);
    dkCmdBufBindVtxAttribState(cmd, nullptr, 0);
    dkCmdBufBindVtxBufferState(cmd, nullptr, 0);
    dkCmdBufDraw(cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
}

// present(): gamePicture = this frame showed the game's picture. Draws the boot picture while none has come;
// at the first game picture the picture's memory goes (image now with this frame, uniforms a few frames later).
void loadscreen_present(bool gamePicture, uint64_t frame) {
    if (g_loadUbo && g_load.phase == yexp_loadscreen::Phase::Done && frame >= g_loadUboFreeFrame) {
        dkMemBlockDestroy(g_loadUbo);
        g_loadUbo = nullptr;
        return;
    }
    if (!g_load.active()) return;
    if (g_load.present(gamePicture, frame)) {
        loadscreen_draw(R.cmd, false);
        if (g_load.heldFrames == 1)
            LOG("[loadscreen] frame %llu: the game presents without a picture yet: boot picture shown", (unsigned long long)frame);
        return;
    }
    const uint64_t now = now_ns();
    LOG("[loadscreen] frame %llu: first game picture: boot picture hidden (shown %.2f s from the renderer's start, "
        "%.2f s after the start-up; %llu presents without a game picture)", (unsigned long long)frame,
        double(now - g_loadStartNs) / 1e9, g_loadBootEndNs ? double(now - g_loadBootEndNs) / 1e9 : 0.0,
        (unsigned long long)g_load.heldFrames);
    image_free_later(g_loadMem);  // (this frame drew nothing with it)
    g_loadMem = {};
    g_loadUboFreeFrame = frame + 8;  // (the previous frames' present passes may still read the uniforms)
}

// The clocks the console runs at (CPU, GPU, memory), as the OpenGL renderer reports them: clkrst
// (8.0.0+) or pcv; nothing if the game may use neither.
std::string clock_report() {
    if (getenv("YEXP_NO_PCV")) return {}; // No clock service in the emulator.
    static int state = 0;  // 0: not tried, 1: clkrst, 2: pcv, -1: unavailable
    static ClkrstSession sessions[3];
    static const PcvModuleId ids[3] = {PcvModuleId_CpuBus, PcvModuleId_GPU, PcvModuleId_EMC};
    static const PcvModule modules[3] = {PcvModule_CpuBus, PcvModule_GPU, PcvModule_EMC};
    if (state == 0) {
        state = -1;
        if (hosversionAtLeast(8, 0, 0)) {
            if (R_SUCCEEDED(clkrstInitialize())) {
                bool ok = true;
                for (int i = 0; i < 3 && ok; i++) ok = R_SUCCEEDED(clkrstOpenSession(&sessions[i], ids[i], 3));
                if (ok) state = 1;
            }
        } else if (R_SUCCEEDED(pcvInitialize()))
            state = 2;
        if (state < 0) LOG("[dk] clocks: the clock services (clkrst, pcv) cannot be used: not logged");
    }
    if (state < 0) return "";
    u32 hz[3] = {};
    for (int i = 0; i < 3; i++) {
        if (state == 1) clkrstGetClockRate(&sessions[i], &hz[i]);
        else pcvGetClockRate(modules[i], &hz[i]);
    }
    char b[96];
    snprintf(b, sizeof b, "CPU %u MHz, GPU %u MHz, memory %u MHz", hz[0] / 1000000, hz[1] / 1000000, hz[2] / 1000000);
    return b;
}

// ---- captures (both sticks clicked): the next frame's passes, draws and present pass in the log, and its
// pictures, render targets and textures as PNG files (dk_capture.h, capture.cpp)
std::atomic<bool> g_captureRequested{false};
bool g_captureSecond = false;  // (scbl-nx) capture the frame after the captured one too
std::atomic<bool> g_picturesRequested{false};  // the debug server's screenshot: the next frame's pictures only
uint64_t g_captureFrame = ~0ull;
bool capturing() { return R.frame + 1 == g_captureFrame; }

// WWHD_DYNAMIC_RES (on unless =0; gfx/gl's semantics): dynamic resolution needs the GPU passes' idle time
bool dynamic_res_requested() {
    static const bool on = [] {
        // (scbl-nx) on unless WWHD_DYNAMIC_RES=0 (with FSR 1 for its upscale, both the defaults since 2026-12-01)
        return yexpwords::dynres_on(getenv("WWHD_DYNAMIC_RES"));  // (base/p6: default 0.55 in the Yoshi build since 12-31)
    }();
    return on;
}

// ---- dynamic resolution (as gfx/gl's DynamicRes; WWHD_DYNAMIC_RES, on unless =0; =0.x sets the lowest factor,
// default 0.75): when the GPU is the limit (frames below 30 per second with the GPU still on the previous frame
// at present), screen-shaped render targets drop to a lower internal resolution, in steps of 0.05, by what the
// frame rate says is missing; with GPU time to spare at the start of frames (GpuPasses, below) it steps back up.
// A step up that the GPU cannot hold is undone, and the next try waits twice as long (up to a minute). The HUD
// stays at full resolution (draw.cpp). Starts at the requested factor (WWHD_RES_SCALE, at most 1 by default).
// The handheld / docked profiles (gfxsw::set_resolution_profile) set the top factor and on / off at any time.
std::atomic<uint32_t> g_profileSeq{0};
std::atomic<float> g_profileScale{1.0f};
std::atomic<bool> g_profileDynamic{true};
struct DynamicRes {
    bool on = false, ready = false;
    float lo = 0.75f, hi = 1.0f, scale = 1.0f, loAsked = 0.75f;
    uint32_t profileSeen = 0;
    uint64_t windowStart = 0, frames = 0, behind = 0;
    uint64_t lastDown = 0, lastUp = 0, backoff = 4'000'000'000ull, calmSince = 0;
    uint32_t idleSamples = 0;  // sampled frames in a row with enough GPU time to spare
    uint32_t fullSamples = 0;  // and with none: over kFrameMs of work without a pause before it
    // (yoshi-exp-gpu) the aim: gfx/gl's 30 fps, or with YEXP_DYNRES_60=1 the game's own rate (60 / swap interval)
    gpucensus::DynresTarget aim = gpucensus::dynres_target(false, 2);
    bool follow = false;
    double lastBusy = 0;
    bool settle = false;
    uint64_t idleSeen = 0;     // GpuPasses frames already looked at
    // (base/steady) YEXP_DYNRES_STEADY=1: the decisions are dynres_steady.h's (GPU busy without its waits for the
    // next submit, every YEXP_DYNRES_SAMPLE-th frame, aim 60 / the game's swap interval); without it, the rules below
    bool steady = false;
    steadyres::Controller ctl;
    uint64_t steadyLastNs = 0, steadyFrames = 0;  // frames since the previous sample (the fps in the change line)
    uint64_t steadyDowns = 0, steadyUps = 0, steadySamples = 0, steadyRestarts = 0;
    double steadyAvgMs = 0, steadyBudgetMs = 0, steadySumBusy = 0;
    void setup() {
        ready = true;
        hi = res_scale();
        on = dynamic_res_requested();
        // (scbl-nx) a value below 1 is the lowest scale; 1 means "on" (the README's 0 / 1): before, 1 made the range
        // 1.00 to 1.00 and the resolution never changed, 2026-12-01 (base/p6: the rule in yexp_word_defaults.h)
        lo = yexpwords::dynres_lo(getenv("WWHD_DYNAMIC_RES"));
        loAsked = lo;
        lo = std::min(lo, hi);
        scale = hi;
        {
            const char* f = getenv("YEXP_DYNRES_60");
            follow = f && *f && *f != '0';
            if (on && follow) LOG("[dk] dynamic resolution aims at the game's frame rate, 60 / swap interval (YEXP_DYNRES_60)");
        }
        if (on) LOG("[dk] dynamic resolution: %.2f to %.2f when the GPU is the limit (WWHD_DYNAMIC_RES)", lo, hi);
        else LOG("[dk] dynamic resolution: off (WWHD_DYNAMIC_RES=0); internal resolution stays %.2f", hi);
        steady = steadyres::on_from_env(getenv("YEXP_DYNRES_STEADY"));
        if (steady) {
            steadyres::Config c;
            c.frameMs = steadyres::frame_ms_from_env(getenv("YEXP_DYNRES_FRAME_MS"));
            c.lo = lo;
            c.hi = hi;
            ctl = steadyres::Controller(c);
            LOG("[yexp] dynres steady: %s; budget %.2f ms x the game's swap interval, down over %.0f%%, up under %.0f%% "
                "(predicted), %.3f steps, GPU sampled every %u frames (YEXP_DYNRES_STEADY, _FRAME_MS, _SAMPLE)%s",
                on ? "on" : "asked, but dynamic resolution is off (WWHD_DYNAMIC_RES=0)", c.frameMs, c.downFrac * 100,
                c.upFrac * 100, double(c.grid), steadyres::sample_period_from_env(getenv("YEXP_DYNRES_SAMPLE")),
                on ? "" : ": no change, no extra GPU marks");
        }
    }
    // (base/steady) one sampled frame's GPU busy (idle gaps out) into the controller; a change applied at once
    void steady_frame(uint64_t now, double busyMs, uint64_t passFrames, float measuredAt) {
        ctl.set_range(lo, hi);
        steadyFrames++;
        if (passFrames == idleSeen) return;
        idleSeen = passFrames;
#ifdef YEXP_HOME
        const uint32_t interval = gx2::game_swap_interval();
#else
        const uint32_t interval = frame_pacing::swap_interval();
#endif
        const steadyres::Decision d = ctl.sample(busyMs, interval, scale, measuredAt);
        const double fps = steadyLastNs && now > steadyLastNs ? double(steadyFrames) * 1e9 / double(now - steadyLastNs) : 0;
        steadyLastNs = now;
        steadyFrames = 0;
        if (d.why == steadyres::Why::Invalid) return;
        steadySamples++;
        steadySumBusy += busyMs;
        steadyAvgMs = d.avgMs;
        steadyBudgetMs = d.budgetMs;
        steadyRestarts += d.why == steadyres::Why::Restart;
        if (d.scale == scale) return;
        (d.scale < scale ? steadyDowns : steadyUps)++;
        char why[96];
        snprintf(why, sizeof why, "steady: %s, GPU %.1f ms now, %.1f ms average, budget %.1f", steadyres::why_name(d.why),
                 busyMs, d.avgMs, d.budgetMs);
        apply(d.scale, why, fps, 0);
        settle = false;  // (the old rules' settle window: not used here, the controller has its own)
    }
    // the 5 s line: '[yexp] dynres scale= avg_ms= budget_ms= busy_ms= samples= downs= ups= restarts='
    std::string steady_report() {
        if (!steady || !on) return "";
        char b[224];
        snprintf(b, sizeof b, "scale=%.3f avg_ms=%.2f budget_ms=%.2f busy_ms=%.2f samples=%llu downs=%llu ups=%llu restarts=%llu "
                 "up_hold=%d ceiling=%.3f", double(scale), steadyAvgMs, steadyBudgetMs,
                 steadySamples ? steadySumBusy / double(steadySamples) : 0.0, (unsigned long long)steadySamples,
                 (unsigned long long)steadyDowns, (unsigned long long)steadyUps, (unsigned long long)steadyRestarts,
                 ctl.up_hold(), double(ctl.ceiling()));
        steadySamples = steadyDowns = steadyUps = steadyRestarts = 0;
        steadySumBusy = 0;
        return b;
    }
    static float step_down(float s) { return std::floor(s * 20.0f - 0.01f) / 20.0f; }
    void apply(float s, const char* why, double fps, double behindPct) {
        s = std::clamp(s, lo, hi);
        if (s == scale) return;
        LOG("[dk] dynamic resolution %.2f -> %.2f (%s: %.1f fps, GPU still busy at %.0f%% of presents)", scale, s, why, fps,
            behindPct);
        scale = s;
        set_res_scale(s);
        settle = true;
    }
    // once a frame at present
    // a new profile (handheld / docked, or the menu): its factor from the next frame, the measures start again
    void take_profile() {
        const uint32_t seq = g_profileSeq.load(std::memory_order_acquire);
        if (seq == profileSeen) return;
        profileSeen = seq;
        hi = std::clamp(g_profileScale.load(std::memory_order_relaxed), 0.5f, 2.0f);
        on = g_profileDynamic.load(std::memory_order_relaxed);
        lo = std::min(loAsked, hi);
        LOG("[dk] resolution profile: internal resolution %.2f, dynamic resolution %s (%.2f to %.2f)", hi,
            on ? "on" : "off", lo, hi);
        scale = hi;
        set_res_scale(hi);
        ctl.reset();  // (base/steady) another GPU clock / top: the controller starts again
        windowStart = frames = behind = 0;
        lastDown = lastUp = calmSince = 0;
        backoff = 4'000'000'000ull;
        idleSamples = fullSamples = 0;
        settle = true;
    }
    void frame(uint64_t now, bool gpuBehind, double idleMs, double busyMs, uint64_t passFrames, float measuredAt = 0.0f) {
        if (!ready) setup();
        take_profile();
        // (this fork, #67) a lockstep run (lockstep.h): the profile's factor, whatever the GPU's time
        if (lockstep::armed()) {
            if (scale != hi) {
                LOG("[dk] dynamic resolution held at %.2f for a lockstep run", hi);
                scale = hi;
                set_res_scale(hi);
                settle = true;
            }
            windowStart = frames = behind = 0;
            ctl.reset();
            return;
        }
        if (!on) return;
        if (steady) {
            steady_frame(now, busyMs, passFrames, measuredAt);
            return;
        }
        {
            // the game's own interval (not the swapchain's: pacing mode 0 presents at 1 whatever the game asks)
#ifdef YEXP_HOME
            const uint32_t interval = follow ? gx2::game_swap_interval() : 2;
#else
            const uint32_t interval = follow ? frame_pacing::swap_interval() : 2;
#endif
            const gpucensus::DynresTarget a = gpucensus::dynres_target(follow, interval);
            if (a.fps != aim.fps) {  // a new aim: the measures start again
                aim = a;
                windowStart = frames = behind = 0;
                idleSamples = fullSamples = 0;
                if (follow) LOG("[dk] dynamic resolution: aim %.0f fps (%.1f ms of GPU work a frame)", aim.fps, aim.frameMs);
            }
        }
        if (!windowStart) windowStart = now;
        frames++;
        behind += gpuBehind;
        // GPU time to spare: the idle start of a sampled frame, enough for one step up with a margin
        if (passFrames != idleSeen && idleMs >= 0 && busyMs > 0) {
            // as if all of the GPU's work grew with the pixel count, plus 3 ms to spare
            idleSeen = passFrames;
            const float next = std::min(hi, scale + 0.05f);
            const double grow = double(next * next) / double(scale * scale) - 1.0;
            idleSamples = idleMs >= aim.spareMs + busyMs * grow ? idleSamples + 1 : 0;
            // (scbl-nx) the limit as the GPU's own times show it. `gpuBehind` hardly ever does here: the game flushes
            // 17 times a frame, so at its present the GPU is long done with the frame before, and the resolution
            // stayed where loading had put it (0.85) with 33-38 ms of GPU work a frame, 2026-12-23
            fullSamples = idleMs < aim.pauseMs && busyMs > aim.frameMs ? fullSamples + 1 : 0;
            lastBusy = busyMs;
        }
        if (now - windowStart < 500'000'000ull) return;
        const double secs = double(now - windowStart) / 1e9, fps = double(frames) / secs;
        const double behindPct = 100.0 * double(behind) / double(frames);
        windowStart = now;
        frames = behind = 0;
        if (settle) {  // the window after a change (render targets resampled, the GPU's queue draining)
            settle = false;
            fullSamples = 0;
            return;
        }
        if (fps < aim.fpsDown && behindPct >= 50) {
            // the share of GPU time to cut (to 31.5 ms frames), most of it scales with the pixel count;
            // at most three steps at a time (each step costs the render targets a resample)
            const double cut = gpucensus::dynres_cut(aim, fps), pixels = std::max(0.5, 1.0 - cut / 0.85);
            float s = std::min(step_down(scale), std::floor(float(scale * std::sqrt(pixels)) * 20.0f) / 20.0f);
            s = std::max(s, std::floor(scale * 20.0f - 0.01f) / 20.0f - 0.10f);
            if (lastUp && now - lastUp < 4'000'000'000ull) backoff = std::min<uint64_t>(backoff * 2, 64'000'000'000ull);
            lastDown = calmSince = now;
            lastUp = 0;
            idleSamples = 0;
            apply(s, "GPU-bound", fps, behindPct);
            return;
        }
        if (fps < aim.fpsDown && fullSamples >= 2 && scale > lo) {
            if (lastUp && now - lastUp < 4'000'000'000ull) backoff = std::min<uint64_t>(backoff * 2, 64'000'000'000ull);
            lastDown = calmSince = now;
            lastUp = 0;
            idleSamples = fullSamples = 0;
            char why[48];
            snprintf(why, sizeof why, "GPU-bound, %.1f ms a frame", lastBusy);
            apply(std::max(lo, step_down(scale)), why, fps, behindPct);
            return;
        }
        // (scbl-nx) SCBL_DYNRES_HEADROOM=1: a step down also at 30 fps when the GPU is behind at nearly every present: a
        // GPU that never catches up returns the game's occlusion queries too late (95% of them in a lamp-lit
        // stairwell): lights and flares answered from another frame, 2026-12-01
        static const bool headroom = getenv("SCBL_DYNRES_HEADROOM") && *getenv("SCBL_DYNRES_HEADROOM") == '1';
        if (headroom && behindPct >= 95 && scale > lo && (!lastDown || now - lastDown >= 2'000'000'000ull)) {
            lastDown = calmSince = now;
            lastUp = 0;
            idleSamples = 0;
            apply(std::max(lo, step_down(scale)), "GPU saturated", fps, behindPct);
            return;
        }
        if (behindPct > 10) {
            calmSince = now;
            idleSamples = 0;
        }
        if (now - calmSince > 30'000'000'000ull) backoff = 4'000'000'000ull;
        if (scale < hi && idleSamples >= 3 && fps >= aim.fpsUp && now - lastDown >= backoff && now - calmSince >= 2'000'000'000ull) {
            lastUp = now;
            idleSamples = 0;
            apply(std::min(hi, scale + 0.05f), "GPU time to spare", fps, behindPct);
        }
    }
} dynamicRes;

// ---- GPU time per render pass (as gfx/gl's GpuPasses; WWHD_DK_GPU_PASSES, on unless =0).
// Every 30th frame, a timestamp (dkCmdBufReportCounter DkCounter_Timestamp: written when the work before it
// has passed the ROP, so a pass's pixel work counts in that pass) goes at the frame's start, where its render
// targets change, at clears, copies and present; the next sampled frame reads them (30 frames later: frame_begin
// waited for that frame's fence long before) and the 5 s report lists the passes that took the most GPU time.

// The GPU's timestamps do not count real nanoseconds on the Switch: the Tegra X1's GPU timer runs at 19.2 MHz
// and is read as if it ran at 31.25 MHz (deko3d's dkTimestampToNs: x625/384, the starting factor). The factor
// is measured as gfx/gl GpuClock does: the sampled frames' first timestamps against the CPU clock when they were
// submitted, over the whole session.
struct GpuClock {
    bool have = false;
    uint64_t cpu0 = 0, gpu0 = 0;
    double factor = 31.25 / 19.2;
    bool logged = false;
    void sample(uint64_t cpuNs, uint64_t gpuTs) {
        if (!have) {
            have = true;
            cpu0 = cpuNs;
            gpu0 = gpuTs;
            return;
        }
        if (gpuTs <= gpu0 || cpuNs - cpu0 < 4'000'000'000ull) return;
        factor = double(cpuNs - cpu0) / double(gpuTs - gpu0);
        if (!logged && cpuNs - cpu0 > 30'000'000'000ull) {
            logged = true;
            LOG("[dk] GPU timer: %.4f real ns per GPU ns (measured over %.0f s); GPU times in this log are real time",
                factor, double(cpuNs - cpu0) / 1e9);
        }
    }
} gpuClock;

bool g_gpuPassSampling = false;  // the frame being recorded is sampled

struct GpuPasses {
    static constexpr uint32_t kSlots = kQuerySize / 16;  // 16 bytes per report: counter value, timestamp
    struct Mark {
        uint32_t slot;
        std::string label;
        uint64_t draws;
        uint64_t cpuNs;  // when it was recorded
        bool idle = false;  // (yoshi-exp-gpu) the end of a submitted list: the GPU waits for the next one from here
    };
    // (yoshi-exp-gpu) YEXP_GPU_CENSUS=<frames> (gpu_census.h): every <frames>-th frame sampled (not every 30th), the
    // GPU's waits for the next submit split off from the passes, one '[yexp] gpu' line per sampled frame. 0 = off.
    uint32_t census = 0, period = 30;
    // (base/steady) YEXP_DYNRES_STEADY=1: the submit marks below also without the census (the controller needs the
    // GPU's busy time without its waits for the CPU), and dynamic resolution samples every YEXP_DYNRES_SAMPLE-th frame
    bool splitIdle = false;
    uint32_t steadyPeriod = 30;
    uint64_t sampledFrame = 0;  // the frame being sampled, and its internal resolution (printed one period later)
    float sampledScale = 1.0f;
    std::string lastLabel = "frame start";  // the pass the next list continues
    std::string resumeLabel;                // (yexpgpucut) YEXP_CENSUS_SPLIT: the pass a Full barrier interrupted
    // the GPU idle at a sampled frame's start, against the CPU time from the frame's start to the first pass
    // being recorded: equal when the GPU waits for the game to send the frame (not for its own work)
    double idleSumMs = 0, queueSumMs = 0;
    bool on = false, ready = false, fullLogged = false;
    uint64_t startCpu = 0;                    // when the sampled frame's start was submitted (GpuClock)
    double lastIdleMs = -1, lastBusyMs = -1;  // the last sampled frame: GPU idle at its start, and the rest
    float lastScale = 0;                      // (base/steady) the internal resolution that frame was rendered at
    uint64_t steadyCollects = 0;              // (base/steady) census lines every census/steadyPeriod samples
    uint64_t collected = 0;                   // sampled frames read
    uint64_t incomplete = 0;                  // sampled frames whose timestamps were not all written (skipped)
    std::vector<Mark> marks;                  // of the sampled frame whose results are pending
    struct Total {
        double ms = 0;
        uint64_t draws = 0;
    };
    std::unordered_map<std::string, Total> totals;
    uint64_t frames = 0;
    void setup() {
        ready = true;
        const char* e = getenv("WWHD_DK_GPU_PASSES");
        on = (e && *e && *e != '0') || dynamic_res_requested();  // (scbl-nx) off unless asked (WWHD_DK_GPU_PASSES=1)  // dynamic resolution steps up by the sampled idle time
        census = gpucensus::period_from_env(getenv("YEXP_GPU_CENSUS"));
        // (only with dynamic resolution asked: otherwise WWHD_DK_GPU_PASSES=1 timings would change meaning)
        splitIdle = steadyres::on_from_env(getenv("YEXP_DYNRES_STEADY")) && dynamic_res_requested();
        if (splitIdle) {
            steadyPeriod = steadyres::sample_period_from_env(getenv("YEXP_DYNRES_SAMPLE"));
        }
        if (census) {
            on = true;
            // dynamic resolution needs its sample every 30th frame: then the census keeps that period
            period = dynamic_res_requested() ? (splitIdle ? steadyPeriod : 30) : census;
            LOG("[yexp] gpu census: one sampled frame every %u frames, a '[yexp] gpu' line each (YEXP_GPU_CENSUS=%s)%s",
                period, getenv("YEXP_GPU_CENSUS"), period == census ? "" : splitIdle ? "; dynamic resolution (steady) samples every "
                "YEXP_DYNRES_SAMPLE-th frame, a census line about every census period" : "; every 30th: dynamic resolution is on");
        }
        LOG("[dk] GPU passes: %s", on ? "timestamps every 30th frame (YEXP_GPU_CENSUS: its own period, below) ('[dk] GPU passes' every 5 s; WWHD_DK_GPU_PASSES=0 "
                                        "turns them off unless dynamic resolution is on)"
                                      : "off (WWHD_DK_GPU_PASSES=0)");
    }
    uint64_t timestamp(uint32_t slot) const {
        uint64_t t;
        memcpy(&t, query_memory().cpu + size_t(slot) * 16 + 8, 8);
        return t;
    }
    void collect() {  // the previous sampled frame's results
        if (marks.size() < 2) {
            marks.clear();
            return;
        }
        std::vector<uint64_t> t(marks.size());
        for (size_t i = 0; i < marks.size(); i++) {
            t[i] = timestamp(marks[i].slot);
            // (cleared when recorded: a zero, or time going backwards, is a report the GPU did not write)
            if (!t[i] || (i && t[i] < t[i - 1])) {
                incomplete++;
                marks.clear();
                return;
            }
        }
        gpuClock.sample(startCpu, t[0]);
        const double k = gpuClock.factor / 1e6;
        if (census && (!splitIdle || steadyCollects++ % std::max<uint32_t>(1, census / steadyPeriod) == 0)) census_line(t, k);
        lastScale = sampledScale;
        double gaplessMs = -1;  // (base/steady) the busy time without the idle gaps (needs the submit marks)
        if (splitIdle) {
            std::vector<gpucensus::Mark> m(marks.size());
            for (size_t i = 0; i < marks.size(); i++) m[i] = {marks[i].label, t[i], marks[i].draws, marks[i].idle};
            const gpucensus::Summary sm = gpucensus::summarize(m);
            if (sm.ok) gaplessMs = double(sm.busy) * k;
        }
        for (size_t i = 0; i + 1 < marks.size(); i++) {
            Total& x = totals[marks[i].label];
            x.ms += double(t[i + 1] - t[i]) * k;
            x.draws += marks[i + 1].draws - marks[i].draws;
        }
        lastIdleMs = double(t[1] - t[0]) * k;
        idleSumMs += lastIdleMs;
        queueSumMs += double(marks[1].cpuNs - marks[0].cpuNs) / 1e6;
        lastBusyMs = splitIdle ? gaplessMs : double(t.back() - t[1]) * k;
        collected++;
        frames++;
        marks.clear();
    }
    // begin_commands of `frame`, before anything of the frame is recorded
    void frame_start(uint64_t frame) {
        if (!ready) setup();
        g_gpuPassSampling = false;
        // (yoshi-exp-gpu) dynamic resolution, also when a resolution profile turned it on later, samples every 30th
        if (!on || frame % (dynamicRes.on ? (splitIdle ? steadyPeriod : 30) : period)) return;
        collect();
        g_gpuPassSampling = true;
        sampledFrame = frame;
        sampledScale = res_scale();
        startCpu = now_ns();
        mark("frame start", nullptr, nullptr);
        // sent now: the GPU writes it when it is done with the previous frame's work, not when the first pass
        // is submitted (what lies between is the GPU idle at the frame's start)
        check_queue("the GPU pass sampling's frame start", frame);
        stream_copies_finish();  // (issue #145) the copy thread's bytes before the GPU can read them
        dkQueueSubmitCommands(R.queue, dkCmdBufFinishList(R.cmd));
        dkQueueFlush(R.queue);
    }
    void mark(const char* kind, const Surface* color, const Surface* depth) {
        if (marks.size() >= kSlots) {
            if (!fullLogged) {
                fullLogged = true;
                LOG("[dk] GPU passes: more than %u marks in frame %llu; the rest of it is not timed", kSlots,
                    (unsigned long long)R.frame + 1);
            }
            return;
        }
        char label[96];
        if (color || depth) {
            const Surface* s = color ? color : depth;
            snprintf(label, sizeof label, "%s %ux%u%s%s", kind, s->width, s->height,
                     color ? (" color " + std::to_string(color->format)).c_str() : "",
                     depth ? (" depth " + std::to_string(depth->format)).c_str() : "");
        } else
            snprintf(label, sizeof label, "%s", kind);
        const uint32_t slot = uint32_t(marks.size());
        memset(query_memory().cpu + size_t(slot) * 16, 0, 16);
        dkCmdBufReportCounter(R.cmd, DkCounter_Timestamp, query_memory().gpu + DkGpuAddr(slot) * 16);
        marks.push_back({slot, label, R.drawCount, now_ns()});
        if (strcmp(kind, kIdle) != 0) lastLabel = label;
        else marks.back().idle = true;
    }
    // (yoshi-exp-gpu) census only: around a submit of the frame's list, so the GPU's wait for the next list is not
    // counted in the pass it interrupted. Lists submitted by others in between (CPU-read surfaces' writeback,
    // capture readbacks) land in the idle gaps too: none in Yoshi's levels (no writebacks; shots aside)
    static constexpr const char* kIdle = "GPU waits for the next submit";
    void before_submit() {
        if ((census || splitIdle) && g_gpuPassSampling) mark(kIdle, nullptr, nullptr);
    }
    void after_submit() {
        if (!(census || splitIdle) || !g_gpuPassSampling || marks.empty() || !marks.back().idle) return;
        if (marks.size() >= kSlots) return;
        const uint32_t slot = uint32_t(marks.size());
        memset(query_memory().cpu + size_t(slot) * 16, 0, 16);
        dkCmdBufReportCounter(R.cmd, DkCounter_Timestamp, query_memory().gpu + DkGpuAddr(slot) * 16);
        marks.push_back({slot, lastLabel, R.drawCount, now_ns()});
    }
    void census_line(const std::vector<uint64_t>& t, double k) {
        std::vector<gpucensus::Mark> m(marks.size());
        for (size_t i = 0; i < marks.size(); i++) m[i] = {marks[i].label, t[i], marks[i].draws, marks[i].idle};
        const gpucensus::Summary sm = gpucensus::summarize(m);
        if (!sm.ok) return;
        std::string out;
        char head[256];
        snprintf(head, sizeof head, "[yexp] gpu frame=%llu period=%u scale=%.2f busy_ms=%.2f start_idle_ms=%.2f idle_gaps_ms=%.2f gaps=%u "
                 "marks=%zu passes=%zu top:", (unsigned long long)sampledFrame, period, double(sampledScale), double(sm.busy) * k,
                 double(sm.startIdle) * k, double(sm.idleGaps) * k, sm.gaps, marks.size(), sm.passes.size());
        out = head;
        for (size_t i = 0; i < sm.passes.size() && i < 14; i++) {
            char item[160];
            snprintf(item, sizeof item, "%s %s=%.2f/%llu", i ? ";" : "", sm.passes[i].label.c_str(),
                     double(sm.passes[i].ticks) * k, (unsigned long long)sm.passes[i].draws);
            out += item;
        }
        LOG("%s", out.c_str());
    }
    void frame_end() {  // present, before the frame's fence
        if (!g_gpuPassSampling) return;
        mark("frame end", nullptr, nullptr);
        g_gpuPassSampling = false;
    }
    std::string report() {
        if (!frames) return "";
        std::vector<std::pair<double, std::string>> v;
        double sum = 0;
        for (auto& [label, t] : totals) {
            v.push_back({t.ms / double(frames), label});
            sum += t.ms;
        }
        std::sort(v.rbegin(), v.rend());
        // the GPU's own work: everything but the idle time at the frame's start (P4: the figure to compare
        // between builds and switches, which the CPU's pace does not change)
        double startMs = 0;
        if (auto it = totals.find("frame start"); it != totals.end()) startMs = it->second.ms;
        char head[192];
        snprintf(head, sizeof head, "%.1f ms a frame in %zu kinds of passes (GPU busy %.1f ms without the frame start; "
                 "%llu sampled frames%s):", sum / double(frames), totals.size(), (sum - startMs) / double(frames),
                 (unsigned long long)frames,
                 incomplete ? (", " + std::to_string(incomplete) + " incomplete skipped").c_str() : "");
        std::string out = head;
        for (size_t i = 0; i < v.size() && i < 16; i++) {
            char item[160];
            snprintf(item, sizeof item, " %s%s %.1f ms (%.0f draws)", i ? ";" : "", v[i].second.c_str(), v[i].first,
                     double(totals[v[i].second].draws) / double(frames));
            out += item;
        }
        char tail[160];
        snprintf(tail, sizeof tail, "; frame start: GPU idle %.1f ms, first pass recorded %.1f ms after the frame's start (CPU)",
                 idleSumMs / double(frames), queueSumMs / double(frames));
        out += tail;
        idleSumMs = queueSumMs = 0;
        totals.clear();
        frames = 0;
        incomplete = 0;
        return out;
    }
} gpuPasses;

// ---- statistics every 5 s: frames, the GX2 commands counted, where the render thread spent its time,
// command and stream memory per frame, the heap, the clocks
struct FrameTimes {
    uint64_t presentNs = 0, acquireNs = 0, fenceNs = 0, submitNs = 0;
    uint64_t behind = 0, presents = 0;  // the GPU had not finished the previous frame at present
} g_times;

uint64_t thread_ticks() {
    u64 t = 0;
    if (R_FAILED(svcGetInfo(&t, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, UINT64_MAX)))
        svcGetInfo(&t, InfoType_ThreadTickCountDeprecated, CUR_THREAD_HANDLE, UINT64_MAX);
    return t;
}

// How busy each of the application's cores is (round 41: is there room on a core for render-thread work?).
// svcGetInfo IdleTickCount answers only for the calling thread's core, so a thread on each of cores 0-2 reads
// it once a second (high priority: it wakes for microseconds); the 5 s report compares the last two reads.
struct CoreIdle {
    std::atomic<uint64_t> idle{0}, at{0};  // the core's idle ticks, and when they were read (system ticks)
};
CoreIdle g_coreIdle[4];
void core_sampler_start() {
    static Thread threads[4];
    for (int core = 0; core < (cores::allowed() ? 4 : 3); core++) {
        const Result rc = threadCreate(
            &threads[core],
            [](void* arg) {
                CoreIdle& c = g_coreIdle[uintptr_t(arg)];
                for (;;) {
                    u64 idle = 0;
                    if (R_SUCCEEDED(svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, UINT64_MAX))) {
                        c.idle.store(idle, std::memory_order_relaxed);
                        c.at.store(armGetSystemTick(), std::memory_order_release);
                    }
                    svcSleepThread(1'000'000'000ll);
                }
            },
            reinterpret_cast<void*>(uintptr_t(core)), nullptr, 0x4000, 0x20, core);
        if (R_SUCCEEDED(rc)) threadStart(&threads[core]);
        else LOG("[cpu] no load sampler on core %d (rc 0x%X)", core, rc);
    }
}
std::string core_report() {
    static bool started = false;
    if (!started) {
        started = true;
        core_sampler_start();
        return "";
    }
    static uint64_t lastIdle[4], lastAt[4];
    std::string out;
    for (int core = 0; core < (cores::allowed() ? 4 : 3); core++) {
        const uint64_t at = g_coreIdle[core].at.load(std::memory_order_acquire);
        const uint64_t idle = g_coreIdle[core].idle.load(std::memory_order_relaxed);
        char item[48];
        if (lastAt[core] && at > lastAt[core]) {
            const double idlePct = 100.0 * double(idle - lastIdle[core]) / double(at - lastAt[core]);
            snprintf(item, sizeof item, "%score %d %.0f%%", core ? ", " : "", core, std::clamp(100.0 - idlePct, 0.0, 100.0));
        } else
            snprintf(item, sizeof item, "%score %d ?", core ? ", " : "", core);
        out += item;
        lastIdle[core] = idle;
        lastAt[core] = at;
    }
    return out;
}

uint64_t g_hitches = 0;      // frames over 55 ms (check_hitch)
Renderer::Perf g_hitchBase;  // R.perf after the previous present

// (scbl-nx) the statistics lines (every 5 s, and the slow frames') only with SCBL_STATS=1 in env.txt: off for players
static bool stats_logging() {
    static const bool on = [] {
        const char* e = getenv("SCBL_STATS");
        return e && *e && *e != '0';
    }();
    return on;
}
#define STATLOG(...) do { if (stats_logging()) LOG(__VA_ARGS__); } while (0)

void frame_stats() {
    static uint64_t lastFrame = 0, lastWait = 0, lastTicks = 0, lastUnderrun = 0, lastFsCalls = 0, lastFsNs = 0;
    static Renderer::Counts last;
    static auto lastAt = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (now - lastAt < std::chrono::seconds(5)) return;
    const double secs = std::chrono::duration<double>(now - lastAt).count();
    lastAt = now;
    const uint64_t frames = R.frame - lastFrame;
    auto perFrame = [&](uint64_t n) { return frames ? double(n) / double(frames) : 0.0; };
    auto ms = [&](uint64_t ns) { return double(ns) / 1e6 / secs; };
    const Renderer::Counts c = R.counts;
    const uint64_t wait = gx2::render_thread_wait_ns();
    const double busy = 1000.0 - ms(wait - lastWait);
    const uint64_t ticks = thread_ticks();
    const double cpuMs = lastTicks ? double(ticks - lastTicks) * 1000.0 / double(armGetSystemTickFreq()) / secs : -1;
    const double behindPct = g_times.presents ? 100.0 * double(g_times.behind) / double(g_times.presents) : -1;
    const MemoryStats m = memory_stats_take();
    uint64_t fsCalls, fsNs, underrun, dropped;
    fs_stats(fsCalls, fsNs);
    audio::stats(underrun, dropped);
    STATLOG("[dk] %.1f fps; GX2 per frame: %.0f draws, %.0f clears, %.0f surface copies, %.0f scan "
        "copies, %.0f invalidates, %.0f flushes, %.0f waits; render thread busy %.0f ms/s (CPU %.0f ms/s), present %.0f "
        "ms/s (frame fence %.0f, swapchain image %.0f, submit %.0f; window %ux%u, %llu resizes); GPU behind at %.0f%% of presents; command memory "
        "per frame %.0f KiB (max %llu KiB, %llu frames over the %u MiB slice); stream %.1f KiB/frame (%llu full); "
        "heap never used %zu MiB; image heap %llu KiB in %llu chunks, shader code %llu KiB; files %llu (%.0f ms), audio "
        "gaps %.0f ms; deko3d messages %d",
        double(frames) / secs, perFrame(c.draws - last.draws), perFrame(c.clears - last.clears),
        perFrame(c.copies - last.copies), perFrame(c.scans - last.scans), perFrame(c.invalidates - last.invalidates),
        perFrame(c.flushes - last.flushes), perFrame(c.waits - last.waits), busy, cpuMs, ms(g_times.presentNs),
        ms(g_times.fenceNs), ms(g_times.acquireNs), ms(g_times.submitNs), g_winW, g_winH,
        (unsigned long long)g_windowResizes, behindPct,
        m.frames ? double(m.cmdBytesSum) / 1024.0 / double(m.frames) : 0.0, (unsigned long long)(m.cmdBytesMax >> 10),
        (unsigned long long)m.cmdOverflows, kCmdSliceSize >> 20,
        m.frames ? double(m.streamBytesSum) / 1024.0 / double(m.frames) : 0.0, (unsigned long long)m.streamFull,
        heap_never_used_mib(), (unsigned long long)(m.imageBytes >> 10), (unsigned long long)m.imageChunks,
        (unsigned long long)(m.codeBytes >> 10), (unsigned long long)(fsCalls - lastFsCalls), double(fsNs - lastFsNs) / 1e6,
        double(underrun - lastUnderrun) * 1000.0 / audio::kRate, g_debugMessages.load());
    // the draw path: what was executed or skipped and why, time per executed draw by stage (sampled), the
    // caches, bytes streamed and submits
    {
        static uint64_t lastDrawCount = 0;
        const Renderer::Perf& p = R.perf;
        const DrawSkips k = draw_skips_take();
        const uint64_t executed = R.drawCount - lastDrawCount;
        lastDrawCount = R.drawCount;
        auto us = [&](uint64_t ns) { return executed ? double(ns) / 1e3 / double(executed) : 0.0; };
        auto pct = [](uint64_t a, uint64_t b) { return b ? 100.0 * double(a) / double(b) : 0.0; };
        auto kib = [&](uint64_t bytes) { return perFrame(bytes) / 1024.0; };
        const uint64_t lookups = executed + k.noFetchShader + k.shaderPending + k.shaderFailed;
        STATLOG("[dk] draws per frame: %.0f executed; skipped %.1f shader pending, %.1f shader failed, %.1f no fetch shader, "
            "%.1f no target, %.1f empty scissor, %.1f stream full, %.1f unsupported, %.1f GamePad, %.1f TV; us per draw: total %.1f "
            "= lookup %.1f + indices %.1f + resources %.1f + state %.1f + submit %.1f; memo %.0f%% combos %.0f%% texture "
            "cache %.0f%% of %.0f lookups/frame; KiB/frame: vertices %.0f, indices %.0f, uniforms %.0f, stream %.0f "
            "(%.0f reused, copy %.1f ms/s); submits %.1f/frame (%.1f for draws, %.1f ms/s; %.1f flushes deferred); GamePad draws %.1f/frame",
            perFrame(executed), perFrame(k.shaderPending), perFrame(k.shaderFailed), perFrame(k.noFetchShader),
            perFrame(k.noTarget), perFrame(k.scissorEmpty), perFrame(k.streamFull), perFrame(k.unsupported),
            perFrame(p.gamepadSkipped), perFrame(p.tvSkipped), us(p.drawNs), us(p.lookupNs), us(p.indexNs), us(p.resourceNs), us(p.stateNs),
            us(p.submitNs), pct(p.memoHits, lookups), pct(p.comboHits, lookups), pct(p.textureCacheHits, p.textureLookups),
            perFrame(p.textureLookups), kib(p.vertexBytes), kib(p.indexBytes), kib(p.uboBytes), kib(p.streamBytes),
            kib(p.reusedBytes), ms(p.copyNs), perFrame(p.flushes), perFrame(p.midFrameSubmits), ms(p.flushNs),
            perFrame(p.flushesDeferred), perFrame(p.gamepadDraws));
        log_resource_stats(executed, frames);
        log_lookup_stats(frames);
        const ShaderStats sh = shader_stats_take();
        YEXP_MARK_RENDER_WINDOW(frames, executed, p.drawNs, p.lookupNs, p.vertexBytes, p.indexBytes, p.uboBytes, p.streamBytes, p.midFrameSubmits + p.flushes, k.shaderPending + k.shaderFailed + k.noFetchShader, k.noTarget, k.scissorEmpty + k.streamFull + k.unsupported, p.gamepadSkipped + p.tvSkipped, sh.translations, sh.compiled, lookups);
        STATLOG("[dk] shaders: %llu translated, %llu DKSH in RAM, %llu from cache files, %llu queued, %llu compiled (%.0f ms in "
            "uam), %llu failed, %llu pending now, %llu draws skipped for them; loads %.1f ms, render thread %.1f ms/s "
            "(%llu loads), code %llu KiB",
            (unsigned long long)sh.translations, (unsigned long long)sh.memoryHits, (unsigned long long)sh.cacheHits,
            (unsigned long long)sh.queued, (unsigned long long)sh.compiled, double(sh.compileNs) / 1e6,
            (unsigned long long)sh.failed, (unsigned long long)sh.pendingNow, (unsigned long long)sh.skippedDraws,
            double(sh.loadNs) / 1e6, ms(p.shaderNs), (unsigned long long)p.dkshLoads, (unsigned long long)(sh.codeBytes >> 10));
        const DescriptorStats ds = descriptor_stats_take();
        size_t surfBytes = 0, targetBytes = 0, surfCount = 0;
        surface_memory(surfBytes, targetBytes, surfCount);
        STATLOG("[dk] surfaces: %zu (%zu MiB, render targets %zu MiB); uploads %.1f/frame (%.0f KiB/frame, %.1f ms/s); clears "
            "%.1f ms/s, copies %.1f ms/s (%llu, %llu on the CPU, %llu of them as bytes), invalidates %.1f ms/s, scans %.1f ms/s (%llu blits), "
            "feedback copies %llu, rescales %llu; descriptors: %u images, %u samplers in use, %llu + %llu written, sampler "
            "cache %llu hits %llu evictions; hitches %llu",
            surfCount, surfBytes >> 20, targetBytes >> 20, perFrame(p.uploads), kib(p.uploadBytes), ms(p.uploadNs),
            ms(p.clearNs), ms(p.surfaceCopyNs), (unsigned long long)p.surfaceCopies, (unsigned long long)p.cpuSurfaceCopies, (unsigned long long)p.cpuSurfaceCopiesFast,
            ms(p.invalidateNs), ms(p.scanNs), (unsigned long long)p.scanBlits, (unsigned long long)p.feedbackCopies,
            (unsigned long long)p.rescales, ds.imagesUsed, ds.samplersUsed, (unsigned long long)ds.imageWrites,
            (unsigned long long)ds.samplerWrites, (unsigned long long)ds.samplerHits,
            (unsigned long long)ds.samplerEvictions, (unsigned long long)g_hitches);
        STATLOG("[dk] internal resolution %.2f (requested %.2f; dynamic %s); %llu render targets resampled, %llu from kept "
            "images (%zu MiB kept); HUD at full resolution in %.0f%% of frames; FXAA %s, in %.0f%% of frames (at the "
            "game's HUD start in %.0f%%, at the frame's end in %.0f%%%s)",
            double(res_scale()), double(requested_res_scale()), dynamicRes.on ? "on" : "off", (unsigned long long)p.rescales,
            (unsigned long long)p.poolHits, rescale_pool_bytes() >> 20, 100.0 * perFrame(p.hudSwitches),
            fxaa_enabled() ? "on" : "off", 100.0 * perFrame(p.fxaaPasses), 100.0 * perFrame(p.hudMarks),
            100.0 * perFrame(p.hudMarkMissed), hud_marks_on() ? "" : ", marks off");
        {  // (this fork, #37) what grows over a long session: malloc in use against its arena, and the containers
            // (this fork) no mallinfo here: it walks every free chunk with malloc's lock held, stalling every
            // allocating thread, and the heap fragments as the game plays (console, 10 min warp tour: 2,300 ->
            // 41,000 free chunks, 0.3 -> 8.9 ms a call, on the render thread every 5 s). The debug server's
            // "malloc" asks for it (memory_tour.py); the line keeps the heap's top (O(1))
            const ShaderMemory sm = shader_memory();
            const ImageHeapFigures ih = image_heap_figures();
            STATLOG("[mem] heap never used %zu MiB; shader variants %zu (%zu freed), GLSL %zu, "
                "programs %zu, translation records %zu (%zu KiB); surfaces %zu (with evicted ones); image heap %llu "
                "chunks, %llu MiB, %.1f MiB free, largest free %.1f MiB",
                heap_never_used_mib(), sm.variants, sm.evicted, sm.codes,
                sm.programs, sm.storedRecords, sm.storedBytes >> 10, surface_structs(), (unsigned long long)ih.chunks,
                (unsigned long long)(ih.total >> 20), double(ih.free) / 1048576.0, double(ih.largestFree) / 1048576.0);
            image_trace_flush();
        }
        R.perf = {};  // (swap() takes the hitch base after present)
    }
    {
        // (base/steady) YEXP_PACE_STATS=1: the vblank statistics (frames on screen for 1/2/3/4+ vblanks, hold changes:
        // the judder a frame rate between 30 and 60 gives) as '[yexp] vblank', without SCBL_STATS
        static const bool paceStats = steadyres::on_from_env(getenv("YEXP_PACE_STATS"));
        if (stats_logging() || paceStats) {
            const std::string pace = frame_pacing::report();
            STATLOG("[dk] pacing: %s", pace.c_str());  // (this fork, #23)
            if (paceStats) LOG("[yexp] vblank %s", pace.c_str());
        }
        // (nuswitchshared) the 5 s dynres line: developer builds, or SCBL_STATS=1 (a player build logs nothing periodic)
        if (YEXP_DEV_TOOLS || stats_logging())
            if (std::string st = dynamicRes.steady_report(); !st.empty()) LOG("[yexp] dynres %s", st.c_str());
    }
    if (std::string passes = gpuPasses.report(); !passes.empty()) STATLOG("[dk] GPU passes: %s", passes.c_str());
    if (std::string sync = sync_report(frames); !sync.empty()) STATLOG("[dk] GPU sync %s", sync.c_str());
    if (std::string cd = sync_copy_report(frames); !cd.empty()) LOG("%s", cd.c_str());  // (yexpgpucut) YEXP_COPY_DEAD
    if (std::string tr = sync_trim_report(frames); !tr.empty()) LOG("%s", tr.c_str());  // (yexpgpucut) YEXP_PRESENT_TRIM
    {  // (issue #145) the vertex copies on the copy thread
        const AsyncCopyStats a = async_copy_stats_take();
        if (a.jobs)
            STATLOG("[dk] async copies per frame: %.0f (%.0f KiB), %.1f made by the render thread at %.1f finishes (%.2f ms), "
                "%.1f wake-ups", perFrame(a.jobs), perFrame(a.bytes) / 1024.0, perFrame(a.helped), perFrame(a.finishes),
                perFrame(a.waitNs) / 1e6, perFrame(a.wakes));
    }
    if (std::string clocks = clock_report(); !clocks.empty()) STATLOG("[dk] clocks: %s", clocks.c_str());
    if (std::string cores = core_report(); !cores.empty())
        STATLOG("[cpu] cores busy (since the last report): %s; the game's main thread has core 1, the render thread "
            "core 2 (or 0)", cores.c_str());
    if (gpuPasses.census && frames)  // (yoshi-exp-gpu) what the render thread waited for, without SCBL_STATS
        LOG("[yexp] gpu-wait frames=%llu fence_ms_f=%.2f acquire_ms_f=%.2f submit_ms_f=%.2f present_ms_f=%.2f behind_pct=%.0f "
            "scale=%.2f", (unsigned long long)frames, perFrame(g_times.fenceNs) / 1e6, perFrame(g_times.acquireNs) / 1e6,
            perFrame(g_times.submitNs) / 1e6, perFrame(g_times.presentNs) / 1e6, behindPct, double(res_scale()));
    overlayStats.renderBusy = busy;
    overlayStats.gpuBusyPct = behindPct;
    overlayStats.draws = perFrame(c.draws - last.draws);
    g_times = {};
    last = c;
    lastFrame = R.frame;
    lastWait = wait;
    lastTicks = ticks;
    lastUnderrun = underrun;
    lastFsCalls = fsCalls;
    lastFsNs = fsNs;
}

}  // namespace
std::atomic<bool> g_padShown{false};  // the last frame presented the GamePad picture (skip_tv, draw.cpp)

// ---- edge smoothing (FXAA, issue #21): off by default (WWHD_FXAA=1, the Switch tab's Picture)
std::atomic<bool> g_fxaa{[] {
    const char* e = getenv("WWHD_FXAA");
    return e && atoi(e) != 0;
}()};
bool fxaa_enabled() { return g_fxaa.load(std::memory_order_relaxed); }
void set_fxaa(bool on) {
    if (g_fxaa.exchange(on) != on) LOG("[dk] edge smoothing (FXAA) %s (from the next frame)", on ? "on" : "off");
}

int handheld_reconstruction() {
    // Read after the launcher's environment is installed. Never affect docked
    // presentation, native-size surfaces, other output sizes, or the FXAA path.
    static const int strength = [] {
        const char* v = getenv("YEXP_HANDHELD_DETAIL");
        if (!v || !*v) return 0;
        char* end = nullptr;
        const long n = strtol(v, &end, 10);
        return *end || n < 1 || n > 100 ? 0 : int(n);
    }();
    return g_opMode.load(std::memory_order_relaxed) == 0 && g_winW == 1280 && g_winH == 720 ? strength : 0;
}

// one full-screen triangle (present_vsh) through fxaa_fsh or detail_fsh, from src (linear filter, its own grid) into all of dst
bool fxaa_pass(const SurfaceImage& src, const SurfaceImage& dst, bool linear, int reconstruction) {
    ShaderId filter = reconstruction ? kDetailFs : kFxaaFs;
    if (reconstruction) {
        static const int choice = [] {
            const char* name = getenv("YEXP_HANDHELD_FILTER");
            if (!name) return 0;
            if (!strcmp(name, "phase")) return 1;
            if (!strcmp(name, "diagonal")) return 2;
            if (!strcmp(name, "softlimit")) return 3;
            if (!strcmp(name, "compare") && getenv("PMCS_PORT_SWAPS")) return 4;
            return 0;
        }();
        static constexpr ShaderId filters[] = {kDetailFs, kPhaseFs, kDiagonalFs, kSoftlimitFs};
        int mode = choice;
        if (choice == 4) {  // "compare" walks the filters by the lab recorder's port mark; without a recorder: filter 0
            mode = 0;
            if constexpr (labframes::kOn) {
                const uint64_t port = labframes::port.load(), now = labframes::swap.load();
                const uint64_t elapsed = port && now > port ? now - port : 0;
                constexpr int order[] = {0,1,2,3,3,2,1,0};
                mode = elapsed < 440 ? 0 : order[((elapsed - 440) / 90) % 8];
            }
        }
        filter = filters[mode];
        if constexpr (labframes::kOn) labframes::filterId = mode;
    }
    if (!g_presentOk || !g_shaderOk[filter] || !src.valid || !dst.valid) return false;
    constexpr uint32_t kUboSize = 256;
    StreamAlloc u = stream_alloc(kUboSize, DK_UNIFORM_BUF_ALIGNMENT);
    if (!u) return false;
    if (reconstruction) {
        const float size[4] = {1.0f / src.pw, 1.0f / src.ph, 0.01f * reconstruction, 0.0f};
        memcpy(u.cpu, size, sizeof size);
    } else {
        const int32_t mode[4] = {linear ? 1 : 0, 0, 0, 0};
        memcpy(u.cpu, mode, sizeof mode);
    }
    const char* kind = filter == kPhaseFs ? "phase" : filter == kDiagonalFs ? "diagonal" :
                       filter == kSoftlimitFs ? "softlimit" : reconstruction ? "detail" : "fxaa";
    if (reconstruction) {
        static bool logged = false;
        if (!logged) {
            LOG("[dk] handheld detail %d%% before HUD, %ux%u -> %ux%u", reconstruction, src.pw, src.ph, dst.pw, dst.ph);
            logged = true;
        }
    }
    if (g_traceFrame) trace_event("%s %ux%u -> %ux%u", kind, src.pw, src.ph, dst.pw, dst.ph);
    gpu_pass_mark(kind, nullptr, nullptr);
    forget_state();  // the game's next draw binds its targets and state again
    // the scene complete and the texture cache current before it is sampled
    sync_barrier(DkBarrier_Fragments, DkInvalidateFlags_Image, SyncWhy::ReadAfterWrite);
    commit_descriptors();
    static const DkViewportSwizzle kIdentity = {DkSwizzle_PositiveX, DkSwizzle_PositiveY, DkSwizzle_PositiveZ,
                                                DkSwizzle_PositiveW};
    dkCmdBufSetViewportSwizzles(R.cmd, 0, &kIdentity, 1);
    dkCmdBufSetPrimitiveRestart(R.cmd, false, 0);
    DkImageView color;
    dkImageViewDefaults(&color, &dst.image);
    const DkImageView* colors[] = {&color};
    dkCmdBufBindRenderTargets(R.cmd, colors, 1, nullptr);
    bind_pass_state(false, false);
    set_view(0, 0, dst.pw, dst.ph);
    const DkShader* sh[] = {&g_presentShaders[0], &g_shaders[filter]};
    dkCmdBufBindShaders(R.cmd, DkStageFlag_GraphicsMask, sh, 2);
    const DkBufExtents ubo = {u.gpu, kUboSize};
    dkCmdBufBindUniformBuffers(R.cmd, DkStage_Fragment, 0, &ubo, 1);
    const DkResHandle tex = dkMakeTextureHandle(src.imageId, kPresentLinearSamplerId);
    dkCmdBufBindTextures(R.cmd, DkStage_Fragment, 0, &tex, 1);
    dkCmdBufBindVtxAttribState(R.cmd, nullptr, 0);
    dkCmdBufBindVtxBufferState(R.cmd, nullptr, 0);
    dkCmdBufDraw(R.cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
    return true;
}

// GPU time per render pass (dk_draw.h): a timestamp in sampled frames
bool gpu_sampling_active() { return g_gpuPassSampling; }
void gpu_pass_mark(const char* kind, const Surface* color, const Surface* depth) {
    if (g_gpuPassSampling) gpuPasses.mark(kind, color, depth);
}
void gpu_pass_barrier_begin(const char* waitLabel) {
    if (!g_gpuPassSampling) return;
    gpuPasses.resumeLabel = gpuPasses.lastLabel;
    gpuPasses.mark(waitLabel, nullptr, nullptr);
}
void gpu_pass_barrier_end() {
    if (g_gpuPassSampling) gpuPasses.mark(gpucut::after_label(true, gpuPasses.resumeLabel.c_str()), nullptr, nullptr);
}

// The frame's commands start here (dk.h): at the first GX2 command that records after a present, or at the
// present itself when none did
void begin_commands() {
    if (frame_open()) return;
    const uint64_t frame = R.frame + 1;
    const uint64_t t0 = now_ns();
    check_queue("the frame fence", frame);
    g_times.behind += !frame_done(R.frame);  // the previous frame's commands are still running
    frame_begin(frame);
    g_times.fenceNs += now_ns() - t0;
    // conservative (plan section 6.3): the texture, uniform and descriptor caches forget what the CPU
    // rewrote in this slot's stream slice four frames ago; and the previous frame's present pass, which may
    // sample the game's TV buffer itself (present_source), finishes before this frame's clears and draws
    // write to it (gpu_sync.cpp; also the tiled cache's state, WWHD_DK_TILED_CACHE)
    sync_frame_start();
    dkCmdBufBindImageDescriptorSet(R.cmd, image_descriptors(), kImageDescriptors);
    dkCmdBufBindSamplerDescriptorSet(R.cmd, sampler_descriptors(), kSamplerDescriptors);
    static bool samplersWritten = false;
    if (!samplersWritten) {
        // the renderer's samplers (dk_surfaces.h): 0 linear, clamped (the settings overlay's textures);
        // 1 linear and 2 nearest, clamped (kPresentLinearSamplerId, kPresentNearestSamplerId: the present pass)
        DkSamplerDescriptor d[3];
        for (int i = 0; i < 3; i++) {
            DkSampler s;
            dkSamplerDefaults(&s);
            s.minFilter = s.magFilter = i == 2 ? DkFilter_Nearest : DkFilter_Linear;
            s.wrapMode[0] = s.wrapMode[1] = s.wrapMode[2] = DkWrapMode_ClampToEdge;
            dkSamplerDescriptorInitialize(&d[i], &s);
        }
        static_assert(kPresentLinearSamplerId == 1 && kPresentNearestSamplerId == 2, "sampler slots");
        dkCmdBufPushData(R.cmd, sampler_descriptors(), d, sizeof d);
        dkCmdBufBarrier(R.cmd, DkBarrier_None, DkInvalidateFlags_Descriptors);
        samplersWritten = true;
    }
    gpuPasses.frame_start(frame);  // (every 30th frame: its start's timestamp, sent to the GPU at once)
#ifdef YEXP_HOME
    if (yexp::hud::enabled()) hudGpu.frame_start(gpuClock.factor);  // (swhd-base)
#endif
    shader_census_frame_start(frame);  // (yexpshopt) YEXP_SHADER_CENSUS, off without the word
    shcap_frame_start(frame);  // (yexpshbench) YEXP_SHADER_CAPTURE, development builds only
    // the lanes' per-frame work (docs/deko3d-plan.md, "P2 lanes")
    surfaces_frame_start();
    shaders_frame_start();
    draw_frame_start();
}

// The commands recorded so far go to the GPU (dk_draw.h): GX2Flush, GX2DrawDone and every few hundred draws
// (draw.cpp), so the GPU starts on a frame before it is complete. Recording continues in the same frame.
uint64_t occlusion_reports();  // (occlusion_dk.cpp)
void submit_commands(const char* why) {
    if (!frame_open()) return;
    // nothing recorded since the last submit: nothing to send
    static uint64_t lastWork = ~0ull;
    const uint64_t work = R.drawCount + R.counts.clears + R.counts.copies + R.counts.scans + R.perf.uploads +
                          R.perf.feedbackCopies + R.perf.writebacks + R.perf.flushes + occlusion_reports();
    if (work == lastWork) return;
    const uint64_t t0 = now_ns();
    {
        Stage stage("deko3d: submitting commands");
        check_queue(why, R.frame + 1);
        stream_copies_finish();  // (issue #145) the copy thread's bytes before the GPU can read them
        gpuPasses.before_submit();  // (yoshi-exp-gpu) YEXP_GPU_CENSUS only
        dkQueueSubmitCommands(R.queue, dkCmdBufFinishList(R.cmd));
        dkQueueFlush(R.queue);
        gpuPasses.after_submit();
    }
    R.perf.flushes++;
    if (!strcmp(why, "draws")) R.perf.midFrameSubmits++;
    R.perf.flushNs += now_ns() - t0;
    lastWork = R.drawCount + R.counts.clears + R.counts.copies + R.counts.scans + R.perf.uploads +
               R.perf.feedbackCopies + R.perf.writebacks + R.perf.flushes + occlusion_reports();
    if (g_traceFrame) trace_event("submit (%s)", why);
}

namespace {

// (this fork, #67) lockstep frame hashes (lockstep.h): a tagged frame's shown picture (the GamePad's in GamePad play,
// else the TV's) hashed after its submit (the readback waits for the GPU); the frame's draws counted for every present
void lockstep_present(Surface* picture, bool held) {
    static uint64_t lastDraws = 0;
    static bool used = false;
    const uint64_t draws = R.drawCount - lastDraws;
    lastDraws = R.drawCount;
    lockstep::Record r;
    if (!lockstep::take_tag(r)) {
        if (used && !lockstep::armed()) {
            capture_hash_release();
            used = false;
        }
        return;
    }
    if (!used)
        LOG("[lockstep] hashing the %s picture: buffer %08X, %ux%u",
            !picture ? "(no)" : picture == S.tvSource || picture == S.tvScan.get() ? "TV" : "GamePad", picture ? picture->addr : 0,
            picture ? picture->img.pw : 0, picture ? picture->img.ph : 0);
    used = true;
    r.held = held;
    r.draws = uint32_t(std::min<uint64_t>(draws, UINT32_MAX));
    if (picture && capture_hash_image(picture, r.hash, r.tiles)) {
        r.w = picture->img.pw;
        r.h = picture->img.ph;
        r.format = uint32_t(picture->fmt.image);
    }
    lockstep::record(r);
}

// GX2 swap: the present pass into the next swapchain image
void present() {
    const uint64_t frame = R.frame + 1;
    const bool capture = capturing();
    const uint64_t t0 = now_ns();
    g_times.presents++;
    const bool gpuBehind = !frame_done(R.frame);  // the GPU is still on the previous frame (dynamic resolution)
    begin_commands();  // (already open when a GX2 command recorded in this frame)
    {
        uint32_t ww, wh;
        window_wanted(ww, wh);
        if (ww != g_winW || wh != g_winH) {
            Stage stage("deko3d: recreating the swapchain");
            resize_window(ww, wh, frame);
        }
    }
    {
        // (this fork, #23) the swap interval of the pacing mode (frame_pacing.h): 1, or the game's
        static DkSwapchain set = nullptr;
        static uint32_t interval = 1;
        const uint32_t want = frame_pacing::swap_interval();
        if (set != g_swapchain || want != interval) {
            dkSwapchainSetSwapInterval(g_swapchain, want);
            if (want != interval) LOG("[dk] frame %llu: swap interval %u", (unsigned long long)frame, want);
            set = g_swapchain;
            interval = want;
            frame_pacing::set_interval(want);
        }
    }
    // (this fork, #49) a frame drawn while draws wait, with shaders still compiling: they are compiled now (all at
    // once), the frame's passes are submitted (render targets the next frame reads), and it is not shown: the window
    // keeps the last whole picture, and the next frame draws with every shader
    if (finish_held_frame()) {
        // (this fork, #67) the picture the window would show: the GamePad's copy when the window shows it (as
        // gamepad_source decides, without its descriptor write), else the TV's (as present_source)
        Surface* heldPicture = nullptr;
        if (lockstep::armed()) {
            Surface* const pad = gamepad_picture();  // (yoshi-post-1231) gamepad_source's choice (YEXP_PAD_MIRROR too)
            const bool padShown = g_gamepadView.load(std::memory_order_relaxed) && pad;
            heldPicture = padShown ? pad : S.scanSrc ? S.scanSrc : S.tvScan.get();
        }
        S.scanSrc = nullptr;
        if (S.tvSource) S.tvSource->hudFull = false;
        gpuPasses.frame_end();
#ifdef YEXP_HOME
        if (yexp::hud::enabled()) hudGpu.frame_end();  // (swhd-base)
#endif
        frame_pacing::on_present(R.cmd, frame);
        frame_end();
        check_queue("the submit (frame held)", frame);
        stream_copies_finish();  // (issue #145) the copy thread's bytes before the GPU can read them
        dkQueueSubmitCommands(R.queue, dkCmdBufFinishList(R.cmd));
        lockstep_present(heldPicture, true);  // (this fork, #67)
        frame_stats();
        latch_res_scale();
        return;
    }
    const uint64_t t1 = now_ns();
    int slot;
    {
        Stage stage("deko3d: acquiring a swapchain image");
        check_queue("acquiring a swapchain image", frame);
        slot = dkQueueAcquireImage(R.queue, g_swapchain);
    }
    const uint64_t t2 = now_ns();
    if (rprof::enabled()) rprof::add_wait(rprof::kWaitAcquire, t2 - t1);
    if (capture) LOG("[dk] capture frame %llu: frame open (fence) %.2f ms, swapchain image %d after %.2f ms",
                     (unsigned long long)frame, double(t1 - t0) / 1e6, slot, double(t2 - t1) / 1e6);
    if (g_traceFrame) trace_event("present");
    gpu_pass_mark("present", nullptr, nullptr);
    forget_state();  // the present pass binds its own targets and state
    // state the game's draws set that the passes below do not: back to the defaults
    static const DkViewportSwizzle kIdentity = {DkSwizzle_PositiveX, DkSwizzle_PositiveY, DkSwizzle_PositiveZ,
                                                DkSwizzle_PositiveW};
    dkCmdBufSetViewportSwizzles(R.cmd, 0, &kIdentity, 1);
    dkCmdBufSetPrimitiveRestart(R.cmd, false, 0);
    // what the frame's passes rendered (and uploads still waiting for their barrier) is complete before the
    // picture is sampled (gpu_sync.cpp)
    sync_present();
    gpu_pass_mark("window clear", nullptr, nullptr);
    const PresentSource src = present_source();
    // (yexpgpucut) YEXP_PRESENT_TRIM=1: no depth buffer (no draw of this pass tests depth: bind_pass_state(.., false),
    // the overlay's own state), and no colour clear when the picture shown covers the whole window (the present
    // shader writes every pixel, alpha 1). With the word the GamePad picture's source is asked before the clear (its
    // descriptor write is a command of its own, before the draws either way); without it after the clear, as before
    const bool trim = sync_present_trim();
    PresentSource pad;
    if (trim && g_gamepadView.load(std::memory_order_relaxed)) pad = gamepad_source();
    bool clearLater = false;
    DkImageView color, depth;
    dkImageViewDefaults(&color, &g_swapImages[slot]);
    const DkImageView* colors[] = {&color};
    if (trim) {
        dkCmdBufBindRenderTargets(R.cmd, colors, 1, nullptr);
    } else {
        dkImageViewDefaults(&depth, &g_depth);
        dkCmdBufBindRenderTargets(R.cmd, colors, 1, &depth);
    }
    set_view(0, 0, g_winW, g_winH);
    // (yexpgpucut) the clear left out only while the picture about to be drawn covers the window: before each attempt
    // (a failed draw_picture records no draw) the clear goes in after all when that picture does not
    auto covers = [&](const PresentSource& p) {
        return g_presentOk && p.surface &&
               gpucut::covers_window(gpucut::picture_rect(p.width, p.height, g_winW, g_winH, false), g_winW, g_winH);
    };
    auto clear_unless = [&](const PresentSource* p) {
        if (!clearLater || (p && covers(*p))) return;
        dkCmdBufClearColorFloat(R.cmd, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
        clearLater = false;
        sync_present_clear_unskipped();
    };
    if (trim) {
        clearLater = covers(pad.surface ? pad : src);
        if (!clearLater) dkCmdBufClearColorFloat(R.cmd, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
        else sync_present_clear_skipped();  // (counted when left out; clear_unless puts it back and uncounts)
    } else {
        dkCmdBufClearColorFloat(R.cmd, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);  // the bars, or no picture yet
        dkCmdBufClearDepthStencil(R.cmd, true, 1.0f, 0xFF, 0);
    }
    static int shown = -1;  // the last frame's: 1 the game's picture, 0 black (logged when it changes)
    // the GamePad picture instead of the TV's while switched to it (ZL + ZR + Minus); the TV's while there is none
    static int padShown = -1;
    if (!trim && g_gamepadView.load(std::memory_order_relaxed)) pad = gamepad_source();
    g_padShown.store(pad.surface != nullptr, std::memory_order_relaxed);
    if (int(pad.surface != nullptr) != padShown) {
        padShown = pad.surface != nullptr;
        LOG("[dk] frame %llu: the window shows the %s picture", (unsigned long long)frame, padShown ? "GamePad" : "TV");
    }
    if (!pad.surface) g_padRect[2] = 0;
    Surface* shownPicture = nullptr;  // (this fork, #67) what the window shows: hashed by a lockstep run
    gpu_pass_mark("window output", nullptr, nullptr);
    if (pad.surface) clear_unless(&pad);
    if (pad.surface && draw_picture(pad, capture)) {
        shownPicture = pad.surface;
    } else if (clear_unless(&src), draw_picture(src, capture)) {
        shownPicture = src.surface;
        if (shown != 1) LOG("[dk] frame %llu: presenting the game's TV picture", (unsigned long long)frame);
        shown = 1;
        // the GamePad picture in the corner, over the TV's (its touch area: g_padRect, set by draw_picture)
        static int pipShown = -1;
        const bool cornerOn = g_gamepadPip.load(std::memory_order_relaxed) || g_gamepadPopup.load(std::memory_order_relaxed);
        const PresentSource corner = cornerOn ? gamepad_source() : PresentSource{};
        const bool pip = corner.surface && draw_picture(corner, capture, true);
        if (!pip) g_padRect[2] = 0;  // no corner this frame: no touch area
        if (int(pip) != pipShown) {
            pipShown = pip;
            LOG("[dk] frame %llu: GamePad picture in the corner %s", (unsigned long long)frame, pip ? "shown" : "not shown");
        }
    } else {
        clear_unless(nullptr);  // (yexpgpucut) nothing drawn: the clear after all
        // black until the game copies a picture to the TV scan buffer ((swhd-base) the boot picture, YEXP_LOADSCREEN)
        if (shown != 0)
            LOG("[dk] frame %llu: no TV picture to present (%s): black", (unsigned long long)frame,
                !g_presentOk ? "the present shaders did not load"
                : !src.surface ? "no scan copy yet"
                               : "the picture has no size");
        shown = 0;
    }
    sync_copy_read(shownPicture);  // (yexpgpucut) YEXP_COPY_DEAD: the window shows it
    loadscreen_present(shownPicture != nullptr, frame);  // (swhd-base) nothing once the game has shown a picture
    // the next frame draws into the buffer again: it gets its own copy only if the game copies it (gfx/gl)
    S.scanSrc = nullptr;
    if (S.tvSource) S.tvSource->hudFull = false;
    if (S.drcSource) S.drcSource->hudFull = false;
    if (present_plain_word()) gpu_pass_mark("window text", nullptr, nullptr);  // (yoshi-post-1231) the census splits it off
    draw_fps();
    draw_popup_hint(shownPicture != nullptr && shownPicture != pad.surface);
    draw_pad_pointer();  // (input-lib)
    // the settings overlay (Minus held, overlay/overlay.h), over the picture and the FPS counter
    // (the window's real size: the UI grows with it, overlay.cpp)
    if (ImDrawData* ui = overlay::frame(float(g_winW), float(g_winH), overlay_renderer_init)) overlay_draw(ui, int(g_winW), int(g_winH));
    gpuPasses.frame_end();
#ifdef YEXP_HOME
    if (yexp::hud::enabled()) hudGpu.frame_end();  // (swhd-base)
#endif
    frame_pacing::on_present(R.cmd, frame);  // (this fork, #23) the GPU writes the frame number when done
    frame_end();
    const uint64_t t3 = now_ns();
    check_queue("the submit", frame);
    stream_copies_finish();  // (issue #145) the copy thread's bytes before the GPU can read them
    dkQueueSubmitCommands(R.queue, dkCmdBufFinishList(R.cmd));
    {
        Stage stage("deko3d: present");
        check_queue("the present", frame);
        dkQueuePresentImage(R.queue, g_swapchain, slot);
    }
    // (this fork) the frame rate for the console's overlays (SaltyNX's block; the game's picture is 720p x the scale)
    saltynx::frame(uint32_t(1280.0f * res_scale() + 0.5f), uint32_t(720.0f * res_scale() + 0.5f), g_winW, g_winH);
    const uint64_t t4 = now_ns();
    if (capture) LOG("[dk] capture frame %llu: recorded in %.2f ms, submitted and presented in %.2f ms", (unsigned long long)frame,
                     double(t3 - t2) / 1e6, double(t4 - t3) / 1e6);
    // the frame's pictures to PNG files (both sticks, WWHD_DUMP_*): waits for the GPU, copies its images back
    if (g_capture) capture_present(g_swapImages[slot], g_winW, g_winH, src);
    if (g_shcapFrame) shcap_present();  // (yexpshbench) the capture frame's images and records
    lockstep_present(shownPicture, false);  // (this fork, #67)
    g_times.acquireNs += t2 - t1;
    g_times.submitNs += t4 - t3;
    frame_stats();
    dynamicRes.frame(now_ns(), gpuBehind, gpuPasses.lastIdleMs, gpuPasses.lastBusyMs, gpuPasses.collected, gpuPasses.lastScale);
    if constexpr (labframes::kOn) labframes::push(t4,R.drawCount,shownPicture!=nullptr,res_scale(),gpuPasses.lastBusyMs,gpuPasses.collected, t0,t1,t2,t3);
    bench::present(now_ns(), gpuBehind, gpuPasses.lastBusyMs, gpuPasses.collected, res_scale(), R.drawCount);  // (this fork)
    latch_res_scale();  // a new internal resolution from the next frame on
}

// WWHD_DK_TRACE_FRAMES=n,...: those frames' passes in the log, as gfx/gl's
std::vector<uint64_t> frame_list(const char* var) {
    std::vector<uint64_t> frames;
    if (const char* e = getenv(var))
        for (const char* p = e; *p;) {
            char* end = nullptr;
            const unsigned long long v = strtoull(p, &end, 10);
            if (end == p) break;
            frames.push_back(v);
            p = end;
            while (*p == ',' || *p == ' ') p++;
        }
    return frames;
}

// Frames that took much longer than the game's 33 ms are logged with what the render thread did in them
// ([hitch], as gfx/gl): R.perf minus its copy taken after the previous present covers exactly this frame
void check_hitch(uint64_t now) {
    static uint64_t lastSwap = 0, lastDraws = 0, lastSkipped = 0, lastRenderWait = 0;
    static int logged = 0;
    const uint64_t renderWait = gx2::render_thread_wait_ns();
    // (this fork) hitch mode of the sampler: a slow frame's samples to logs/hitch_*.samples (now_ns: ticks * 625 / 12)
#ifdef YEXP_HOME
    // (base/p8) with the game's pace: a 30 fps map frame is not slow at a 34 ms threshold
    if (lastSwap) thread_sampler::mark_frame(lastSwap * 12 / 625, now * 12 / 625, R.frame, gx2::game_swap_interval());
#else
    if (lastSwap) thread_sampler::mark_frame(lastSwap * 12 / 625, now * 12 / 625, R.frame);
#endif
    if (lastSwap && now - lastSwap > 55'000'000ull) {
        g_hitches++;
        if (logged < 300) {
            logged++;
            const Renderer::Perf& p = R.perf;
            const Renderer::Perf& b = g_hitchBase;
            auto ms = [](uint64_t ns) { return double(ns) / 1e6; };
            const double frameMs = ms(now - lastSwap);
            STATLOG("[hitch] frame %llu took %.0f ms: render thread busy %.0f ms, %llu draws (%.0f ms; %llu skipped), "
                "shaders %.1f ms (%llu DKSH loads), texture uploads %llu (%.1f ms), clears/copies/invalidates/scans "
                "%.1f ms, submits %llu (%.1f ms), present %.1f ms",
                (unsigned long long)R.frame, frameMs, frameMs - ms(renderWait - lastRenderWait),
                (unsigned long long)(R.drawCount - lastDraws), ms(p.drawNs - b.drawNs),
                (unsigned long long)(R.skippedDraws - lastSkipped), ms(p.shaderNs - b.shaderNs),
                (unsigned long long)(p.dkshLoads - b.dkshLoads), (unsigned long long)(p.uploads - b.uploads),
                ms(p.uploadNs - b.uploadNs),
                ms((p.clearNs + p.surfaceCopyNs + p.invalidateNs + p.scanNs) - (b.clearNs + b.surfaceCopyNs + b.invalidateNs + b.scanNs)),
                (unsigned long long)(p.flushes - b.flushes), ms(p.flushNs - b.flushNs), ms(p.presentNs - b.presentNs));
        }
    }
    lastSwap = now;
    lastDraws = R.drawCount;
    lastSkipped = R.skippedDraws;
    lastRenderWait = renderWait;
}

void swap() {
    const uint64_t start = now_ns();
    check_hitch(start);
    if (R.frame == 120) thread_sampler::start_flagged();  // (this fork) logs/hitch_profile.flag: the hitch mode
    present();
    occlusion_poll();
    R.perf.presentNs += now_ns() - start;
    g_times.presentNs += now_ns() - start;
    g_hitchBase = R.perf;
    R.completed = std::atomic_ref<uint64_t>(R.frame).fetch_add(1) + 1;
    // (scbl-nx) the frame after a captured one too (L3+R3: a picture that alternates between frames)
    if (g_captureSecond && g_captureFrame && R.frame == g_captureFrame) {
        g_captureSecond = false;
        g_captureRequested = true;
    }
    if (g_captureRequested.exchange(false)) {
        g_captureFrame = R.frame + 1;
        const Renderer::Counts& c = R.counts;
        LOG("[dk] capture of frame %llu requested: its passes and present pass follow; GX2 so far: %llu draws (%llu "
            "executed), %llu clears, %llu surface copies, %llu scan copies", (unsigned long long)g_captureFrame,
            (unsigned long long)c.draws, (unsigned long long)R.drawCount, (unsigned long long)c.clears,
            (unsigned long long)c.copies, (unsigned long long)c.scans);
    }
    static const std::vector<uint64_t> traced = frame_list("WWHD_DK_TRACE_FRAMES");
    // (scbl-nx) a file trace.now in the app's folder (put there over FTP while the game runs): the next two frames
    // are traced into the log, every draw with its targets and textures (checked every 30 frames; the file goes)
    // or L + R + ZL + ZR held for half a second (no FTP while the game runs); again only 5 seconds later
    static uint64_t traceUntil = 0, comboSince = 0, comboLast = 0;
    {
        // (scbl-nx) both sticks pressed in (VPAD stick L and R, scbl/pad.h), held 1 s (L+R+ZL+ZR aims and throws in
        // the game: a gadget's throw then hung it)
        const uint32_t all = 0x00040000 | 0x00020000;
#ifdef YEXP_HOME
        const bool held = false && all;  // (yoshi-exp) a player's stick clicks do not write a frame's textures to the card
#else
        const bool held = (input::read().buttons & all) == all;
#endif
        const uint64_t now = now_ns();
        if (!held) comboSince = 0;
        else if (!comboSince) comboSince = now;
        const bool combo = held && now - comboSince >= 1'000'000'000ull && now - comboLast >= 5'000'000'000ull;
        // SCBL_PROFILE=<seconds>: the combo samples the frame threads instead (logs/prof_<n>.samples,
        // tools/switch/main_profile.py with this build's scbl.elf)
        static const double profileSeconds = [] {
            const char* e = getenv("SCBL_PROFILE");
            return e ? atof(e) : 0.0;
        }();
        pgo::tick();  // (scbl-nx) a training build's automatic dump
        // (yoshi-exp) the trace.now file poll: an SD card access on the render thread every 30th frame (HW profile
        // 12-29: ~7 ms stalls, 0.23 ms a frame on average). Off in YEXP_HOME builds unless YEXP_TRACE_POLL=1; L3+R3 traces.
#ifdef YEXP_HOME
        static const bool tracePoll = [] {
            const char* e = getenv("YEXP_TRACE_POLL");
            return e && e[0] == '1' && e[1] == 0;
        }();
#else
        constexpr bool tracePoll = true;
#endif
        if (combo && pgo::training()) {
            comboLast = now;
            pgo::dump("L3+R3");
        } else if (combo && profileSeconds > 0) {
            comboLast = now;
            const std::string why = thread_sampler::start(profileSeconds);
            LOG("[profile] L3+R3: %s", why.empty() ? "started" : why.c_str());
            threads::evtrace_start(3.0);  // (the first 3 s: who waits for whom, logs/events_<n>.txt)
        } else if (combo || (tracePoll && R.frame % 30 == 0 && access("trace.now", F_OK) == 0)) {
            if (combo) comboLast = now;
            else unlink("trace.now");
            traceUntil = R.frame + 2;
            g_captureRequested = true;  // and both captured: every render target and sampled texture as PNG files
            g_captureSecond = true;
            LOG("[dk] %s: frames %llu and %llu traced and captured", combo ? "L3+R3" : "trace.now",
                (unsigned long long)R.frame + 1, (unsigned long long)R.frame + 2);
        }
    }
    g_traceFrame = (!traced.empty() && std::find(traced.begin(), traced.end(), R.frame + 1) != traced.end()) ||
                   R.frame + 1 == g_captureFrame || R.frame + 1 <= traceUntil;
    g_captureDraws = R.frame + 1 == g_captureFrame;
    // the next frame's PNG files: a capture writes everything; WWHD_DUMP_FRAMES=n,... the pictures (as gfx/gl:
    // frame_<n>.png, frame_<n>_window.png), WWHD_DUMP_TARGETS=n,... the render targets, WWHD_DUMP_TEXTURES=n,...
    // the sampled textures and their upload data (captures/<n>/)
    static const std::vector<uint64_t> dumpFrames = frame_list("WWHD_DUMP_FRAMES");
    static const std::vector<uint64_t> dumpTargets = frame_list("WWHD_DUMP_TARGETS");
    static const std::vector<uint64_t> dumpTextures = frame_list("WWHD_DUMP_TEXTURES");
    auto listed = [](const std::vector<uint64_t>& v) { return std::find(v.begin(), v.end(), R.frame + 1) != v.end(); };
    uint32_t what = 0;
    if (listed(dumpFrames)) what |= kCapturePictures;
    if (listed(dumpTargets)) what |= kCaptureTargets;
    if (listed(dumpTextures)) what |= kCaptureTextures;
    const bool pictures = g_picturesRequested.exchange(false);
    if (pictures) what |= kCapturePictures;
    if (g_captureDraws) what = kCaptureAll;
    if (what || g_capture)
        capture_arm(what, g_captureDraws ? "both sticks" : pictures ? "debug server screenshot" : "WWHD_DUMP_*");
}

// start-up: a bar filling while shaders_init loads the DKSH caches (as gfx/gl shader_cache_progress), with its
// own small command buffer: nothing else records yet, and each bar waits for the GPU before the next.
// (swhd-base) YEXP_LOADSCREEN: over the title's boot picture, low and thin; bar false: the picture alone (the
// start-up's last frame, which the window keeps until the game presents). release: its resources go.
DkMemBlock g_bootMem = nullptr;
DkCmdBuf g_bootCmd = nullptr;
void boot_frame_release() {
    if (!g_bootCmd) return;
    dkCmdBufDestroy(g_bootCmd);
    dkMemBlockDestroy(g_bootMem);
    g_bootCmd = nullptr;
    g_bootMem = nullptr;
}
// (swhd-base) YEXP_LOADSCREEN_PROOF=1 (rig aid, default off): the start-up frame just presented (swapchain image
// `slot`) read back and written half size as <run folder>/<name>.ppm, the first bar frame, the last bar frame and the
// picture-alone frame (no desktop screenshots: the program's own picture)
void loadscreen_proof(int slot, const char* name) {
#ifdef YEXP_HOME
    static const bool on = [] {
        const char* e = getenv("YEXP_LOADSCREEN_PROOF");
        return e && *e == '1';
    }();
    if (!on) return;
    const uint32_t w = g_winW, h = g_winH, bytes = w * h * 4;
    const uint32_t size = (bytes + DK_MEMBLOCK_ALIGNMENT - 1) & ~(DK_MEMBLOCK_ALIGNMENT - 1);
    constexpr uint32_t kCmd = 16u << 10;
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, R.device, size);
    mm.flags = DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached;
    log_flush();
    DkMemBlock mem = dkMemBlockCreate(&mm);
    dkMemBlockMakerDefaults(&mm, R.device, kCmd);
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    DkMemBlock cmdMem = dkMemBlockCreate(&mm);
    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, R.device);
    DkCmdBuf cmd = dkCmdBufCreate(&cm);
    dkCmdBufAddMemory(cmd, cmdMem, 0, kCmd);
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
    DkImageView v;
    dkImageViewDefaults(&v, &g_swapImages[slot]);
    const DkImageRect rect = {0, 0, 0, w, h, 1};
    const DkCopyBuf dst = {dkMemBlockGetGpuAddr(mem), 0, 0};
    dkCmdBufCopyImageToBuffer(cmd, &v, &rect, &dst, 0);
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_L2Cache);
    dkQueueSubmitCommands(R.queue, dkCmdBufFinishList(cmd));
    dkQueueWaitIdle(R.queue);
    dkMemBlockFlushCpuCache(mem, 0, bytes);
    const uint8_t* px = static_cast<const uint8_t*>(dkMemBlockGetCpuAddr(mem));
    const std::string path = yexp::run_file(std::string(name) + ".ppm");
    if (FILE* f = fopen(path.c_str(), "wb")) {
        fprintf(f, "P6\n%u %u\n255\n", w / 2, h / 2);
        std::vector<uint8_t> row(size_t(w / 2) * 3);
        for (uint32_t y = 0; y + 1 < h; y += 2) {
            for (uint32_t x = 0; x < w / 2; x++)
                for (int c = 0; c < 3; c++) row[size_t(x) * 3 + c] = px[(size_t(y) * w + x * 2) * 4 + c];
            fwrite(row.data(), 1, row.size(), f);
        }
        fclose(f);
        LOG("[loadscreen] proof: %s (%ux%u, half size)", path.c_str(), w / 2, h / 2);
    }
    dkCmdBufDestroy(cmd);
    dkMemBlockDestroy(cmdMem);
    dkMemBlockDestroy(mem);
#else
    (void)slot, (void)name;
#endif
}
void boot_frame(bool bar, size_t done, size_t total) {
    DkMemBlock& mem = g_bootMem;
    DkCmdBuf& cmd = g_bootCmd;
    constexpr uint32_t kSize = 64u << 10;
    if (!cmd) {
        DkMemBlockMaker mm;
        dkMemBlockMakerDefaults(&mm, R.device, kSize);
        mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        log_flush();
        mem = dkMemBlockCreate(&mm);
        DkCmdBufMaker cm;
        dkCmdBufMakerDefaults(&cm, R.device);
        cmd = dkCmdBufCreate(&cm);
    }
    dkCmdBufClear(cmd);
    dkCmdBufAddMemory(cmd, mem, 0, kSize);
    check_queue("acquiring a swapchain image for the start-up bar", 0);
    const int slot = dkQueueAcquireImage(R.queue, g_swapchain);
    DkImageView color;
    dkImageViewDefaults(&color, &g_swapImages[slot]);
    const DkImageView* colors[] = {&color};
    dkCmdBufBindRenderTargets(cmd, colors, 1, nullptr);
    const DkViewport vp = {0.0f, 0.0f, float(g_winW), float(g_winH), 0.0f, 1.0f};
    dkCmdBufSetViewports(cmd, 0, &vp, 1);
    // the bar laid out for 1280x720, scaled with the window (yexp_loadscreen.h bar_track: the old place without
    // the picture)
    auto fill = [&](const yexp_loadscreen::Rect& r, float v) {
        const DkScissor sc = {r.x, r.y, r.w, r.h};
        dkCmdBufSetScissors(cmd, 0, &sc, 1);
        dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, v, v, v, 1.0f);
    };
    fill({0, 0, g_winW, g_winH}, 0.0f);
    const bool picture = g_load.boot_picture();
    if (picture) loadscreen_draw(cmd, true);
    if (bar) {
        const yexp_loadscreen::Rect track = yexp_loadscreen::bar_track(g_winW, g_winH, picture);
        fill(track, 0.2f);
        const yexp_loadscreen::Rect done_ = yexp_loadscreen::bar_fill(track, done, total);
        if (done_.w) fill(done_, 0.9f);
    }
    stream_copies_finish();  // (issue #145) the copy thread's bytes before the GPU can read them
    dkQueueSubmitCommands(R.queue, dkCmdBufFinishList(cmd));
    dkQueuePresentImage(R.queue, g_swapchain, slot);
    dkQueueWaitIdle(R.queue);  // (the command memory is reused by the next bar)
    {
        static bool firstBar = true;
        if (!bar) loadscreen_proof(slot, "loadscreen_hold");
        else if (firstBar) loadscreen_proof(slot, "loadscreen_bar_first");
        else if (done >= total) loadscreen_proof(slot, "loadscreen_bar_last");
        if (bar) firstBar = false;
    }
    if (bar && done >= total && !picture) boot_frame_release();  // the last one: the bar's resources go
}
void shader_cache_progress(size_t done, size_t total) {
    static uint64_t last = 0;
    const uint64_t now = now_ns();
    if (done < total && now - last < 100'000'000) return;
    last = now;
    boot_frame(true, done, total);
}

void init() {
    log_heap("before the deko3d setup");
    // (asa) YEXP_GAMEPAD_PIP=1 (a title's word table): the GamePad picture in the corner from the start. yexp builds do
    // not build platform/settings_switch.cpp, whose saved Switch-tab choice would otherwise apply it
#ifdef YEXP_HOME  // (asa review) yexp builds only: elsewhere settings_switch.cpp applies the saved choice first
    if (const char* w = getenv("YEXP_GAMEPAD_PIP"); w && w[0] == '1' && !w[1]) g_gamepadPip.store(true), LOG("[dk] window: GamePad picture in the corner on (YEXP_GAMEPAD_PIP=1)");
#endif
    DkDeviceMaker dm;
    dkDeviceMakerDefaults(&dm);
    dm.cbDebug = debug_message;
    // window origin top left, depth 0 to 1; clip-space y up (dk.h)
    dm.flags = DkDeviceFlags_OriginUpperLeft | DkDeviceFlags_DepthZeroToOne;
    LOG("[dk] creating the device (deko3d %s library)", kDebugLib ? "debug" : "release");
    log_flush();  // deko3d aborts when a creation fails, without returning (debug_message)
    R.device = dkDeviceCreate(&dm);
    LOG("[dk] device created: flags 0x%X (origin upper left, depth 0 to 1, clip-space y up: the renderer's shaders "
        "negate y)", dm.flags);
    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, R.device);
    // zcull: on by default, with the invalidate before depth-biased draws (draw.cpp, WWHD_DK_ZCULL_BIAS_FIX);
    // WWHD_DK_ZCULL=0 gives the queue DisableZcull (the behaviour of 2026-10-07 to 10-22; dk.h, R.zcull)
    R.zcull = [] {
        const char* e = getenv("WWHD_DK_ZCULL");
        return !(e && *e && *e == '0');
    }();
    qm.flags = DkQueueFlags_Graphics | DkQueueFlags_MediumPrio |
               (R.zcull ? DkQueueFlags_EnableZcull : DkQueueFlags_DisableZcull);
    qm.commandMemorySize = 1u << 20;
    qm.flushThreshold = qm.commandMemorySize / 8;
    LOG("[dk] creating the queue");
    log_flush();
    R.queue = dkQueueCreate(&qm);
    LOG("[dk] queue created: graphics, command memory %u KiB", qm.commandMemorySize >> 10);
    LOG("[dk] zcull: %s (WWHD_DK_ZCULL=0 turns it off: without the invalidate before depth-biased draws, ground "
        "decals such as Outset's grass lost whole 4x8-pixel tiles; gfx/gl's driver never uses zcull)",
        R.zcull ? "ON (queue)" : "off, as gfx/gl");
    memory_init();
    occlusion_init();
    load_shaders();
    text_self_test();
    poll_operation_mode();
    window_wanted(g_winW, g_winH);  // the first swapchain at the current mode's size
    init_swapchain();
    frame_pacing::start();  // (this fork, #23)
    loadscreen_init();  // (swhd-base) YEXP_LOADSCREEN: the boot picture under the bar
    shaders_init(shader_cache_progress);  // the game shaders' worker and caches (dk_shaders.h)
    if (g_load.boot_picture()) {
        // the start-up's last frame: the picture alone, kept by the window while the game boots (Hold)
        boot_frame(false, 0, 0);
        g_load.boot_finished();
        g_loadBootEndNs = now_ns();
        LOG("[loadscreen] start-up done after %.2f s: boot picture held until the game's first picture",
            double(g_loadBootEndNs - g_loadStartNs) / 1e9);
    }
    boot_frame_release();
    log_heap("after the deko3d setup");
#ifdef YEXP_HOME
    LOG("[dk] clocks at the start (read, never set): %s", clock_report().c_str());
#endif
    input::init();
}

void run_main_loop() {
    while (appletMainLoop() && !debug_switch::quit_requested()) {
        input::update();
        poll_operation_mode();    // docked / handheld: the window size (present recreates the swapchain)
        hostui::run_posted();     // the settings overlay's changes, on this thread as on the desktop hosts
        switch_settings::tick();  // CPU / GPU clock overrides set again when the system changed them
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    input::stop_rumble();
    LOG("[boot] host loop ended at frame %llu", (unsigned long long)std::atomic_ref<uint64_t>(R.frame).load());
    fflush(stderr);
    std::_Exit(0);
}

}  // namespace

const DkShader* shader(ShaderId id) { return g_shaderOk[id] ? &g_shaders[id] : nullptr; }

// (scbl-nx) the settings rows in the game's pause menu (scbl/settings_menu.cpp)
void set_fps_counter(int mode) { g_fpsMode.store(mode, std::memory_order_relaxed); }
void set_dynamic_res(bool on) {
    if (!dynamicRes.ready) dynamicRes.setup();
    dynamicRes.on = on;
    dynamicRes.ctl.reset();  // (base/steady)
    if (!on && dynamicRes.scale != dynamicRes.hi) {
        dynamicRes.scale = dynamicRes.hi;
        set_res_scale(dynamicRes.hi);
    }
    LOG("[dk] dynamic resolution %s (settings menu)", on ? "on" : "off");
}

}  // namespace gfxdk

// ---- gfx/switch_renderer.h
namespace gfxdk {  // shaders_dk.cpp
int shader_compile_threads();
void set_shader_compile_threads(int n);
}  // namespace gfxdk
namespace gfxsw {
int shader_compile_threads() { return gfxdk::shader_compile_threads(); }
void set_shader_compile_threads(int n) { gfxdk::set_shader_compile_threads(n); }
PictureGrade picture_grade_now() { return gfxdk::picture_grade(); }
void set_picture_grade(const PictureGrade& g) {
    std::lock_guard<std::mutex> lk(gfxdk::g_gradeMu);
    gfxdk::g_gradeSet = g;
    gfxdk::g_gradeChanged = true;
}
// with the Pro Controller too while the window shows it: the game keeps its GamePad screen (and touch) then
bool gamepad_picture_drawn() { return !input::pro_controller() || gfxdk::g_gamepadView.load(std::memory_order_relaxed); }
bool gamepad_view() { return gfxdk::g_gamepadView.load(std::memory_order_relaxed); }
void set_gamepad_view(bool on) {
    if (gfxdk::g_gamepadView.exchange(on) != on) LOG("[dk] window: %s picture asked for", on ? "GamePad" : "TV");
}
bool fsr() { return gfxdk::g_fsr.load(std::memory_order_relaxed); }
int async_copy_spin_us() { return int(gfxdk::g_copySpinUs.load(std::memory_order_relaxed)); }
void set_async_copy_spin_us(int us) {
    gfxdk::g_copySpinUs = uint32_t(std::clamp(us, 0, 2000));
    LOG("[dk] A/B: async copy spin %d us from frame %llu", async_copy_spin_us(), (unsigned long long)gfxdk::R.frame + 1);
}
void set_fsr(bool on) {
    if (gfxdk::g_fsr.exchange(on) != on) LOG("[dk] present: FSR 1 %s", on ? "on" : "off");
}
bool gamepad_pip() { return gfxdk::g_gamepadPip.load(std::memory_order_relaxed); }
void set_gamepad_pip(bool on) {
    if (gfxdk::g_gamepadPip.exchange(on) != on) LOG("[dk] window: GamePad picture in the corner %s", on ? "on" : "off");
}
bool gamepad_popup() { return gfxdk::g_gamepadPopup.load(std::memory_order_relaxed); }
void toggle_gamepad_popup() {
    const bool on = !gfxdk::g_gamepadPopup.load(std::memory_order_relaxed);
    gfxdk::g_gamepadPopup.store(on, std::memory_order_relaxed);
    gfxdk::g_popupToggles.fetch_add(1, std::memory_order_relaxed);
    LOG("[dk] window: GamePad panel %s", on ? "popped up (80 %, centred)" : "back to its place");
}
void set_gamepad_popup_hint(const char* button, float hold_progress) {
    gfxdk::g_popupButton.store(button, std::memory_order_relaxed);
    gfxdk::g_popupProgress.store(hold_progress, std::memory_order_relaxed);
}
void set_gamepad_pointer(bool cursor, float u, float v, float mark_alpha, float mark_u, float mark_v) {
    gfxdk::g_pointerShown.store(cursor, std::memory_order_relaxed);
    gfxdk::g_pointerPos[0].store(u, std::memory_order_relaxed), gfxdk::g_pointerPos[1].store(v, std::memory_order_relaxed);
    gfxdk::g_touchMark[0].store(mark_alpha, std::memory_order_relaxed);
    gfxdk::g_touchMark[1].store(mark_u, std::memory_order_relaxed), gfxdk::g_touchMark[2].store(mark_v, std::memory_order_relaxed);
}
bool gamepad_touch(float x, float y, float& tx, float& ty) {
    const int rx = gfxdk::g_padRect[0], ry = gfxdk::g_padRect[1], rw = gfxdk::g_padRect[2], rh = gfxdk::g_padRect[3];
    x *= float(gfxdk::g_winW), y *= float(gfxdk::g_winH);  // (window pixels)
    if (rw <= 0 || rh <= 0 || x < rx || y < ry || x >= rx + rw || y >= ry + rh) return false;
    tx = (x - rx) / float(rw);
    ty = (y - ry) / float(rh);
    return true;
}
int fps_overlay_mode() { return gfxdk::overlay_mode(); }
void set_fps_overlay_mode(int mode) { gfxdk::g_fpsMode = std::clamp(mode, 0, 2); }
bool skip_ao() { return gfxdk::g_skipAo.load(std::memory_order_relaxed); }
void set_skip_ao(bool on) {
    if (gfxdk::g_skipAo.exchange(on) != on) LOG("[dk] skip ambient occlusion %s (frame %llu)", on ? "on" : "off", (unsigned long long)gfxdk::R.frame);
}
float shadow_scale() { return gfxdk::shadow_scale(); }
void set_shadow_scale(float s) { gfxdk::set_shadow_scale(s); }
bool aniso() { return gfxdk::aniso_enabled(); }
void set_aniso(bool on) { gfxdk::set_aniso(on); }
int aniso_level() { return gfxdk::aniso_level(); }
void set_aniso_level(int n) { gfxdk::set_aniso_level(n); }
bool fxaa() { return gfxdk::fxaa_enabled(); }
void set_fxaa(bool on) { gfxdk::set_fxaa(on); }
bool fxaa_hud_marks() { return gfxdk::hud_marks_on(); }
void set_fxaa_hud_marks(bool on) { gfxdk::set_hud_marks(on); }
bool bloom() { return gfxdk::bloom_enabled(); }
void set_bloom(bool on) { gfxdk::set_bloom(on); }
bool distance_blur() { return gfxdk::blur_enabled(); }
void set_distance_blur(bool on) { gfxdk::set_blur(on); }
float dynamic_res_scale() { return gfxdk::res_scale_shown(); }  // the internal resolution in use (dynamic or not)
bool draw_opt(int which) {
    using namespace gfxdk;
    switch (which) {
    case kOptFixedSkip: return g_fixedSkip.load(std::memory_order_relaxed);
    case kOptDepthOnly: return g_depthOnly.load(std::memory_order_relaxed);
    case kOptTexSharedCache: return g_texSharedCache.load(std::memory_order_relaxed);
    case kOptVtxLayoutCache: return g_vtxLayoutCache.load(std::memory_order_relaxed);
    case kOptBigSubmits: return g_submitDraws.load(std::memory_order_relaxed) >= kBigSubmitDraws;
    case kOptProfiler: return rprof::enabled();
    case kOptPrefetch: return g_prefetch.load(std::memory_order_relaxed);
    case kOptRegGens: return g_regGens.load(std::memory_order_relaxed);
    case kOptSkipTv: return g_skipTv.load(std::memory_order_relaxed);
    case kOptTargetMemo2: return g_targetMemo2.load(std::memory_order_relaxed);
    case kOptFixedMemo: return g_fixedMemo.load(std::memory_order_relaxed);
    case kOptVtxIdentity: return g_vtxIdentity.load(std::memory_order_relaxed);
    case kOptAsyncCopy: return g_asyncCopy.load(std::memory_order_relaxed);
    default: return false;
    }
}
// (the settings overlay, on the render thread between draws)
void set_draw_opt(int which, bool on) {
    using namespace gfxdk;
    if (which < 0 || which >= kDrawOpts || draw_opt(which) == on) return;
    static const char* const names[kDrawOpts] = {
        "fixed state skip (WWHD_DK_FIXED_SKIP)", "depth-only draws without their pixel shader (WWHD_DK_DEPTH_ONLY)",
        "texture lookups at shared addresses cached (WWHD_DK_TEX_SHARED_CACHE)",
        "vertex layouts kept per vertex shader (WWHD_DK_VTX_LAYOUT_CACHE)",
        "a submit every 1024 draws instead of 256 (WWHD_DK_SUBMIT_DRAWS)", "render-thread profiler (WWHD_PROFILE)",
        "shader data prefetched at each draw (WWHD_DK_PREFETCH)",
        "targets, fixed state and viewport skipped while their registers are unchanged (WWHD_DK_REG_GENS)",
        "the TV picture not drawn while the window shows the GamePad's (WWHD_DK_SKIP_TV)",
        "target memo by state words, same-frame target checks skipped (WWHD_DK_TARGET_MEMO2)",
        "fixed state in three memos (WWHD_DK_FIXED_MEMO)", "vertex states by layout identity (WWHD_DK_VTX_IDENTITY)",
        "vertex copies on the copy thread (WWHD_DK_ASYNC_COPY)"};
    switch (which) {
    case kOptFixedSkip: g_fixedSkip = on; break;
    case kOptDepthOnly: g_depthOnly = on; break;
    case kOptTexSharedCache:
        g_texSharedCache = on;
        R.surfaceEpoch++;  // the draw path's texture lookups again, with the new rule
        break;
    case kOptVtxLayoutCache: g_vtxLayoutCache = on; break;
    case kOptBigSubmits: g_submitDraws = on ? kBigSubmitDraws : kSmallSubmitDraws; break;
    case kOptProfiler: rprof::set_enabled(on); break;
    case kOptPrefetch: g_prefetch = on; break;
    case kOptRegGens: g_regGens = on; break;
    case kOptSkipTv: g_skipTv = on; break;
    case kOptTargetMemo2: g_targetMemo2 = on; break;
    case kOptFixedMemo: g_fixedMemo = on; break;
    case kOptVtxIdentity: g_vtxIdentity = on; break;
    case kOptAsyncCopy: g_asyncCopy = on; break;
    }
    LOG("[dk] A/B: %s %s from frame %llu (menu)", names[which], on ? "ON" : "OFF", (unsigned long long)R.frame + 1);
}
void set_resolution_profile(float scale, bool dynamic) {
    gfxdk::g_profileScale.store(scale, std::memory_order_relaxed);
    gfxdk::g_profileDynamic.store(dynamic, std::memory_order_relaxed);
    gfxdk::g_profileSeq.fetch_add(1, std::memory_order_release);
}
std::string clock_report_now() { return gfxdk::clock_report(); }
void request_capture() { gfxdk::g_captureRequested = true; }
uint64_t request_pictures() {
    gfxdk::g_picturesRequested = true;
    return std::atomic_ref<uint64_t>(gfxdk::R.frame).load() + 1;
}
uint64_t pictures_done_frame() { return gfxdk::capture_done_frame(); }
}  // namespace gfxsw

namespace render {
namespace {
// a GX2 command the renderer cannot handle is skipped (and reported) rather than ending the game, as gfx/gl;
// deko3d's own errors end it through debug_message / check_queue (fatal)
template <class F> void guarded(const char* what, F&& f) {
    try {
        gfxdk::begin_commands();
        f();
    } catch (const std::exception& e) {
        static int reported = 0;
        if (reported++ < 50) LOG("[dk] %s skipped: %s", what, e.what());
    }
}
}  // namespace
const Backend& deko3d_backend() {
    using gfxdk::R;
    static const Backend b = [] {
        Backend b{};
        b.api = Api::Platform;  // registered through renderer_ext.h (register_deko3d below)
        b.init = gfxdk::init;
        b.run_main_loop = gfxdk::run_main_loop;
        b.peek_z = gfxdk::peek_z;  // (this fork, #94) the sun's corona and lens flare
        // GX2 render thread: the draw path (dk_draw.h) and the surfaces (dk_surfaces.h)
        b.draw = [](const uint32_t* regs, uint32_t prim, uint32_t count, uint32_t indexType, uint32_t indexAddr,
                    uint32_t baseVertex, uint32_t instances) {
            guarded("draw", [&] { gfxdk::draw(regs, prim, count, indexType, indexAddr, baseVertex, instances); });
        };
        b.clear_color = [](const uint32_t* regs, uint32_t cb, const float rgba[4]) {
            guarded("color clear", [&] { gfxdk::clear_color(regs, cb, rgba); });
        };
        b.clear_depth_stencil = [](const uint32_t* regs, uint32_t db, float depth, uint32_t stencil, uint32_t flags) {
            guarded("depth clear", [&] { gfxdk::clear_depth_stencil(regs, db, depth, stencil, flags); });
        };
        b.copy_surface = [](uint32_t src, uint32_t srcMip, uint32_t srcSlice, uint32_t dst, uint32_t dstMip,
                            uint32_t dstSlice) {
            guarded("surface copy", [&] { gfxdk::copy_surface(src, srcMip, srcSlice, dst, dstMip, dstSlice); });
        };
        b.copy_to_scan = [](uint32_t cb, uint32_t target) {
            guarded("scan copy", [&] { gfxdk::copy_to_scan(cb, target); });
        };
        b.swap = gfxdk::swap;
        b.set_frame_aspect = [](float) {};
        b.target_aspect_factors = [](uint32_t, uint32_t, float& kx, float& ky) {
            kx = ky = 1.0f;
            return false;
        };
        b.frames_completed = [] { return R.completed.load(); };
        b.with_autorelease_pool = [](void (*fn)()) { fn(); };
        b.set_tv_format = [](uint32_t format, bool tv) {
            if (tv) R.tvSrgb = (format & 0x400) != 0;
        };
        b.invalidate = [](uint32_t flags, uint32_t addr, uint32_t size) {
            gfxdk::note_invalidate(flags, addr, size);  // (P4 index lists; base/p7 YEXP_IDX_KEEP ranges)
            guarded("invalidate", [&] { gfxdk::invalidate(flags, addr, size); });
            gfxdk::occlusion_poll();  // (scbl-nx) a game waiting for a query invalidates its memory between polls
        };
        // GX2Flush / GX2DrawDone: what is recorded goes to the GPU (dk_draw.h submit_commands). The GPU itself is
        // waited for only when it wrote a surface the CPU reads (guest_writeback, dk_surfaces.h)
        b.guest_flush = [] {
            R.counts.flushes++;
            guarded("flush", [] {
                gfxdk::guest_writeback_async();  // (scbl-nx) results the CPU reads after its fence: copied out now
                // (scbl-nx) Blacklist flushes ~100 times a frame, often after a draw or two: each submit cost ~40 us on
                // the render thread (~4 ms a frame). A flush sends the commands when 48 draws or 1 ms of recording
                // have gathered since the last submit, or when the game waits for its result (a query; waits,
                // presents and CPU-read surfaces submit on their own). WWHD_DK_FLUSH_DRAWS=0: every flush, as before
                static const uint64_t minDraws = [] {
                    const char* e = getenv("WWHD_DK_FLUSH_DRAWS");
                    return e && *e ? strtoull(e, nullptr, 10) : 48ull;
                }();
                static uint64_t lastDraws = 0, lastNs = 0;
                const uint64_t now = gfxdk::now_ns();
                if (minDraws && !gx2::g_flush_forced && R.drawCount - lastDraws < minDraws && now - lastNs < 1'000'000) {
                    R.perf.flushesDeferred++;
                    return;
                }
                lastDraws = R.drawCount;
                lastNs = now;
                gfxdk::submit_commands("GX2Flush");
            });
            gfxdk::occlusion_poll();
        };
        b.wait_idle = [] {
            R.counts.waits++;
            R.streamGen++;  // guest data the game changes after GX2DrawDone is uploaded again
            gfxdk::note_wait_idle();
            guarded("wait", [] {
                gfxdk::guest_writeback_finish();  // (scbl-nx) the copies started at the last GX2Flush: their fence only
                gfxdk::guest_writeback();  // the CPU-read surfaces the GPU wrote since (then the GPU is waited for)
                gfxdk::submit_commands("GX2DrawDone");
            });
        };
        // save states (gx2_ss_drain, backend_hooks.h draw_done): GX2DrawDone's whole work, and then the GPU itself:
        // the state must not be read or replaced while the GPU still runs commands that read guest data
        b.gpu_idle = [] {
            R.counts.waits++;
            R.streamGen++;
            gfxdk::note_wait_idle();
            guarded("gpu idle", [] {
                gfxdk::guest_writeback();
                gfxdk::submit_commands("save state");
                dkQueueWaitIdle(R.queue);
            });
        };
        // deko3d translates shaders as the OpenGL renderer does (the decompiler's OpenGL mode): register fields
        // its shader key ignores don't count as shader changes (gx2/backend_hooks.h)
        b.shader_key_mask = [](uint32_t reg, uint32_t& mask) {
            if (reg == Latte::REGADDR::SX_ALPHA_REF) {  // a uniform (uf_alphaTestRef)
                mask = 0;
                return true;
            }
            return gx2::vulkan_shader_key_mask(reg, mask);
        };
        b.ss_reset = [] {
            gfxdk::idx_keep_state_load();  // (base/p7)
            gfxdk::ss_reset_surfaces();
            gfxdk::reset_shader_memoization();
        };
        b.frame_count = [] { return std::atomic_ref<uint64_t>(R.frame).load(); };
        b.request_tv_dump = [](const std::string&, int) {};
        b.request_capture = [] { gfxsw::request_capture(); };
        b.shutdown = [] { gfxdk::save_shader_cache(); };  // the queue belongs to the render thread
        b.res_scale = gfxdk::requested_res_scale;
        b.set_res_scale = gfxdk::set_res_scale;
        b.ao_mode = gfxdk::ao_mode;  // (read-only, as gfx/gl: WWHD_AO_MODE chooses it)
        b.set_ao_mode = [](int) {};
        b.ao_hires = [] { return false; };
        b.set_ao_hires = [](bool) {};
        b.aniso = gfxdk::aniso_enabled;
        b.set_aniso = gfxdk::set_aniso;
        b.fxaa = gfxdk::fxaa_enabled;
        b.set_fxaa = gfxdk::set_fxaa;
        b.hud_mark = [](const uint32_t* regs) { gfxdk::hud_mark(regs); };
        b.feature_available = [](int f) { return f == render::kFeatureAniso || f == render::kFeatureFXAA; };
        return b;
    }();
    return b;
}

// deko3d as upstream's platform backend (renderer_ext.h): main_switch::start() registers it before
// render::choose(); the default renderer, "deko3d" for --renderer= / WWHD_RENDERER_RUNTIME
void register_deko3d() {
    ext::register_backend({"deko3d", "deko3d", &deko3d_backend(), true, gfxdk::select_decompiler});
}
}  // namespace render
