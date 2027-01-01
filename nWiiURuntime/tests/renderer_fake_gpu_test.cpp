// nxdrawpkt2: the renderer wiring (wiiu_renderer.h) on a fake SDL_GPU device (fake_sdl_gpu.h, the shape of the
// Switch deko3d shim). A real WiiURenderer (SDL dummy video / audio, software present renderer) runs the live
// render thread (NWIIU_RENDER_THREAD=1) on a GX2 command stream issued through the real Gx2Runtime HLE: two
// recorded display lists (sites; list A called twice per frame), with guest edits on a fixed schedule, each
// notified the way the title does (GX2Invalidate): vertex bytes, texture image content, the pixel program, then a
// list re-recorded with other state. (Display lists carry texture descriptors and index data by value, so a
// descriptor or index edit after recording is not seen by any mode.) Each edit must change the draws of the
// frame it lands in. Synthetic Latte programs (the latte_shader_test shapes) and synthetic surfaces only.
// The scenario runs in a child process per NWIIU_NX_DRAW_PACKET mode (off / 1 / verify; renderer words are read
// once per process). Every draw the fake device receives (pipeline serial, bound vertex / index content hashes,
// texture + sampler serials, uniform hashes, draw arguments) is folded into a digest. Pass: the same digest and
// draw count in all three modes, draws > 0, every slot hit in mode 1, `bad=0` for every slot in verify.
// nxdrawalloc NWIIU_NX_RENDER_ARENA=1: the same digest with the word on (packets on and off, with NX_MALLOC's draw
// scratch for the stream pool, on the legacy index path without VTX_RANGE, and in a churn scenario where list A
// is re-recorded every frame (new sites each frame, packet cap 16: sweeps + payload recycling)); and fewer
// operator new calls per draw on the thread that executes the draws.
// nxublock step 1: the fake implements the shim's range-binding API (wiiu_gpu.h NWIIU_UBLOCK_RANGE_API)
#define NWIIU_UBLOCK_FAKE 1
#include "fake_sdl_gpu.h"
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"
#include "runtime/wiiu_renderer.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <new>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

using namespace nwii::runtime;

// nxublock step 1: GPU memory = host memory (the "GPU address" is the host pointer), bindings into the fake's
// per-command-buffer table (folded into each draw's uniform hash).
SDL_GPUTexture* nx_gpu_swizzle_view(SDL_GPUDevice*, SDL_GPUTexture*, const uint8_t[4]) {
    return fakegpu::make<SDL_GPUTexture>(6);
}
uint8_t* nx_gpu_ublock_chunk(SDL_GPUDevice*, uint32_t bytes, uint64_t* gpu) {
    static std::deque<std::vector<uint8_t>> chunks;
    static std::mutex m;
    std::lock_guard lock(m);
    if (std::getenv("NWIIU_RFG_UBLOCK_NOMEM") != nullptr) return nullptr;  // nxreview1225: no GPU memory at all
    auto& c = chunks.emplace_back(size_t{bytes} + 0x100);
    auto* p = c.data() + ((0x100 - (reinterpret_cast<uintptr_t>(c.data()) & 0xFF)) & 0xFF);
    *gpu = reinterpret_cast<uint64_t>(p);
    return p;
}
bool nx_gpu_bind_uniform_range(SDL_GPUCommandBuffer*, int stage, uint32_t slot, uint64_t gpu, uint32_t size) {
    if (stage < 0 || stage > 1 || slot == 0 || slot >= 16 || (gpu & 0xFF) != 0 || size % 0x100 != 0) return false;
    if (gpu == 0) ++fakegpu::log().ub_null;
    fakegpu::log().ub[stage][slot] = {reinterpret_cast<const uint8_t*>(gpu), size};
    ++fakegpu::log().ub_binds;
    return true;
}

// nxalphafold: the shim's variant entry (wiiu_gpu.h NWIIU_NX_SHADER_VARIANT_API). The fake has no DKSH: a variant
// request gives the same kind of shader object as the plain call (same serial order), and is counted.
std::atomic<uint64_t> g_af_requests{0};
SDL_GPUShader* nx_gpu_create_shader_variant(SDL_GPUDevice* d, const SDL_GPUShaderCreateInfo* info, const char* variant) {
    if (variant != nullptr && std::string(variant) == "af") ++g_af_requests;
    return SDL_CreateGPUShader(d, info);
}

namespace {
thread_local uint64_t t_news = 0;  // nxdrawalloc: operator new calls of this thread
}
#ifdef NWIIU_TEST_ACENSUS  // nxcensus2 (renderer_fake_gpu_acensus_test): nx_alloc_census_hook_tu.cpp
void acensus_test_alloc(const void* p, std::size_t n);
void acensus_test_free(const void* p);
#else
static inline void acensus_test_alloc(const void*, std::size_t) {}
static inline void acensus_test_free(const void*) {}
#endif
void* operator new(std::size_t n) {
    ++t_news;
    if (void* p = std::malloc(n ? n : 1)) {
        acensus_test_alloc(p, n);
        return p;
    }
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {
    acensus_test_free(p);
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept { operator delete(p); }

namespace {
constexpr uint32_t kReturn = 0x02000000, kData = 0x10000000, kList = 0x30000000, kStack = 0x40000000;
enum : uint32_t {
    Begin, End, Call, DrawIndexed, VShader, PShader, FShader, Attrib, PTexture, Sampler, ColorBuffer, Masks,
    Swap, DrawDone, Invalidate, VBlock, CopyScan, SetTv, VRegs, PRegs, DepthBuf, kCount
};
constexpr std::array<const char*, kCount> kNames{
    "GX2BeginDisplayListEx", "GX2EndDisplayList", "GX2CallDisplayList", "GX2DrawIndexedEx",
    "GX2SetVertexShader", "GX2SetPixelShader", "GX2SetFetchShader", "GX2SetAttribBuffer", "GX2SetPixelTexture",
    "GX2SetPixelSampler", "GX2SetColorBuffer", "GX2SetTargetChannelMasks", "GX2SwapScanBuffers", "GX2DrawDone",
    "GX2Invalidate", "GX2SetVertexUniformBlock", "GX2CopyColorBufferToScanBuffer", "GX2SetTVBuffer",
    "GX2SetVertexUniformReg", "GX2SetPixelUniformReg", "GX2SetDepthBuffer"};

// ---- synthetic Latte programs (little-endian words, as latte_shader_test builds them) ----
void put_word(std::vector<uint8_t>& b, size_t o, uint32_t v) {
    b[o] = uint8_t(v), b[o + 1] = uint8_t(v >> 8), b[o + 2] = uint8_t(v >> 16), b[o + 3] = uint8_t(v >> 24);
}
uint32_t cf_normal(uint32_t address, uint32_t opcode, uint32_t count, bool end = false) {
    return (opcode << 23) | ((count - 1) << 10) | (uint32_t{end} << 21) | 0x80000000u | address;
}
uint32_t cf_export(uint32_t gpr, uint32_t type, uint32_t base) { return base | (type << 13) | (gpr << 15); }
uint32_t cf_export_word(bool end) {
    return (0x28u << 23) | (1u << 28) | (uint32_t{end} << 21) | 0x80000000u | (1u << 3) | (2u << 6) | (3u << 9);
}
uint32_t alu_mov_word0(uint32_t source, uint32_t channel, bool last) {
    return source | (channel << 10) | (uint32_t{last} << 31);
}
uint32_t alu_mov_word1(uint32_t destination, uint32_t channel) {
    return (0x19u << 7) | (1u << 4) | (destination << 21) | (channel << 29);
}
std::vector<uint8_t> vertex_program() {
    std::vector<uint8_t> b(48);
    put_word(b, 0, 0);
    put_word(b, 4, cf_normal(0, 0x13, 1));
    put_word(b, 8, 4);
    put_word(b, 12, (8u << 26) | ((2u - 1) << 18) | 0x80000000u);
    put_word(b, 16, cf_export(0, 1, 60));
    put_word(b, 20, cf_export_word(false));
    put_word(b, 24, cf_export(1, 2, 0));
    put_word(b, 28, cf_export_word(true));
    put_word(b, 32, alu_mov_word0(1, 0, false));
    put_word(b, 36, alu_mov_word1(0, 0));
    put_word(b, 40, alu_mov_word0(1, 1, true));
    put_word(b, 44, alu_mov_word1(0, 1));
    return b;
}
std::vector<uint8_t> pixel_program() {
    std::vector<uint8_t> b(32);
    put_word(b, 0, 2);
    put_word(b, 4, cf_normal(2, 1, 1));
    put_word(b, 8, cf_export(0, 0, 0));
    put_word(b, 12, cf_export_word(true));
    put_word(b, 16, 0x10u);
    put_word(b, 20, 0xF00D1000u);
    put_word(b, 24, 0x10800000u);
    return b;
}
// nxublock NWIIU_RFG_UBLOCK=1: a vertex program whose position x comes from uniform block 3, vector 32 (kcache;
// latte_shader_test uniform_block_vertex_program), so the block's bytes reach the draws' uniform images.
std::vector<uint8_t> ublock_vertex_program() {
    std::vector<uint8_t> b(24);
    put_word(b, 0, 2 | (3u << 22));
    put_word(b, 4, (8u << 26) | (2u << 2) | 0x80000000u);
    put_word(b, 8, cf_export(1, 1, 60));
    put_word(b, 12, cf_export_word(true));
    put_word(b, 16, alu_mov_word0(128, 0, true));
    put_word(b, 20, alu_mov_word1(1, 0));
    return b;
}
bool rfg_ublock() { return std::getenv("NWIIU_RFG_UBLOCK") != nullptr; }
// nxublock step 0b T4: no per-frame DrawDone (the render thread falls behind the guest) and every frame the
// block's unreferenced vectors are rewritten + invalidated (the referenced vector 32 keeps its value).
bool rfg_ublock_lag() { return std::getenv("NWIIU_RFG_UBLOCK_LAG") != nullptr; }
// nxdeltatex NWIIU_RFG_DTEX=1: frames of A, A, B with mid-frame texture / sampler edits (frames 80, 100)
bool rfg_dtex() { return std::getenv("NWIIU_RFG_DTEX") != nullptr; }
// nxscanmemo NWIIU_RFG_IDXEDIT=1: list A's index buffer is rewritten at frame 220 (other drawn vertex range)
bool rfg_idxedit() { return std::getenv("NWIIU_RFG_IDXEDIT") != nullptr; }
// nxscalectl NWIIU_RFG_DRES=1: a 1280x720 colour buffer copied to the TV every frame; fake GPU busy 40 ms per swap
bool rfg_dres() { return std::getenv("NWIIU_RFG_DRES") != nullptr; }
constexpr uint32_t kScene = 0x28000000, kTv = 0x29000000;
// The retained store serves no range under 16 bytes (NWIIU_NX_GEN_MIN's floor), so 6 u16 indices never reach the
// scan memo: with IDXEDIT a draw has 12 indices (24 bytes), the same vertex range as the 6.
uint32_t rfg_index_count() { return rfg_idxedit() ? 12u : 6u; }
// nxregspan NWIIU_RFG_REGS=1: per-frame uniform register writes
bool rfg_regs() { return std::getenv("NWIIU_RFG_REGS") != nullptr; }
std::vector<uint8_t> fetch_program() {
    std::vector<uint8_t> b(32);
    put_word(b, 0, 2);
    put_word(b, 4, cf_normal(2, 3, 1));
    put_word(b, 8, 0);
    put_word(b, 12, cf_normal(0, 0x14, 1));
    put_word(b, 16, 0x1C00A001u);
    put_word(b, 20, 0x27961000u);
    put_word(b, 24, 0x000A0000u);
    return b;
}

// ---- guest layout ----
constexpr uint32_t kVs = kData + 0x3000, kPs = kData + 0x3600, kFs = kData + 0x3A00;
constexpr uint32_t kVsProg = kData + 0x6000, kPsProg = kData + 0x6400, kFsProg = kData + 0x6800;
constexpr uint32_t kColor = kData + 0x1000, kTexA = kData + 0x1200, kTexB = kData + 0x1400;
constexpr uint32_t kSamp = kData + 0x1600;
// asa-popup-1231 NWIIU_RFG_BADCB=1: colour buffers no SDL texture can have (0x64, 20000x16), each drawn once
constexpr uint32_t kBadEmpty = kData + 0x1800, kBadHuge = kData + 0x1900;
// asa-mac-popup2-1231 (gx2_null_color.h), same word: ASA's null colour buffer (no image; 64x64 and fmt 1.0f, then
// 0x0 and fmt 0.36f the next frame) drawn next to a 48x48 depth buffer
constexpr uint32_t kBadNull = kData + 0x1A00, kDepth = kData + 0x1B00, kDepthNull = kData + 0x1C00;
bool rfg_badcb() { return std::getenv("NWIIU_RFG_BADCB") != nullptr; }
constexpr uint32_t kVb0 = kData + 0x10000, kVb1 = kData + 0x11000;  // own pages (generations are per 4 KiB)
constexpr uint32_t kIb0 = kData + 0x12000, kIb1 = kData + 0x13000;
constexpr uint32_t kUb = kData + 0x14000, kUbSize = 1024;  // nxublock: own page
constexpr uint32_t kImg = kData + 0x20000, kImgA = kData + 0x40000, kImgB = kData + 0x41000;

struct Scenario {
    ExecutionImage image;
    std::unique_ptr<CafeRuntime> runtime;
    std::unique_ptr<Executor> executor;
    Scenario() {
        const std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
        image.memory.map(kReturn, 4, {true, false, true}, branch);
        image.memory.map(kData, 0x80000, {true, true, false});
        image.memory.map(kList, 0x8000, {true, true, false});
        image.memory.map(kStack, 0x10000, {true, true, false});
        for (uint32_t i = 0; i < kNames.size(); ++i)
            image.imports.emplace(0xC0000000 + i * 4, ImportTarget{"gx2", kNames[i]});
        runtime = std::make_unique<CafeRuntime>(image);
        executor = std::make_unique<Executor>(image);
        runtime->register_imports(*executor);
        auto& m = image.memory;
        const auto bytes = [&](uint32_t a, const std::vector<uint8_t>& b) { m.write_bytes(a, b, 0); };
        bytes(kVsProg, rfg_ublock() ? ublock_vertex_program() : vertex_program());
        if (rfg_ublock()) ublock_fill(1);
        bytes(kPsProg, pixel_program());
        bytes(kFsProg, fetch_program());
        m.write32(kVs + 0xD0, rfg_ublock() ? 24 : 48, 0), m.write32(kVs + 0xD4, kVsProg, 0);
        // VS regs: semantic table (word 16 = count, 17.. = ids) naming every fetch semantic, so the fetch
        // shader's input is kept (latte_vertex_inputs)
        m.write32(kVs + 16 * 4, 32, 0);
        for (uint32_t i = 0; i < 32; ++i) m.write32(kVs + (17 + i) * 4, i, 0);
        m.write32(kPs + 0xA4, 32, 0), m.write32(kPs + 0xA8, kPsProg, 0);
        m.write32(kFs + 0x08, 32, 0), m.write32(kFs + 0x0C, kFsProg, 0);
        if (rfg_dres()) {
            image.memory.map(kScene, 0x400000, {true, true, false});
            surface(kColor, 1280, 720, kScene, 2);
            image.memory.map(kTv, 0x400000, {true, true, false});
        } else {
            surface(kColor, 64, 64, kImg, 2);
        }
        surface(kTexA, 16, 16, kImgA, 1);
        surface(kTexB, 16, 16, kImgB, 1);
        if (rfg_badcb()) {
            surface(kBadEmpty, 0, 64, kImg + 0x8000, 2);
            surface(kBadHuge, 20000, 16, kImg + 0x8000, 2);
            surface(kBadNull, 64, 64, 0, 2);
            m.write32(kBadNull + 0x14, 0x3F800000u, 0);
            surface(kDepth, 48, 48, kImg + 0x10000, 4);
            m.write32(kDepth + 0x14, 0x011, 0);  // D24_S8
            surface(kDepthNull, 64, 64, 0, 4);   // ASA's null depth buffer (image 0) for colour-only targets
            m.write32(kDepthNull + 0x14, 0x011, 0);
        }
        for (uint32_t i = 0; i < 16; ++i) m.write32(kSamp + i * 4, 0, 0);
        vertices(kVb0, 1);
        vertices(kVb1, 2);
        indices(kIb0, 0);
        indices(kIb1, 1);
        for (uint32_t i = 0; i < 16 * 16; ++i) m.write32(kImgA + i * 4, 0xFF0000FFu + i, 0), m.write32(kImgB + i * 4, 0x00FF00FFu + i, 0);
    }
    void surface(uint32_t a, uint32_t w, uint32_t h, uint32_t image_address, uint32_t use) {
        auto& m = image.memory;
        for (uint32_t o = 0; o < 0xA0; o += 4) m.write32(a + o, 0, 0);
        m.write32(a + 0x00, 1, 0);          // dim 2D
        m.write32(a + 0x04, w, 0);
        m.write32(a + 0x08, h, 0);
        m.write32(a + 0x0C, 1, 0);          // depth
        m.write32(a + 0x10, 1, 0);          // mips
        m.write32(a + 0x14, 0x1A, 0);       // RGBA8 unorm
        m.write32(a + 0x1C, use, 0);
        m.write32(a + 0x20, w * h * 4, 0);  // image size
        m.write32(a + 0x24, image_address, 0);
        m.write32(a + 0x30, 1, 0);          // linear aligned
        m.write32(a + 0x3C, w, 0);          // pitch
        m.write32(a + 0x84, 0x00010203, 0);  // component select
    }
    // little-endian float words, as the title writes uniform blocks
    void ublock_fill(uint32_t seed) {
        std::vector<uint8_t> b(kUbSize);
        for (uint32_t i = 0; i < kUbSize / 4; ++i) put_word(b, i * 4, std::bit_cast<uint32_t>(0.001f * float(i + seed)));
        image.memory.write_bytes(kUb, b, 0);
    }
    void vertices(uint32_t a, uint32_t seed) {
        for (uint32_t i = 0; i < 16; ++i)
            for (uint32_t c = 0; c < 4; ++c) {
                const float v = (c == 3) ? 1.0f : 0.1f * float(i % 4) * float(seed) - 0.5f + 0.01f * float(c);
                image.memory.write32(a + i * 16 + c * 4, std::bit_cast<uint32_t>(v), 0);
            }
    }
    void indices(uint32_t a, uint32_t shift) {
        for (uint32_t i = 0; i < rfg_index_count(); ++i)
            image.memory.write16(a + i * 2, static_cast<uint16_t>((i % 6 + shift) % 8), 0);
    }
    uint32_t issue(uint32_t id, std::initializer_list<uint32_t> args) {
        CPUContext cpu;
        cpu.pc = 0xC0000000 + id * 4;
        cpu.lr = kReturn;
        cpu.gpr[1] = kStack + 0x8000;
        uint32_t i = 3;
        for (auto a : args) cpu.gpr[i++] = a;
        executor->run(cpu, 1);
        if (cpu.pc != kReturn) {
            std::fprintf(stderr, "command %s did not return\n", kNames[id]);
            std::exit(3);
        }
        return cpu.gpr[3];
    }
    uint32_t record(uint32_t list, uint32_t tex, uint32_t vb, uint32_t ib) {
        issue(Begin, {list, 0x800, 0});
        issue(VShader, {kVs});
        issue(PShader, {kPs});
        issue(FShader, {kFs});
        issue(Masks, {0xF, 0, 0, 0, 0, 0, 0, 0});
        issue(PTexture, {tex, 0});
        issue(Sampler, {kSamp, 0});
        issue(Attrib, {0, 16 * 16, 16, vb});
        // NWIIU_RFG_UBLOCK_SHORT: a 256-byte block, so the VS's vector 32 lies past it and reads zero
        if (rfg_ublock()) issue(VBlock, {3, std::getenv("NWIIU_RFG_UBLOCK_SHORT") ? 256u : kUbSize, kUb});
        issue(DrawIndexed, {4, rfg_index_count(), 4, ib, 0, 1});
        return issue(End, {list});
    }
    // The guest side: record, then frames of two list calls each (sites), edits on a fixed schedule.
    void guest(int frames) {
        issue(ColorBuffer, {kColor, 0});
        if (rfg_dres()) issue(SetTv, {kTv, 1280 * 720 * 4, 3, 0x1A, 1});
        uint32_t size_a = record(kList, kTexA, kVb0, kIb0);
        const uint32_t size_b = record(kList + 0x1000, kTexB, kVb1, kIb1);
        // nxdrawalloc NWIIU_RFG_CHURN=1: list A re-recorded every frame (alternating buffers), same content
        const bool churn = std::getenv("NWIIU_RFG_CHURN") != nullptr;
        const bool dtex = rfg_dtex();
        uint32_t list_a = kList;
        for (int f = 0; f < frames; ++f) {
            if (churn && f != 160) {
                list_a = (f & 1) ? kList + 0x2000 : kList;
                size_a = f < 160 ? record(list_a, kTexA, kVb0, kIb0) : record(list_a, kTexB, kVb1, kIb0);
            }
            if (f == 40) {  // vertex bytes rewritten, notified (attribute buffer invalidate)
                vertices(kVb0, 3);
                issue(Invalidate, {0x41, kVb0, 0x100});
            }
            if (f == 80) {  // texture image content rewritten, notified (texture invalidate)
                const uint32_t img = dtex ? kImgA : kImgB;  // nxdeltatex: the texture of the kept A units
                for (uint32_t i = 0; i < 16 * 16; ++i) image.memory.write32(img + i * 4, 0x0000FFFFu ^ i, 0);
                issue(Invalidate, {0x42, img, 16 * 16 * 4});
            }
            if (f == 100 && dtex) image.memory.write32(kSamp, 1, 0);  // nxdeltatex: sampler word 0 (clamp x)
            if (f == 120) {  // pixel program rewritten, notified (shader invalidate)
                auto ps = pixel_program();
                put_word(ps, 16, 0x0Fu);
                image.memory.write_bytes(kPsProg, ps, 0);
                issue(Invalidate, {0x48, kPsProg, 32});
            }
            if (rfg_ublock() && rfg_ublock_lag()) {
                std::vector<uint8_t> b(512);
                for (uint32_t i = 0; i < 128; ++i) put_word(b, i * 4, 0xC0DE0000u + uint32_t(f) * 131u + i);
                image.memory.write_bytes(kUb, b, 0);  // vectors 0..31 only
                issue(Invalidate, {0x44, kUb, kUbSize});
            }
            if (f == 200 && rfg_ublock()) {  // nxublock: uniform block rewritten, notified (uniform invalidate)
                ublock_fill(7);
                issue(Invalidate, {0x44, kUb, kUbSize});
            }
            if (f == 220 && rfg_idxedit()) {
                indices(kIb0, 2);
                issue(Invalidate, {0x41, kIb0, 0x100});
                size_a = record(kList, kTexB, kVb1, kIb0);  // lists carry indices by value
            }
            if (f == 160) {
                list_a = kList;
                size_a = record(kList, kTexB, kVb1, kIb0);  // list A re-recorded (new sites)
            }
            if (rfg_regs()) {
                // nxregspan: register writes outside the lists; contents change every frame, the written range grows
                // (and once a far word is written the extent stays there, as the banks' marks do)
                constexpr uint32_t kRegData = kData + 0x15000;
                for (uint32_t i = 0; i < 64; ++i) image.memory.write32(kRegData + i * 4, 0x3F000000u + uint32_t(f) * 67u + i, 0);
                const uint32_t n = 4 + uint32_t(f / 16) * 2;
                issue(VRegs, {0, n > 48 ? 48 : n, kRegData});
                issue(PRegs, {4, 5, kRegData + 16});
                if (f == 250) issue(VRegs, {600, 1, kRegData});
            }
            if (dtex) {
                // nxdeltatex: A, A, B, A (the second A reuses the first one's texture + sampler units; with the
                // reset dropped, the first A of a frame would reuse the last A of the previous one)
                issue(Call, {list_a, size_a});
                issue(Call, {list_a, size_a});
                issue(Call, {kList + 0x1000, size_b});
                issue(Call, {list_a, size_a});
            } else {
                issue(Call, {list_a, size_a});
                issue(Call, {kList + 0x1000, size_b});
                issue(Call, {list_a, size_a});
            }
            if (rfg_badcb() && (f == 60 || f == 61)) {  // asa-popup-1231: one draw into an impossible target
                issue(ColorBuffer, {f == 60 ? kBadEmpty : kBadHuge, 0});
                issue(Call, {list_a, size_a});
                issue(ColorBuffer, {kColor, 0});
            }
            if (rfg_badcb() && (f == 62 || f == 63)) {  // asa-mac-popup2: the null colour buffer + a depth buffer
                if (f == 63) {  // the title's words move under the bound struct (ASA: 0x0, fmt 0.36f)
                    image.memory.write32(kBadNull + 0x04, 0, 0), image.memory.write32(kBadNull + 0x08, 0, 0);
                    image.memory.write32(kBadNull + 0x14, 0x3EB7FFA1u, 0);
                }
                issue(DepthBuf, {kDepth});
                issue(ColorBuffer, {kBadNull, 0});
                issue(Call, {list_a, size_a});
                issue(ColorBuffer, {kColor, 0});
                issue(DepthBuf, {kDepthNull});  // back to colour only, as ASA does
            }
            if (!rfg_ublock_lag()) issue(DrawDone, {});
            if (rfg_dres()) issue(CopyScan, {kColor, 1});
            issue(Swap, {});
        }
        issue(DrawDone, {});
    }
};

int child() {
    nwii::runtime::ublock::set_test_platform(true);  // nxublock step 1: the fake binds ranges
    // nxrecalloc: NWIIU_RFG_REC_ARENA=1|check forces the REC payload arenas on (no host threads here, so the
    // runtime word would be refused); recordings then take their payloads from core 0's arena.
    if (const char* a = std::getenv("NWIIU_RFG_REC_ARENA"))
        nwii::runtime::recarena::activate(std::string(a) == "check" ? 2 : 1);
    if (rfg_dres())
        nwii::runtime::dynres::busy_source().store(+[] {
            static std::atomic<uint64_t> ns{0};
            return ns.fetch_add(40000000) + 40000000;
        });
    Scenario s;
    std::unique_ptr<WiiURenderer> renderer = std::make_unique<WiiURenderer>(s.image, *s.runtime);
    std::atomic<bool> done{false};
    std::thread guest([&] {
        s.guest(320);
        done = true;
    });
    const uint64_t news0 = t_news;  // this thread executes the draws (main_service)
    while (!done.load()) s.runtime->gx2().main_service(2000);
    guest.join();
    for (int i = 0; i < 50; ++i) s.runtime->gx2().main_service(1000);
    const uint64_t render_news = t_news - news0;
    const auto& log = fakegpu::log();
    std::printf("ALLOC render_news=%llu per_draw=%.2f\n", static_cast<unsigned long long>(render_news),
                log.draws.empty() ? 0.0 : double(render_news) / double(log.draws.size()));
    // Each scheduled edit must be visible in the draws (else a stale packet result could not change the digest):
    // the frame before and the frame after an edit differ. 3 draws per frame (lists A, B, A).
    const size_t per = rfg_dtex() ? 4 : 3;  // nxdeltatex scenario: A, A, B, A
    const auto frame = [&](size_t f) {
        uint64_t fh = 1469598103934665603ull;
        for (size_t i = per * f; i < per * f + per && i < log.draws.size(); ++i) {
            auto d = log.draws[i];
            // lag + bound ranges: unreferenced block bytes change every frame by design, so the bound bytes are
            // left out of the edit check (the frame-200 block edit is then only checked by verify, below)
            if (rfg_ublock_lag()) d.ublock = 0;
            fh = fakegpu::fnv(&d, sizeof d, fh);
        }
        return fh;
    };
    bool edits = log.draws.size() == per * 320;
    std::vector<size_t> edit_frames{40, 80, 120, 160};
    if (rfg_ublock() && !(rfg_ublock_lag() && log.ub_binds != 0)) edit_frames.push_back(200);
    if (rfg_dtex()) edit_frames.push_back(100);  // nxdeltatex: the sampler edit
    if (rfg_idxedit()) edit_frames.push_back(220);  // nxscanmemo: the index rewrite
    for (const size_t at : edit_frames) {
        const bool ok = frame(at - 1) != frame(at) && frame(at + 1) == frame(at);
        if (!ok) std::printf("edit at frame %zu: before=%016llx at=%016llx after=%016llx\n", at,
                             static_cast<unsigned long long>(frame(at - 1)), static_cast<unsigned long long>(frame(at)),
                             static_cast<unsigned long long>(frame(at + 1)));
        edits = edits && ok;
    }
    edits = edits && frame(10) == frame(11);  // and nothing else changes between frames
    std::printf("EDITS %s\n", edits ? "visible" : "NOT-VISIBLE");
    uint64_t h = 1469598103934665603ull;
    for (const auto& d : log.draws) h = fakegpu::fnv(&d, sizeof d, h);
    if (rfg_dres()) {  // nxscalectl: draw content with pipelines numbered by first use (object serials move with
        std::vector<uint64_t> seen;  // the re-created targets)
        uint64_t h = 0;
        for (const auto& d : log.draws) {
            size_t p = 0;
            while (p < seen.size() && seen[p] != d.pipeline) ++p;
            if (p == seen.size()) seen.push_back(d.pipeline);
            for (const uint64_t v : {uint64_t{p}, d.vertex_hash, d.index_hash, d.samplers, d.uniforms, uint64_t{d.indices},
                                     uint64_t{d.instances}, d.ublock})
                h = h * 1099511628211ull ^ v;
        }
        std::printf("CONTENT %016llx\n", static_cast<unsigned long long>(h));
    }
    {  // macdirect: draw content with pipelines numbered by first use. Resident index buffers are extra device
        // objects, so object serials (the pipeline's) move with NWIIU_MTL_DD_IDX while every draw reads the same.
        std::vector<uint64_t> seen;
        uint64_t c = 0;
        for (const auto& d : log.draws) {
            size_t p = 0;
            while (p < seen.size() && seen[p] != d.pipeline) ++p;
            if (p == seen.size()) seen.push_back(d.pipeline);
            for (const uint64_t v : {uint64_t{p}, d.vertex_hash, d.index_hash, d.samplers, d.uniforms, uint64_t{d.indices},
                                     uint64_t{d.instances}, d.ublock})
                c = c * 1099511628211ull ^ v;
        }
        std::printf("CANON %016llx\n", static_cast<unsigned long long>(c));
    }
    std::printf("RESULT draws=%zu digest=%016llx pipelines=%llu passes=%llu submits=%llu\n", log.draws.size(),
                static_cast<unsigned long long>(h), static_cast<unsigned long long>(log.pipelines_created),
                static_cast<unsigned long long>(log.render_passes), static_cast<unsigned long long>(log.submits));
    std::printf("AF requests=%llu\n", static_cast<unsigned long long>(g_af_requests.load()));
    uint64_t arena_allocs = 0;
    for (size_t c = 0; c < nwii::runtime::recarena::kCores; ++c)
        arena_allocs += nwii::runtime::recarena::arena(c).stats.allocs.load();
    std::printf("ARENA allocs=%llu\n", static_cast<unsigned long long>(arena_allocs));
    std::printf("WIDTHS");
    for (const uint32_t w : log.pass_widths) std::printf(" %u", w);
    std::printf(" blits=%llu\n", static_cast<unsigned long long>(log.blits));
        std::printf("UBLOCK binds=%llu null=%llu\n", static_cast<unsigned long long>(log.ub_binds),
                static_cast<unsigned long long>(log.ub_null));
    std::fflush(stdout);
    renderer.reset();
    return 0;
}

std::string slurp(const std::string& path) {
    std::ifstream in(path);
    return {std::istreambuf_iterator<char>(in), {}};
}

struct Run {
    size_t draws{};
    std::string digest, err;
    uint64_t arena_allocs{};
    double news_per_draw{};
    bool visible{};
    uint64_t null_binds{};  // nxreview1225
    std::string widths, content;
    uint64_t af_requests{};
    std::string canon;  // macdirect: pipelines numbered by first use
};
// nxdrawalloc: extra words of one child run (name, value or null = unset); cleared again after the run.
using Words = std::vector<std::pair<const char*, const char*>>;
Run run_mode(const std::string& self, const std::string& dir, const char* mode, const char* arena = nullptr,
             const Words& words = {}, const std::string& word_tag = {}, bool expect_visible = true) {
    if (mode) ::setenv("NWIIU_NX_DRAW_PACKET", mode, 1);
    else ::unsetenv("NWIIU_NX_DRAW_PACKET");
    if (arena) ::setenv("NWIIU_RFG_REC_ARENA", arena, 1);
    else ::unsetenv("NWIIU_RFG_REC_ARENA");
    std::vector<std::pair<std::string, std::string>> saved;
    for (const auto& [k, v] : words) {
        const char* old = std::getenv(k);
        saved.emplace_back(k, old ? std::string(1, '=') + old : std::string());
        if (v) ::setenv(k, v, 1);
        else ::unsetenv(k);
    }
    struct Restore {
        std::vector<std::pair<std::string, std::string>>& s;
        ~Restore() {
            for (const auto& [k, v] : s) {
                if (v.empty()) ::unsetenv(k.c_str());
                else ::setenv(k.c_str(), v.c_str() + 1, 1);
            }
        }
    } restore{saved};
    const std::string tag = std::string(mode ? mode : "off") + (arena ? std::string("_arena") + arena : "") +
                            (word_tag.empty() ? std::string() : "_" + word_tag);
    // per process: ctest runs this test and its acensus twin at once in the same TMPDIR
    const std::string base = dir + "/rfg_" + std::to_string(::getpid()) + "_" + tag;
    const std::string out = base + ".out", err = base + ".err";
    const std::string cmd = "'" + self + "' child > '" + out + "' 2> '" + err + "'";
    const int rc = std::system(cmd.c_str());
    Run r;
    r.err = slurp(err);
    const std::string o = slurp(out);
    ::unlink(out.c_str());  // per-pid names: do not leave them behind
    ::unlink(err.c_str());
    std::smatch m;
    if (rc != 0 || !std::regex_search(o, m, std::regex("RESULT draws=(\\d+) digest=([0-9a-f]+)"))) {
        std::fprintf(stderr, "child mode=%s rc=%d\n--- stdout\n%s\n--- stderr (tail)\n%s\n", tag.c_str(), rc,
                     o.c_str(), r.err.size() > 4000 ? r.err.substr(r.err.size() - 4000).c_str() : r.err.c_str());
        test::require(false, "child run completes");
    }
    r.visible = o.find("EDITS visible") != std::string::npos;
    if (expect_visible) test::require(r.visible, "every scheduled edit changes the draws it should");
    if (std::smatch a; std::regex_search(o, a, std::regex("WIDTHS[^\n]*"))) r.widths = a[0].str() + " ";
    if (std::smatch a; std::regex_search(o, a, std::regex("CONTENT [0-9a-f]+"))) r.content = a[0].str();
    if (std::smatch a; std::regex_search(o, a, std::regex("CANON ([0-9a-f]+)"))) r.canon = a[1];
    r.draws = std::stoull(m[1]);
    r.digest = m[2];
    if (std::smatch a; std::regex_search(o, a, std::regex("ARENA allocs=(\\d+)"))) r.arena_allocs = std::stoull(a[1]);
    if (std::smatch a; std::regex_search(o, a, std::regex("UBLOCK binds=\\d+ null=(\\d+)"))) r.null_binds = std::stoull(a[1]);
    if (std::smatch a; std::regex_search(o, a, std::regex("AF requests=(\\d+)"))) r.af_requests = std::stoull(a[1]);
    if (std::smatch a; std::regex_search(o, a, std::regex("ALLOC render_news=\\d+ per_draw=([0-9.]+)")))
        r.news_per_draw = std::stod(a[1]);
    std::printf("mode=%s draws=%zu digest=%s arena_allocs=%llu render_new/draw=%.2f\n", tag.c_str(), r.draws,
                r.digest.c_str(), static_cast<unsigned long long>(r.arena_allocs), r.news_per_draw);
    return r;
}
// Last `pkt:` line: per slot hit/f and bad.
void check_pkt(const Run& r, bool verify) {
    const auto at = r.err.rfind("pkt: swap=");
    test::require(at != std::string::npos, "the pkt: line is printed");
    const std::string line = r.err.substr(at, r.err.find('\n', at) - at);
    std::printf("%s\n", line.c_str());
    for (const char* slot : {"shader", "tex", "geom", "pipe"}) {
        std::smatch m;
        const std::string pat = std::string(slot) + " look/f=[0-9.]+ hit/f=([0-9.]+) .*? bad=(\\d+)";
        test::require(std::regex_search(line, m, std::regex(pat)), std::string("slot section: ") + slot);
        test::require(std::stod(m[1]) > 0.0, std::string("slot hits: ") + slot);
        test::require(m[2] == "0", std::string("slot bad=0: ") + slot);
    }
    test::require(r.err.find("pkt-mismatch") == std::string::npos, "no pkt-mismatch line");
    (void)verify;
}

// nxresolves2 NWIIU_NX_RESOLVE_S2=<uni,desc>|verify|profile (with NWIIU_NX_RESOLVE_AHEAD=1): stage-2 parts on the
// resolve helper. Same draws as the parts off (helper on) and as the helper off, in every configuration and schedule;
// verify compares every prepared part (s2bad=0); negative controls (corrupted image word / descriptor span) change
// the draws and verify reports them while drawing its own result; refusals.
std::string s2_resolve_line(const Run& r) {
    const auto at = r.err.rfind("resolve: swap=");
    test::require(at != std::string::npos, "the resolve: line is printed");
    return r.err.substr(at, r.err.find('\n', at) - at);
}
double s2_num(const std::string& line, const std::string& name) {
    const auto at = line.find(" " + name + "=");
    test::require(at != std::string::npos, "resolve field " + name + " in: " + line);
    return std::stod(line.substr(at + name.size() + 2));
}
void s2_tests(const std::string& self, const std::string& dir) {
    const Words uni{{"NWIIU_UNIFORM_DIRECT", "1"}, {"NWIIU_NX_UNIFORM_INPLACE", "1"}, {"NWIIU_NX_ZFILL_SKIP", "1"}};
    const auto plus = [](Words a, const Words& b) {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    };
    struct Cfg {
        const char* tag;
        const char* pkt;
        Words extra;
        bool uni_used;   // the uni part must apply to some draws (UNIFORM_DIRECT=1, captured or no uploads)
        bool spans_hit;  // the desc memo must answer some lookups (descriptors captured)
    };
    const Words best{{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"}};
    const Words snap2{{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"}};
    const std::vector<Cfg> cfgs = {
        {"plain", nullptr, uni, true, false},
        {"best", "1", plus(uni, best), true, false},
        {"snap2", "1", plus(plus(uni, best), snap2), true, true},
        {"ublock", "1", plus(plus(uni, snap2), {{"NWIIU_RFG_UBLOCK", "1"}}), true, true},
        {"ublock_bind", "1", plus(plus(uni, snap2), {{"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_NX_UBLOCK_BIND", "1"}}), true,
         true},
        {"dtex", "1", plus(plus(uni, snap2), {{"NWIIU_RFG_DTEX", "1"}, {"NWIIU_SAMPLER_STATE", "1"}, {"NWIIU_RT_MIP", "1"},
                                              {"NWIIU_NX_DRAW_DELTA_TEX", "1"}}), true, true},
        {"churn", "1", plus(plus(uni, best), {{"NWIIU_RFG_CHURN", "1"}, {"NWIIU_NX_DRAW_PACKET_N", "16"}}), true, false},
        {"noinplace", "1", plus(snap2, {{"NWIIU_UNIFORM_DIRECT", "1"}}), true, true},
        {"legacy_uni", "1", snap2, false, true},  // UNIFORM_DIRECT off: the uni part stays off, desc still on
    };
    for (const auto& c : cfgs) {
        const Run off = run_mode(self, dir, c.pkt, nullptr, c.extra, std::string("s2_off_") + c.tag);
        const Run ra = run_mode(self, dir, c.pkt, nullptr, plus(c.extra, {{"NWIIU_NX_RESOLVE_AHEAD", "1"}}),
                                std::string("s2_ra_") + c.tag);
        test::require(ra.digest == off.digest && ra.draws == off.draws, std::string("s2 ") + c.tag + ": helper = off");
        struct Arm {
            const char* s2;
            const char* sched;
        };
        const std::vector<Arm> arms = {{"all", "normal"},   {"all", "first"},     {"all", "slow"},  {"all", "never"},
                                       {"verify", "first"}, {"verify", "slow"},   {"uni", "first"}, {"desc", "first"},
                                       {"profile", "first"}, {"all,profile", "normal"}};
        for (const auto& a : arms) {
            Words w = plus(c.extra, {{"NWIIU_NX_RESOLVE_AHEAD", "1"}, {"NWIIU_NX_RESOLVE_S2", a.s2}});
            if (std::string(a.sched) != "normal") w.push_back({"NWIIU_NX_RESOLVE_TEST", a.sched});
            const std::string tag = std::string("s2_") + c.tag + "_" + a.s2 + "_" + a.sched;
            const Run r = run_mode(self, dir, c.pkt, nullptr, w, tag);
            test::require(r.draws == off.draws && r.digest == off.digest, tag + ": same draws as off");
            if (!c.uni_used && std::string(a.s2) == "uni") {  // UNIFORM_DIRECT off: the only part is dropped
                test::require(r.err.find("leaves no part, word off") != std::string::npos, tag + ": word off");
                continue;
            }
            test::require(r.err.find("nxs2: NWIIU_NX_RESOLVE_S2=") != std::string::npos &&
                              r.err.find("refused") == std::string::npos,
                          tag + ": boot line, not refused");
            const std::string line = s2_resolve_line(r);
            test::require(s2_num(line, "s2bad") == 0 && r.err.find("nxs2-bad") == std::string::npos &&
                              s2_num(line, "bad") == 0,
                          tag + ": s2bad=0: " + line);
            const std::string s2v = a.s2;
            const bool first = std::string(a.sched) == "first";
            const bool has_uni = s2v == "all" || s2v == "uni" || s2v == "verify" || s2v == "all,profile";
            const bool has_desc = s2v == "all" || s2v == "desc" || s2v == "verify" || s2v == "all,profile";
            if (first && has_uni && s2v != "verify")
                test::require((s2_num(line, "s2_uni_used/f") > 0) == c.uni_used, tag + ": uni used: " + line);
            if (first && has_desc && s2v != "verify") {
                test::require(s2_num(line, "s2_desc_used/f") > 0, tag + ": desc memo installed: " + line);
                if (c.spans_hit) test::require(s2_num(line, "span_hit/f") > 0, tag + ": desc memo answers: " + line);
            }
            if (first && s2v == "verify") test::require(s2_num(line, "s2_verified/f") > 0, tag + ": verify compared");
            if (s2v.find("profile") != std::string::npos)
                test::require(line.find("s2_tex_ms/f=") != std::string::npos, tag + ": profile split printed");
            if (std::string(a.sched) == "never")
                test::require(s2_num(line, "s2h_uni/f") == 0 && s2_num(line, "s2_uni_used/f") == 0,
                              tag + ": no helper, no parts");
            if (first && s2v == "all") std::printf("%s %s\n", tag.c_str(), line.c_str());
        }
        // ublock at SNAP 0: the block is not captured, so the helper leaves those images to stage 2
    }
    {
        const Words w0 = plus(uni, {{"NWIIU_RFG_UBLOCK", "1"}});
        const Run off = run_mode(self, dir, "1", nullptr, w0, "s2_ub0_off");
        const Run r = run_mode(self, dir, "1", nullptr,
                               plus(w0, {{"NWIIU_NX_RESOLVE_AHEAD", "1"}, {"NWIIU_NX_RESOLVE_S2", "all"},
                                         {"NWIIU_NX_RESOLVE_TEST", "first"}}),
                               "s2_ub0_all");
        const std::string line = s2_resolve_line(r);
        test::require(r.digest == off.digest, "s2 ublock SNAP 0: same draws");
        test::require(s2_num(line, "s2h_uni_no/f") > 0, "s2 ublock SNAP 0: uncaptured blocks refused: " + line);
    }
    // nxresolve1 fix: NWIIU_CUBE=1 + NWIIU_TEX_ARRAY=1 (the Yoshi config) took no cube mask by value, so every draw
    // was a barrier (helper/f=0). Now 2D-only draws are resolved ahead; same draws as the helper off; the nocube
    // control shows the old behaviour.
    {
        const Words ta{{"NWIIU_CUBE", "1"}, {"NWIIU_TEX_ARRAY", "1"}, {"NWIIU_NX_MALLOC", "1"}};
        for (const char* snap : {"0", "2"}) {
            Words base = plus(plus(ta, uni), {{"NWIIU_RENDER_THREAD_SNAP", snap}});
            const Run off = run_mode(self, dir, "1", nullptr, base, std::string("ta_off_s") + snap);
            for (const char* sched : {"normal", "first", "slow"})
                for (const char* s2 : {"", "all", "verify"}) {
                    Words w = plus(base, {{"NWIIU_NX_RESOLVE_AHEAD", "1"}});
                    if (s2[0]) w.push_back({"NWIIU_NX_RESOLVE_S2", s2});
                    if (std::string(sched) != "normal") w.push_back({"NWIIU_NX_RESOLVE_TEST", sched});
                    const std::string tag = std::string("ta_s") + snap + "_" + sched + "_" + (s2[0] ? s2 : "ra");
                    const Run r = run_mode(self, dir, "1", nullptr, w, tag);
                    test::require(r.digest == off.digest && r.draws == off.draws, tag + ": same draws as off");
                    const std::string line = s2_resolve_line(r);
                    test::require(s2_num(line, "bad") == 0 && r.err.find("nxs2-bad") == std::string::npos,
                                  tag + ": bad=0");
                    if (std::string(sched) == "first")
                        test::require(s2_num(line, "helper/f") > 0, tag + ": helper resolves draws: " + line);
                }
            const Run v = run_mode(self, dir, "1", nullptr, plus(base, {{"NWIIU_NX_RESOLVE_AHEAD", "verify"},
                                                                         {"NWIIU_NX_RESOLVE_TEST", "first"}}),
                                   std::string("ta_verify_s") + snap);
            test::require(v.digest == off.digest && s2_num(s2_resolve_line(v), "bad") == 0 &&
                              s2_num(s2_resolve_line(v), "verified/f") > 0,
                          "TEX_ARRAY + RESOLVE_AHEAD=verify: bad=0");
            const Run n = run_mode(self, dir, "1", nullptr, plus(base, {{"NWIIU_NX_RESOLVE_AHEAD", "1"},
                                                                         {"NWIIU_NX_RESOLVE_TEST", "nocube"}}),
                                   std::string("ta_nocube_s") + snap);
            test::require(n.digest == off.digest && s2_num(s2_resolve_line(n), "helper/f") == 0,
                          "control nocube: the old behaviour, every draw a barrier");
        }
    }
    // SO_BATCH=1 + pending records: same draws as the helper with the parts off
    {
        const Words so{{"NWIIU_SO_BATCH", "1"}, {"NWIIU_RFG_SOJOB", "1"}, {"NWIIU_NX_MALLOC", "1"},
                       {"NWIIU_RENDER_THREAD_SNAP", "0"}, {"NWIIU_UNIFORM_DIRECT", "1"}, {"NWIIU_NX_UNIFORM_INPLACE", "1"}};
        const Run ref = run_mode(self, dir, "1", nullptr, plus(so, {{"NWIIU_NX_RESOLVE_AHEAD", "1"}}), "s2_so_ref", false);
        for (const char* sched : {"normal", "first", "slow"})
            for (const char* s2 : {"all", "verify", "so,desc,uni|verify"}) {
                Words w = plus(so, {{"NWIIU_NX_RESOLVE_AHEAD", "1"}, {"NWIIU_NX_RESOLVE_S2", s2}});
                if (std::string(sched) != "normal") w.push_back({"NWIIU_NX_RESOLVE_TEST", sched});
                const std::string tag = std::string("s2_so_") + sched + "_" + s2;
                const Run r = run_mode(self, dir, "1", nullptr, w, tag, false);
                test::require(r.digest == ref.digest && r.draws == ref.draws, tag + ": same draws (SO_BATCH=1)");
                test::require(s2_num(s2_resolve_line(r), "s2bad") == 0 && r.err.find("nxs2-bad") == std::string::npos,
                              tag + ": s2bad=0");
                if (std::string(s2).find("so,") == 0)
                    test::require(r.err.find("nxs2: part so not built") != std::string::npos, tag + ": so reported");
            }
    }
    // negative controls
    {
        const Words w = plus(plus(uni, snap2), {{"NWIIU_NX_RESOLVE_AHEAD", "1"}});
        const Run ref = run_mode(self, dir, "1", nullptr, w, "s2_neg_ref");
        const Run u1 = run_mode(self, dir, "1", nullptr,
                                plus(w, {{"NWIIU_NX_RESOLVE_S2", "uni"}, {"NWIIU_NX_RESOLVE_TEST", "s2uni"}}),
                                "s2_neg_uni", false);
        test::require(u1.err.find("nxs2: TEST FAULT s2uni") != std::string::npos, "NEG s2uni: fault armed");
        test::require(u1.digest != ref.digest, "NEG s2uni: a corrupted helper image changes the draws");
        const Run uv = run_mode(self, dir, "1", nullptr,
                                plus(w, {{"NWIIU_NX_RESOLVE_S2", "uni|verify"}, {"NWIIU_NX_RESOLVE_TEST", "s2uni"}}),
                                "s2_neg_uni_verify");
        test::require(uv.err.find("what=uni-vs") != std::string::npos && s2_num(s2_resolve_line(uv), "s2bad") > 0,
                      "NEG s2uni: verify reports s2bad>0");
        test::require(uv.digest == ref.digest, "NEG s2uni: verify draws its own images");
        const Run d1 = run_mode(self, dir, "1", nullptr,
                                plus(w, {{"NWIIU_NX_RESOLVE_S2", "desc"}, {"NWIIU_NX_RESOLVE_TEST", "s2desc"}}),
                                "s2_neg_desc", false);
        test::require(d1.digest != ref.digest, "NEG s2desc: a wrong descriptor span changes the draws");
        const Run dv = run_mode(self, dir, "1", nullptr,
                                plus(w, {{"NWIIU_NX_RESOLVE_S2", "desc|verify"}, {"NWIIU_NX_RESOLVE_TEST", "s2desc"}}),
                                "s2_neg_desc_verify");
        test::require(dv.err.find("what=desc") != std::string::npos && s2_num(s2_resolve_line(dv), "s2bad") > 0,
                      "NEG s2desc: verify reports s2bad>0");
        test::require(dv.digest == ref.digest, "NEG s2desc: verify draws today's spans");
    }
    // refusals / reports
    {
        const Run off = run_mode(self, dir, "1", nullptr, uni, "s2_refuse_off");
        const Run n = run_mode(self, dir, "1", nullptr, plus(uni, {{"NWIIU_NX_RESOLVE_S2", "all"}}), "s2_refuse_noahead");
        test::require(n.err.find("nxs2: NWIIU_NX_RESOLVE_S2=all refused (needs NWIIU_NX_RESOLVE_AHEAD") !=
                          std::string::npos && n.digest == off.digest,
                      "S2 without the helper: refused, same draws");
        const Run p = run_mode(self, dir, "verify", nullptr,
                               plus(uni, {{"NWIIU_NX_RESOLVE_AHEAD", "1"}, {"NWIIU_NX_RESOLVE_S2", "all"}}),
                               "s2_refuse_pktverify");
        test::require(p.err.find("nxs2: NWIIU_NX_RESOLVE_S2=all refused (needs the resolve helper)") != std::string::npos,
                      "S2 with a refused helper: refused");
        const Run l = run_mode(self, dir, "1", nullptr,
                               {{"NWIIU_NX_RESOLVE_AHEAD", "1"}, {"NWIIU_NX_RESOLVE_S2", "uni"}}, "s2_uni_nodirect");
        test::require(l.err.find("nxs2: part uni off (needs NWIIU_UNIFORM_DIRECT=1)") != std::string::npos,
                      "uni without UNIFORM_DIRECT: reported off");
        test::require(off.err.find("nxs2") == std::string::npos, "word off: no nxs2 line");
    }
    std::printf("s2: ok\n");
}
}  // namespace

int main(int argc, char** argv) {
    ::setenv("SDL_VIDEODRIVER", "dummy", 1);
    ::setenv("SDL_AUDIODRIVER", "dummy", 1);
    ::setenv("NWIIU_RENDER_DRIVER", "software", 1);
    if (argc > 1 && std::string(argv[1]) == "child") return child();
    // the stack the packet slots need (bob15-like), the rest default
    for (const auto& [k, v] : std::initializer_list<std::pair<const char*, const char*>>{
             {"NWIIU_RENDER_THREAD", "1"}, {"NWIIU_NX_DL_MEMO", "1"}, {"NWIIU_SHADER_MEMO", "1"},
             {"NWIIU_NX_GEN", "1"}, {"NWIIU_NX_GEN_KINDS", "all,shader"}, {"NWIIU_NX_SHADER_BULK", "1"},
             {"NWIIU_VTX_RANGE", "1"}, {"NWIIU_VTX_CACHE", "1"}, {"NWIIU_VTX_CACHE_FAST", "1"},
             {"NWIIU_PREP_DRAW", "1"}, {"NWIIU_RASTER_STATE", "1"}, {"NWIIU_GPU_BATCH", "2"}, {"NWIIU_BATCH_FLUSH", "8"},
             {"NWIIU_SHADER_PREWARM", "0"}, {"NWIIU_GMEM_FAST", "1"}, {"NWIIU_PAD_THREAD", "0"}})
        ::setenv(k, v, 1);
    const char* tmp = std::getenv("TMPDIR");
    const std::string dir = tmp ? tmp : "/tmp";
    if (argc > 1 && std::string(argv[1]) == "badcb") {  // asa-popup-1231 (ctest renderer_fake_gpu_badcb_test)
        // USER 12-31 ASA crash: an SDL colour target that cannot be created threw out of the GX2 event and
        // std::terminate'd. Now: the event is skipped with a RENDER-SKIP line naming the surface and SDL's reason,
        // and the run goes on with exactly the draws of a run without the bad buffers. Sync render and the render
        // thread both.
        for (const char* thread : {"1", "0"}) {
            const std::string t = std::string("badcb_rt") + thread;
            // asa-mac-popup2: immediate submission (NWIIU_GPU_BATCH=0) so the fake counts every draw: under the
            // batched stream the child's RESULT counts flushed batches only, and the null buffers' extra passes
            // move the flush points (7 draws were still pending at its end)
            const Run ref = run_mode(argv[0], dir, nullptr, nullptr,
                                     {{"NWIIU_RENDER_THREAD", thread}, {"NWIIU_GPU_BATCH", "0"}}, t + "_ref");
            // (expect_visible false: the null buffers' 3 extra draws move the child's per-frame edit check)
            const Run bad = run_mode(argv[0], dir, nullptr, nullptr,
                                     {{"NWIIU_RENDER_THREAD", thread}, {"NWIIU_GPU_BATCH", "0"}, {"NWIIU_RFG_BADCB", "1"}},
                                     t, false);
            // the batched stream (the profiles' default) as well: no skip, no garbage target, the depth size
            const Run bat = run_mode(argv[0], dir, nullptr, nullptr,
                                     {{"NWIIU_RENDER_THREAD", thread}, {"NWIIU_RFG_BADCB", "1"}}, t + "_batched", false);
            test::require(bat.err.find("color target 64x64") == std::string::npos &&
                              bat.err.find("RT-FORMAT unknown") == std::string::npos &&
                              (" " + bat.widths + " ").find(" 48 ") != std::string::npos,
                          t + ": batched stream: no target from the null buffer, its draws at the depth size");
            test::require(ref.err.find("RENDER-SKIP") == std::string::npos, t + ": no skip without the bad buffers");
            // asa-mac-popup2 (gx2_null_color.h): the 0x64 buffer and the image-0 buffer are null colour buffers now:
            // their 3 draws run (depth only, no colour target), only the 20000x16 one is skipped
            test::require(bad.draws == ref.draws + 3 && ref.draws > 0,
                          t + ": the null colour buffers' 3 draws run, the oversized one's is skipped");
            test::require(bad.err.find("NULL-CB n=1 desc=10001800 image=10028000 0x64 fmt=1A") != std::string::npos &&
                              bad.err.find("desc=10001A00 image=00000000 64x64 fmt=3F800000") != std::string::npos &&
                              bad.err.find("desc=10001A00 image=00000000 0x0 fmt=3EB7FFA1") != std::string::npos,
                          t + ": every null colour buffer is named once it is first read");
            test::require(bad.err.find("SDL GX2 color target 0x") == std::string::npos &&
                              bad.err.find("color target 64x64") == std::string::npos &&
                              bad.err.find("RT-FORMAT unknown") == std::string::npos,
                          t + ": no target is built from a null colour buffer's words");
            {  // review: both null passes (f62 64x64 words, f63 0x0 words) ran depth only at 48x48
                size_t n = 0;
                for (size_t at = 0; (at = bad.err.find("DEPTH-ONLY-PASS swap=6", at)) != std::string::npos; ++at) ++n;
                test::require(n == 2 && bad.err.find("DEPTH-ONLY-PASS swap=63 ") != std::string::npos,
                              t + ": both null-buffer frames ran as depth-only passes");
            }
            test::require((" " + bad.widths + " ").find(" 48 ") != std::string::npos &&
                              (" " + ref.widths + " ").find(" 48 ") == std::string::npos,
                          t + ": the null buffer's draws run at the depth buffer's size (48)");
            test::require(bad.err.find("SDL GX2 color target 20000x16 fmt=1A") != std::string::npos &&
                              bad.err.find("larger than the renderer's textures") != std::string::npos,
                          t + ": the oversized target is named");
            test::require(bad.err.find("Parameter 'texture' is invalid") == std::string::npos,
                          t + ": SDL's reason is not replaced");
        }
        std::printf("badcb: ok\n");
        return 0;
    }
    if (argc > 1 && std::string(argv[1]) == "s2") {  // nxresolves2 (ctest renderer_fake_gpu_s2_test)
        s2_tests(argv[0], dir);
        return 0;
    }
    // nxresolves2 under TSan: the parts on the helper in several schedules (clean, same draws); "tsan_s2race" = the
    // helper reads stage-2 state without the baton, must be reported.
    if (argc > 1 && (std::string(argv[1]) == "tsan_s2" || std::string(argv[1]) == "tsan_s2race")) {
        ::setenv("TSAN_OPTIONS", "halt_on_error=1:exitcode=66", 1);
        const Words base{{"NWIIU_UNIFORM_DIRECT", "1"}, {"NWIIU_NX_UNIFORM_INPLACE", "1"}, {"NWIIU_NX_ZFILL_SKIP", "1"},
                         {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"}, {"NWIIU_NX_MALLOC", "1"},
                         {"NWIIU_NX_RENDER_ARENA", "1"}, {"NWIIU_NX_RESOLVE_AHEAD", "1"}};
        if (std::string(argv[1]) == "tsan_s2race") {
            Words w = base;
            w.push_back({"NWIIU_NX_RESOLVE_S2", "all"});
            w.push_back({"NWIIU_NX_RESOLVE_TEST", "s2race"});
            std::string env;
            for (const auto& [k, v] : w) env += std::string(k) + "=" + v + " ";
            const std::string cmd = env + "NWIIU_NX_DRAW_PACKET=1 '" + argv[0] + "' child > '" + dir +
                                    "/rfg_s2race.out' 2> '" + dir + "/rfg_s2race.err'";
            const int rc = std::system(cmd.c_str());
            const std::string err = slurp(dir + "/rfg_s2race.err");
            test::require(rc != 0 && err.find("ThreadSanitizer: data race") != std::string::npos,
                          "NEG s2race: TSan reports the helper reading stage-2 state without the baton");
            std::printf("tsan_s2race: control caught\n");
            return 0;
        }
        const Run ref = run_mode(argv[0], dir, "1", nullptr, base, "tsan_s2_ref");
        for (const char* s2 : {"all", "verify"})
            for (const char* sched : {"normal", "slow", "first"}) {
                Words w = base;
                w.push_back({"NWIIU_NX_RESOLVE_S2", s2});
                if (std::string(sched) != "normal") w.push_back({"NWIIU_NX_RESOLVE_TEST", sched});
                const Run r = run_mode(argv[0], dir, "1", nullptr, w, std::string("tsan_s2_") + s2 + "_" + sched);
                test::require(r.digest == ref.digest && r.err.find("ThreadSanitizer") == std::string::npos &&
                                  r.err.find("nxs2-bad") == std::string::npos,
                              std::string("TSan clean, same draws, s2bad=0: ") + s2 + " " + sched);
            }
        {  // DTEX + uniform block scenario, all parts
            Words w = base;
            for (const auto& kv : std::initializer_list<std::pair<const char*, const char*>>{
                     {"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_NX_DRAW_DELTA_TEX", "1"}, {"NWIIU_SAMPLER_STATE", "1"}})
                w.push_back(kv);
            const Run r0 = run_mode(argv[0], dir, "1", nullptr, w, "tsan_s2_ub_ref");
            w.push_back({"NWIIU_NX_RESOLVE_S2", "all"});
            const Run r = run_mode(argv[0], dir, "1", nullptr, w, "tsan_s2_ub_all");
            test::require(r.digest == r0.digest && r.err.find("ThreadSanitizer") == std::string::npos,
                          "TSan clean, same draws: ublock + dtex, all parts");
        }
        std::printf("tsan_s2: ok\n");
        return 0;
    }
    // nxresolve1 under TSan (NWIIU_TSAN build): "tsan_resolve" = the helper in several schedules, every child must
    // finish without a report (TSAN_OPTIONS halt_on_error=1 makes a report a failed child); "tsan_race" = the
    // negative control, stage 2 reading S1 state without the baton, must be reported.
    if (argc > 1 && (std::string(argv[1]) == "tsan_resolve" || std::string(argv[1]) == "tsan_race")) {
        ::setenv("TSAN_OPTIONS", "halt_on_error=1:exitcode=66", 1);
        const Run ref = run_mode(argv[0], dir, "1");
        if (std::string(argv[1]) == "tsan_race") {
            const Words w{{"NWIIU_NX_RESOLVE_AHEAD", "1"}, {"NWIIU_NX_RESOLVE_TEST", "race"},
                          {"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"}};
            const std::string cmd = std::string("NWIIU_NX_DRAW_PACKET=1 NWIIU_NX_RESOLVE_AHEAD=1 NWIIU_NX_RESOLVE_TEST=race '") +
                                    argv[0] + "' child > '" + dir + "/rfg_race.out' 2> '" + dir + "/rfg_race.err'";
            (void)w;
            const int rc = std::system(cmd.c_str());
            const std::string err = slurp(dir + "/rfg_race.err");
            test::require(rc != 0 && err.find("ThreadSanitizer: data race") != std::string::npos,
                          "NEG race: TSan reports stage 2 reading S1 state without the baton");
            std::printf("tsan_race: control caught\n");
            return 0;
        }
        const Words best{{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"}, {"NWIIU_NX_RESOLVE_AHEAD", "1"}};
        Words slow = best, first = best, ver = best, churn = best;
        slow.push_back({"NWIIU_NX_RESOLVE_TEST", "slow"});
        first.push_back({"NWIIU_NX_RESOLVE_TEST", "first"});
        ver[2].second = "verify";
        churn.push_back({"NWIIU_RFG_CHURN", "1"});
        churn.push_back({"NWIIU_NX_DRAW_PACKET_N", "16"});
        for (const auto& [w, t] : {std::pair{best, "best"}, {slow, "slow"}, {first, "first"}, {ver, "verify"},
                                   {churn, "churn"}}) {
            const Run r = run_mode(argv[0], dir, "1", nullptr, w, std::string("tsan_") + t);
            test::require(r.digest == ref.digest && r.err.find("ThreadSanitizer") == std::string::npos,
                          std::string("TSan clean, same draws: ") + t);
        }
        {  // nxrdiet: the hinted maps and the use cache under the helper, every part on
            const Words d{{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"},
                          {"NWIIU_NX_RESOLVE_AHEAD", "1"}, {"NWIIU_NX_RENDER_DIET", "all"}};
            const Run dref = run_mode(argv[0], dir, "1", nullptr, {{"NWIIU_RENDER_THREAD_SNAP", "2"}}, "tsan_diet_ref");
            const Run r = run_mode(argv[0], dir, "1", nullptr, d, "tsan_diet");
            test::require(r.digest == dref.digest && r.err.find("ThreadSanitizer") == std::string::npos &&
                              r.err.find("nxrdiet:") != std::string::npos,
                          "TSan clean, same draws: RENDER_DIET=all");
        }
        {  // SO_BATCH=1 with pending records (read / idle flushes under the baton)
            const Words so_ref{{"NWIIU_SO_BATCH", "1"}, {"NWIIU_RFG_SOJOB", "1"}, {"NWIIU_NX_MALLOC", "1"}};
            const Run sref = run_mode(argv[0], dir, "1", nullptr, so_ref, "tsan_so_ref", false);
            for (const char* sched : {"normal", "slow", "first"}) {
                Words w = so_ref;
                w.push_back({"NWIIU_NX_RESOLVE_AHEAD", "verify"});
                if (std::string(sched) != "normal") w.push_back({"NWIIU_NX_RESOLVE_TEST", sched});
                const Run r = run_mode(argv[0], dir, "1", nullptr, w, std::string("tsan_so_") + sched, false);
                test::require(r.digest == sref.digest && r.err.find("ThreadSanitizer") == std::string::npos &&
                                  r.err.find("nxresolve-bad") == std::string::npos,
                              std::string("TSan clean, SO_BATCH=1, same draws, bad=0: ") + sched);
            }
        }
        std::printf("tsan_resolve: ok\n");
        return 0;
    }
    // nxdelta1 under TSan: the guest encoder and the render shadow on their two threads, word 1 / verify, with
    // packets, arena and the split-word stack the fake device runs (SNAP 2 + SNAP_TARGETS)
    if (argc > 1 && std::string(argv[1]) == "tsan_dstate") {
        ::setenv("TSAN_OPTIONS", "halt_on_error=1:exitcode=66", 1);
        const Run ref = run_mode(argv[0], dir, "1");
        for (const char* mode : {"1", "verify"}) {
            const Words w{{"NWIIU_NX_DRAW_DELTA_STATE", mode}, {"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"},
                          {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"}};
            const Run r = run_mode(argv[0], dir, "1", nullptr, w, std::string("tsan_ds_") + mode);
            const Run r0 = run_mode(argv[0], dir, "1", nullptr,
                                    {{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"},
                                     {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"}},
                                    std::string("tsan_ds_off_") + mode);
            test::require(r.digest == r0.digest && r.err.find("ThreadSanitizer") == std::string::npos,
                          std::string("TSan clean, same draws: dstate ") + mode);
        }
        (void)ref;
        std::printf("tsan_dstate: ok\n");
        return 0;
    }
    // nxscanmemo under TSan: the memo and the census are producer-thread state next to the running render thread
    if (argc > 1 && std::string(argv[1]) == "tsan_scanmemo") {
        ::setenv("TSAN_OPTIONS", "halt_on_error=1:exitcode=66", 1);
        const Words base{{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_GEN_MIN", "1"}, {"NWIIU_RFG_IDXEDIT", "1"}};
        Words on = base;
        on.push_back({"NWIIU_NX_SCAN_MEMO", "2"});
        on.push_back({"NWIIU_NX_CAP_CENSUS", "1"});
        const Run r0 = run_mode(argv[0], dir, "1", nullptr, base, "tsan_scanmemo0");
        const Run r = run_mode(argv[0], dir, "1", nullptr, on, "tsan_scanmemo2");
        test::require(r.digest == r0.digest && r.err.find("ThreadSanitizer") == std::string::npos,
                      "TSan clean, same draws: SCAN_MEMO=2 + CAP_CENSUS=1");
        std::printf("tsan_scanmemo: ok\n");
        return 0;
    }
    {   // nxscalectl: auto steps the scene down under GPU load and the scanned buffer goes to 1280x720
        const Words w{{"NWIIU_RFG_DRES", "1"}, {"NWIIU_NX_RENDER_SCALE", "auto"}};
        const Run a = run_mode(argv[0], dir, "1", nullptr, w, "dres", false);
        std::printf("%s\n", a.widths.c_str());
        test::require(a.err.find("dynres: step swap=") != std::string::npos, "stepped");
        test::require(a.err.find("dynres-ui: scan buffer") != std::string::npos && a.err.find("-> native") != std::string::npos,
                      "scan buffer kept native");
        test::require(a.widths.find(" 960 ") != std::string::npos && a.widths.find(" 800 ") != std::string::npos &&
                          a.widths.find(" 1280 ") != std::string::npos,
                      "drawn at 0.75, then 0.625, then native");
        const Words w0{{"NWIIU_RFG_DRES", "1"}, {"NWIIU_NX_RENDER_SCALE", "auto"}, {"NWIIU_NX_UI_NATIVE", "0"}};
        const Run b = run_mode(argv[0], dir, "1", nullptr, w0, "dres_scaled", false);
        test::require(b.widths.find(" 1280 ") == std::string::npos && b.err.find("dynres-ui:") == std::string::npos,
                      "UI_NATIVE=0: never 1280 wide");
        const Run off720 = run_mode(argv[0], dir, "1", nullptr, {{"NWIIU_RFG_DRES", "1"}}, "dres_off", false);
        test::require(off720.widths.find(" 1280 ") != std::string::npos && off720.widths.find(" 960 ") == std::string::npos &&
                          off720.err.find("dynres") == std::string::npos,
                      "word off: guest size, no controller");
        test::require(!a.content.empty() && off720.content == a.content && a.content == b.content,
                      "same draws whatever the scale");
    }
    const Run off = run_mode(argv[0], dir, nullptr);
    const Run fast = run_mode(argv[0], dir, "1");
    const Run verify = run_mode(argv[0], dir, "verify");
    test::require(off.draws > 0, "the fake device received draws");
    test::require(fast.draws == off.draws && fast.digest == off.digest, "DRAW_PACKET=1: same draws as off");
    test::require(verify.draws == off.draws && verify.digest == off.digest, "DRAW_PACKET=verify: same draws as off");
    check_pkt(fast, false);
    check_pkt(verify, true);
    // nxtexkey NWIIU_NX_TEX_BYTEKEY=1|verify (with the depth fix, so the sampled-depth part is live): same draws as
    // the word off, every slot hits, bad=0 / bk_bad=0, boot line printed
    for (const char* fix : {"0", "1"}) {
        const Run ref = run_mode(argv[0], dir, "1", nullptr, {{"NWIIU_DEPTH_SAMPLE_FIX", fix}}, std::string("bk_ref_") + fix);
        for (const char* pk : {"1", "verify"})
            for (const char* bk : {"1", "verify"}) {
                const std::string tag = std::string("bk_") + fix + "_" + pk + "_" + bk;
                const Run r = run_mode(argv[0], dir, pk, nullptr,
                                       {{"NWIIU_DEPTH_SAMPLE_FIX", fix}, {"NWIIU_NX_TEX_BYTEKEY", bk}}, tag);
                test::require(r.draws == ref.draws && r.digest == ref.digest, tag + ": same draws as the word off");
                test::require(r.err.find(std::string("nxtexkey: NWIIU_NX_TEX_BYTEKEY=") + bk) != std::string::npos,
                              tag + ": boot line");
                check_pkt(r, std::string(pk) == "verify");
                const auto at = r.err.rfind("pkt: swap=");
                const std::string line = r.err.substr(at, r.err.find('\n', at) - at);
                test::require(line.find(" bk_bad=0 ") != std::string::npos, tag + ": bk_bad=0");
            }
    }
    // macdirect NWIIU_MTL_DRAW_DIRECT (runtime/mtl_draw_direct.h): the fake device has no Metal encoder, so with the
    // ring on every image is written into the ring and still pushed through SDL (from the ring's bytes): the same
    // draws as the word off; verify compares every ring image with the pushed bytes (bad=0); the index sub-word keeps
    // reused PREP-DRAW index buffers resident (same bound index content). Off macOS the ring stays off (metal=0).
    {
        const auto last_line = [](const Run& r) {
            const auto at = r.err.rfind("mtldd: swap=");
            return at == std::string::npos ? std::string() : r.err.substr(at, r.err.find('\n', at) - at);
        };
        const auto num = [](const std::string& line, const char* key) {
            std::smatch m;
            return std::regex_search(line, m, std::regex(std::string(" ") + key + "=([0-9.]+)")) ? std::stod(m[1]) : -1.0;
        };
        const Words rep{{"NWIIU_MTL_DD_REPORT", "4"}};
        const auto with = [&](std::initializer_list<std::pair<const char*, const char*>> more) {
            Words w = rep;
            w.insert(w.end(), more.begin(), more.end());
            return w;
        };
        const Run on = run_mode(argv[0], dir, "1", nullptr, with({{"NWIIU_MTL_DRAW_DIRECT", "1"}}), "mtldd1");
        const Run ver = run_mode(argv[0], dir, "1", nullptr, with({{"NWIIU_MTL_DRAW_DIRECT", "verify"}}), "mtlddv");
        const Run uni = run_mode(argv[0], dir, nullptr, nullptr, with({{"NWIIU_MTL_DD_UNI", "1"}}), "mtlddu");
        const Run idx = run_mode(argv[0], dir, "1", nullptr, with({{"NWIIU_MTL_DD_IDX", "1"}}), "mtlddi");
        test::require(!off.canon.empty() && fast.canon == off.canon, "canonical draw content: packets = off");
        for (const Run* r : {&on, &ver, &uni, &idx})
            test::require(r->draws == off.draws && r->canon == off.canon, "MTL_DRAW_DIRECT: same draws as off");
        test::require(uni.digest == off.digest, "uniform ring alone: same digest, object serials included");
        const Run ri = run_mode(argv[0], dir, "1", nullptr, {{"NWIIU_RESIDENT_INDEX", "1"}}, "resident_index");
        test::require(idx.digest == ri.digest && on.digest == ri.digest, "DD_IDX = the NWIIU_RESIDENT_INDEX path");
        test::require(off.err.find("mtldd:") == std::string::npos, "word off: no mtldd line");
        test::require(on.err.find("mtldd: umbrella=1 uni=1 idx=1 metal=") != std::string::npos, "boot line (=1)");
        test::require(ver.err.find("mtldd: umbrella=verify uni=verify idx=1 metal=") != std::string::npos, "boot line (verify)");
        test::require(idx.err.find("mtldd: umbrella=0 uni=0 idx=1 metal=0") != std::string::npos, "boot line (idx alone)");
        const bool metal = on.err.find(" idx=1 metal=1") != std::string::npos;
        const std::string lon = last_line(on), lver = last_line(ver), lidx = last_line(idx);
        std::printf("%s\n%s\n%s\n", lon.c_str(), lver.c_str(), lidx.c_str());
        test::require(!lon.empty() && !lver.empty() && !lidx.empty(), "the mtldd: report line is printed");
        test::require(num(lidx, "idx_resident/f") > 0 && num(lon, "idx_resident/f") > 0, "reused records draw resident indices");
        test::require(num(lidx, "images/f") == 0, "idx alone: the uniform ring is not used");
        (void)metal;
        // The fake device has no Metal: the ring cannot make segments, every image is declined to the legacy path.
        test::require(num(lon, "ring/f") == 0 && num(lon, "bind_full/f") == 0 && num(lon, "segs") == 0,
                      "no Metal device: nothing in the ring, nothing bound");
        // NWIIU_MTL_DD_TEST_HEAP=1: heap segments, so the staging half runs here: images are written into the ring
        // once and (no encoder) pushed through SDL from the ring's bytes -> the same draws; verify compares each
        // ring image with the bytes the legacy path pushes.
        const auto heap = [&](std::initializer_list<std::pair<const char*, const char*>> more) {
            Words w = with({{"NWIIU_MTL_DD_TEST_HEAP", "1"}, {"NWIIU_MTL_DD_IDX", "0"}});
            w.insert(w.end(), more.begin(), more.end());
            return w;
        };
        const Run h1 = run_mode(argv[0], dir, "1", nullptr, heap({{"NWIIU_MTL_DRAW_DIRECT", "1"}}), "mtldd_heap1");
        const Run hv = run_mode(argv[0], dir, "1", nullptr, heap({{"NWIIU_MTL_DRAW_DIRECT", "verify"}}), "mtldd_heapv");
        const Run h0 = run_mode(argv[0], dir, nullptr, nullptr, heap({{"NWIIU_MTL_DRAW_DIRECT", "1"}}), "mtldd_heap_nopkt");
        const Run hd = run_mode(argv[0], dir, "1", nullptr,
                                heap({{"NWIIU_MTL_DRAW_DIRECT", "1"}, {"NWIIU_UNIFORM_DIRECT", "1"}}), "mtldd_heap_ud");
        const Run ud = run_mode(argv[0], dir, "1", nullptr, {{"NWIIU_UNIFORM_DIRECT", "1"}}, "ud_ref");
        const std::string l1 = last_line(h1), lv = last_line(hv), ld = last_line(hd);
        std::printf("%s\n%s\n%s\n", l1.c_str(), lv.c_str(), ld.c_str());
        for (const Run* r : {&h1, &hv, &h0})
            test::require(r->draws == off.draws && r->digest == off.digest, "heap ring: same draws as off");
        test::require(hd.draws == ud.draws && hd.digest == ud.digest, "heap ring + UNIFORM_DIRECT: same draws as UNIFORM_DIRECT");
        test::require(num(l1, "ring/f") > 0 && num(l1, "legacy_push/f") > 0 && num(l1, "declined/f") == 0 &&
                          num(l1, "no_encoder") > 0 && num(l1, "bind_full/f") == 0,
                      "=1 without an encoder: ring images pushed through SDL");
        test::require(num(ld, "same/f") > 0, "UNIFORM_DIRECT: repeated images share one ring image");
        test::require(num(lv, "checked") > 0 && num(lv, "bad") == 0, "verify: every ring image equals the pushed bytes");
        // a ring that cannot hold the frame's images hands the rest to the legacy path (same draws)
        const Run tiny = run_mode(argv[0], dir, "1", nullptr,
                                  heap({{"NWIIU_MTL_DRAW_DIRECT", "1"}, {"NWIIU_MTL_DD_SEG_MB", "1"}, {"NWIIU_MTL_DD_CAP_MB", "8"}}),
                                  "mtldd_tiny");
        test::require(tiny.draws == off.draws && tiny.digest == off.digest, "small ring: same draws");
    }
    // nxcull NWIIU_NX_DRAW_CULL: profile and verify drop nothing (same draws as off, packets on and off), the
    // cull: line is printed, and verify finds no draw whose vertices are not all outside the tagged plane
    for (const char* cm : {"profile", "verify"}) {
        for (const char* pk : {static_cast<const char*>(nullptr), "1"}) {
            const Run r = run_mode(argv[0], dir, pk, nullptr, {{"NWIIU_NX_DRAW_CULL", cm}}, std::string("cull_") + cm);
            test::require(r.draws == off.draws && r.digest == off.digest, std::string("DRAW_CULL=") + cm + ": same draws");
            const auto at = r.err.find("cull: swap=300 mode=");
            test::require(at != std::string::npos, "the cull: line is printed");
            std::printf("%s\n", r.err.substr(at, r.err.find('\n', at) - at).c_str());
            test::require(r.err.find("cullbad=0 ") != std::string::npos && r.err.find("cullbad swap=") == std::string::npos,
                          "verify: cullbad=0");
            const std::string line = r.err.substr(at, r.err.find('\n', at) - at);
            test::require(line.find("nokey") == std::string::npos && line.find("proven_vs%=0.0 ") == std::string::npos,
                          "the scenario's vertex shader is keyed and proven");
        }
    }
    test::require(off.err.find("cull:") == std::string::npos, "word off: no cull: line");
    // nxrecalloc NWIIU_NX_GX2_REC_ARENA: the payload arenas change no draw (command order and content identical)
    const Run off_arena = run_mode(argv[0], dir, nullptr, "check");
    const Run fast_arena = run_mode(argv[0], dir, "1", "1");
    test::require(off.arena_allocs == 0 && fast.arena_allocs == 0, "arena off: no arena allocation");
    test::require(off_arena.arena_allocs > 0 && fast_arena.arena_allocs > 0, "arena on: payloads from the arena");
    test::require(off_arena.draws == off.draws && off_arena.digest == off.digest, "REC_ARENA=check: same draws");
    test::require(fast_arena.draws == off.draws && fast_arena.digest == off.digest,
                  "REC_ARENA=1 + DRAW_PACKET=1: same draws");
    // nxdrawalloc NWIIU_NX_RENDER_ARENA=1: the same draws in every configuration, fewer allocations per draw
    const Words ra{{"NWIIU_NX_RENDER_ARENA", "1"}};
    const Run ra_off = run_mode(argv[0], dir, nullptr, nullptr, ra, "ra");
    const Run ra_fast = run_mode(argv[0], dir, "1", nullptr, ra, "ra");
    const Run ra_verify = run_mode(argv[0], dir, "verify", nullptr, ra, "ra");
    test::require(ra_off.digest == off.digest && ra_off.draws == off.draws, "RENDER_ARENA=1, packets off: same draws");
    test::require(ra_fast.digest == off.digest && ra_fast.draws == off.draws, "RENDER_ARENA=1 + DRAW_PACKET=1: same");
    test::require(ra_verify.digest == off.digest, "RENDER_ARENA=1 + DRAW_PACKET=verify: same draws");
    check_pkt(ra_fast, false);
    check_pkt(ra_verify, true);
    test::require(ra_fast.err.find("ralloc: swap=300 ") != std::string::npos, "the ralloc: line is printed");
    test::require(fast.err.find("ralloc:") == std::string::npos, "word off: no ralloc: line");
    // the stream pool needs NWIIU_DRAW_SCRATCH (NX_MALLOC implies it); the legacy index path needs VTX_RANGE off
    const Words nm{{"NWIIU_NX_MALLOC", "1"}}, nm_ra{{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"}};
    const Run nm_fast = run_mode(argv[0], dir, "1", nullptr, nm, "nm");
    const Run nm_ra_fast = run_mode(argv[0], dir, "1", nullptr, nm_ra, "nm_ra");
    test::require(nm_fast.digest == off.digest && nm_ra_fast.digest == off.digest, "NX_MALLOC (+RENDER_ARENA): same");
    const Words w_lg{{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_VTX_RANGE", "0"}},
        w_lg_ra{{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_VTX_RANGE", "0"}, {"NWIIU_NX_RENDER_ARENA", "1"}};
    const Run lg_off = run_mode(argv[0], dir, nullptr, nullptr, w_lg, "legacy");
    const Run lg_ra = run_mode(argv[0], dir, nullptr, nullptr, w_lg_ra, "legacy_ra");
    const Run lg_ra_fast = run_mode(argv[0], dir, "1", nullptr, w_lg_ra, "legacy_ra");
    test::require(lg_ra.digest == lg_off.digest && lg_ra_fast.digest == lg_off.digest && lg_off.draws == off.draws,
                  "legacy index path (VTX_RANGE=0): RENDER_ARENA=1 gives the same draws");
    // churn: new sites every frame, packet cap 16 -> sweeps and recycled payloads
    const Words w_ch{{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_RFG_CHURN", "1"}, {"NWIIU_NX_DRAW_PACKET_N", "16"}},
        w_ch_ra{{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_RFG_CHURN", "1"}, {"NWIIU_NX_DRAW_PACKET_N", "16"},
              {"NWIIU_NX_RENDER_ARENA", "1"}};
    const Run ch_off = run_mode(argv[0], dir, "1", nullptr, w_ch, "churn");
    const Run ch_ra = run_mode(argv[0], dir, "1", nullptr, w_ch_ra, "churn_ra");
    const Run ch_ra_v = run_mode(argv[0], dir, "verify", nullptr, w_ch_ra, "churn_ra");
    test::require(ch_off.digest == off.digest, "churn: the same draws as the stable lists");
    test::require(ch_ra.digest == ch_off.digest && ch_ra_v.digest == ch_off.digest, "churn: RENDER_ARENA=1 same draws");
    check_pkt(ch_ra_v, true);
    // nxresolve0 NWIIU_NX_RESOLVE_AHEAD=profile: counters only, the same draws; the line only with the word on
    const Words rp{{"NWIIU_NX_RESOLVE_AHEAD", "profile"}};
    const Run rp_off = run_mode(argv[0], dir, nullptr, nullptr, rp, "resprof");
    const Run rp_fast = run_mode(argv[0], dir, "1", nullptr, rp, "resprof");
    test::require(rp_off.digest == off.digest && rp_off.draws == off.draws, "RESOLVE_AHEAD=profile: same draws");
    test::require(rp_fast.digest == off.digest && rp_fast.draws == off.draws, "profile + DRAW_PACKET=1: same draws");
    const auto at = rp_fast.err.find("resolve: swap=300 mode=profile ");
    test::require(at != std::string::npos, "the resolve: line is printed");
    const std::string line = rp_fast.err.substr(at, rp_fast.err.find('\n', at) - at);
    std::printf("%s\n", line.c_str());
    std::smatch dm;
    test::require(std::regex_search(line, dm, std::regex("draws/f=([0-9.]+) .*s1_ms/f=([0-9.]+) s2_ms/f=([0-9.]+)")) &&
                      std::stod(dm[1]) > 0.0,
                  "draws and both stages counted");
    test::require(fast.err.find("resolve:") == std::string::npos && fast.err.find("nxresolve:") == std::string::npos,
                  "word off: no resolve lines");
    // nxalphafold NWIIU_NX_ALPHA_FOLD=1|verify (with the alpha-test uniform on in every arm): the scenario's draws
    // have no alpha test, so every pipeline is alpha-off under the word and asks for the `af` variant; the fake
    // returns the same shader kind, so the draws (pipeline serials, bindings, uniforms) must be identical to the
    // word off, and the word off must never ask for a variant. verify adds the nxez: line with ez_bad=0.
    {
        const Words a0{{"NWIIU_ALPHA_TEST", "1"}, {"NWIIU_GPU_BACKEND", "vulkan"}};
        const Words a1{{"NWIIU_ALPHA_TEST", "1"}, {"NWIIU_GPU_BACKEND", "vulkan"}, {"NWIIU_NX_ALPHA_FOLD", "1"}};
        const Words av{{"NWIIU_ALPHA_TEST", "1"}, {"NWIIU_GPU_BACKEND", "vulkan"}, {"NWIIU_NX_ALPHA_FOLD", "verify"}};
        const Words ac{{"NWIIU_ALPHA_TEST", "1"}, {"NWIIU_GPU_BACKEND", "vulkan"}, {"NWIIU_NX_EZ_CENSUS", "1"}};
        const Run af_off = run_mode(argv[0], dir, "1", nullptr, a0, "af0");
        const Run af_on = run_mode(argv[0], dir, "1", nullptr, a1, "af1");
        const Run af_on_np = run_mode(argv[0], dir, nullptr, nullptr, a1, "af1np");
        const Run af_ver = run_mode(argv[0], dir, "1", nullptr, av, "afv");
        const Run af_cen = run_mode(argv[0], dir, "1", nullptr, ac, "afc");
        test::require(af_off.af_requests == 0 && fast.af_requests == 0 && af_cen.af_requests == 0,
                      "ALPHA_FOLD off: no variant requests (keys unchanged)");
        test::require(af_on.af_requests > 0 && af_ver.af_requests == af_on.af_requests,
                      "ALPHA_FOLD=1 / verify: alpha-off pipelines ask for the variant");
        test::require(af_on.digest == af_off.digest && af_on.draws == af_off.draws, "ALPHA_FOLD=1: same draws");
        test::require(af_on_np.digest == af_off.digest, "ALPHA_FOLD=1, packets off: same draws");
        test::require(af_ver.digest == af_off.digest && af_cen.digest == af_off.digest,
                      "ALPHA_FOLD=verify / EZ_CENSUS=1: same draws");
        test::require(af_ver.err.find("nxez: ") != std::string::npos &&
                          af_ver.err.find("ez_bad_total=0") != std::string::npos &&
                          af_ver.err.find(" word=2 ") != std::string::npos,
                      "verify: nxez: line, ez_bad=0");
        const auto ce = af_cen.err.find("nxez: ");
        test::require(ce != std::string::npos && af_cen.err.find(" word=0 ", ce) != std::string::npos,
                      "census without the word: nxez: line");
        std::printf("%s\n", af_cen.err.substr(ce, af_cen.err.find('\n', ce) - ce).c_str());
        test::require(af_off.err.find("nxez:") == std::string::npos, "word and census off: no nxez: line");
    }
    // nxdelta step 0 NWIIU_NX_DRAW_DELTA=profile|verify: counters only, the same draws; verify rebuilds every draw's
    // state from its dirty groups and must find it equal to the full copy (bad=0)
    for (const char* dmode : {"profile", "verify"}) {
        const Words dw{{"NWIIU_NX_DRAW_DELTA", dmode}};
        const Run d_off = run_mode(argv[0], dir, nullptr, nullptr, dw, "delta");
        const Run d_fast = run_mode(argv[0], dir, "1", nullptr, dw, "delta");
        test::require(d_off.digest == off.digest && d_off.draws == off.draws, "DRAW_DELTA: same draws");
        test::require(d_fast.digest == off.digest && d_fast.draws == off.draws, "DRAW_DELTA + DRAW_PACKET=1: same draws");
        const auto dat = d_off.err.find(std::string("delta: swap=300 mode=") + dmode + " ");
        test::require(dat != std::string::npos, "the delta: line is printed");
        const std::string dline = d_off.err.substr(dat, d_off.err.find('\n', dat) - dat);
        std::printf("%s\n", dline.c_str());
        std::smatch dd;
        test::require(std::regex_search(dline, dd, std::regex("draws/f=([0-9.]+) .*tex_bound/f=([0-9.]+) .*checked=([0-9]+) bad=([0-9]+)")) &&
                          std::stod(dd[1]) > 0.0 && std::stod(dd[2]) > 0.0 && dd[4] == "0",
                      "draws and texture units counted, bad=0");
        test::require(std::string(dmode) == "profile" ? dd[3] == "0" : std::stoull(dd[3]) > 0, "verify checks draws");
    }
    test::require(fast.err.find("delta:") == std::string::npos && fast.err.find("nxdelta:") == std::string::npos,
                  "word off: no delta lines");
    {
        std::smatch m;
        test::require(std::regex_search(ch_ra.err, m, std::regex("ralloc: swap=300 .* recycled/f=([0-9.]+)")) &&
                          std::stod(m[1]) > 0.0,
                      "churn: payloads recycled");
    }
    // nxublock NWIIU_NX_UBLOCK_BIND=profile|verify: counters + slot model only, the same draws. The block runs use
    // snapshots (NWIIU_RENDER_THREAD_SNAP=2, as the rig): verify keys slots by capture-time generation, so a
    // command without a snapshot has no key (unkeyed, nothing compared). The uniform-block
    // scenario (NWIIU_RFG_UBLOCK: a VS reading block 3, the block rewritten + invalidated at frame 200) must give
    // the same digest off / profile / verify (packets off and 1); verify compares every referenced vector with the
    // slot model: bad=0 stale=0; the stale-slot control (the slot key never moves) must be caught.
    {
        const Run ub_prof_plain = run_mode(argv[0], dir, "1", nullptr, {{"NWIIU_NX_UBLOCK_BIND", "profile"}}, "ubprof");
        test::require(ub_prof_plain.digest == fast.digest && ub_prof_plain.draws == fast.draws,
                      "UBLOCK_BIND=profile (no blocks): same draws");
        test::require(fast.err.find("ublock:") == std::string::npos && fast.err.find("nxublock:") == std::string::npos,
                      "word off: no ublock lines");
        const Words u_off{{"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_RENDER_THREAD_SNAP", "2"}}, u_prof{{"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_UBLOCK_BIND", "profile"}},
            u_ver{{"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_UBLOCK_BIND", "verify"}},
            u_one{{"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_UBLOCK_BIND", "1"}},
            u_stale{{"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_UBLOCK_BIND", "verify"}, {"NWIIU_NX_UBLOCK_TEST_STALE", "1"}};
        const Run uo = run_mode(argv[0], dir, nullptr, nullptr, u_off, "ub");
        const Run uo1 = run_mode(argv[0], dir, "1", nullptr, u_off, "ub");
        const Run up = run_mode(argv[0], dir, nullptr, nullptr, u_prof, "ubprof");
        const Run uv = run_mode(argv[0], dir, nullptr, nullptr, u_ver, "ubver");
        const Run uv1 = run_mode(argv[0], dir, "1", nullptr, u_ver, "ubver");
        const Run u1 = run_mode(argv[0], dir, nullptr, nullptr, u_one, "ubone");
        const Run us = run_mode(argv[0], dir, nullptr, nullptr, u_stale, "ubstale");
        test::require(uo.digest != off.digest, "the block scenario draws differ from the plain one");
        for (const Run* r : {&uo1, &up, &uv, &uv1, &us})
            test::require(r->digest == uo.digest && r->draws == uo.draws, "ublock scenario: same draws in every mode");
        const auto last_line = [](const Run& r) {
            const auto at = r.err.rfind("ublock: swap=");
            test::require(at != std::string::npos, "the ublock: line is printed");
            return r.err.substr(at, r.err.find('\n', at) - at);
        };
        const std::string lp = last_line(up), lv = last_line(uv), lv1 = last_line(uv1), ls = last_line(us);
        std::printf("%s\n%s\n", lp.c_str(), lv.c_str());
        std::smatch m;
        test::require(std::regex_search(lp, m, std::regex("block_draws/f=([0-9.]+) .*reuse/f=([0-9.]+) fresh/f=([0-9.]+)")) &&
                          std::stod(m[1]) > 0.0 && std::stod(m[2]) > 0.0,
                      "profile: block draws and reuse counted");
        test::require(lp.find("key=gen") != std::string::npos, "generation keys (NX_GEN on)");
        for (const std::string* l : {&lv, &lv1}) {
            test::require(std::regex_search(*l, m, std::regex("checked/f=([0-9.]+) .*stale=(\\d+) bad=(\\d+)")) &&
                              std::stod(m[1]) > 0.0 && m[2] == "0" && m[3] == "0",
                          "verify: vectors checked, stale=0 bad=0");
        }
        test::require(uv.err.find("nxublock-mismatch") == std::string::npos, "verify: no mismatch line");
        test::require(std::regex_search(ls, m, std::regex("stale=(\\d+) bad=(\\d+)")) && std::stoull(m[1]) > 0,
                      "NEG stale-slot control is caught (stale>0)");
        // step 1 (=1): the bound variant. Same draws as the packed run (count, geometry, textures); the uniform
        // hashes differ by design (c[] image without b[], plus the bound ranges). verify compares every referenced
        // vector of the packed image with the bound GPU copy.
        const auto with = [](Words w, std::initializer_list<std::pair<const char*, const char*>> more) {
            for (const auto& kv : more) w.push_back(kv);
            return w;
        };
        const Run u1p = run_mode(argv[0], dir, "1", nullptr, u_one, "ubone");
        const Run u1v = run_mode(argv[0], dir, nullptr, nullptr, with(u_one, {{"NWIIU_NX_UBLOCK_VERIFY", "1"}}), "ubonever");
        const Run u1vp = run_mode(argv[0], dir, "1", nullptr, with(u_one, {{"NWIIU_NX_UBLOCK_VERIFY", "1"}}), "ubonever");
        const Run u1s = run_mode(argv[0], dir, nullptr, nullptr,
                                 with(u_one, {{"NWIIU_NX_UBLOCK_VERIFY", "1"}, {"NWIIU_NX_UBLOCK_TEST_STALE", "1"}}), "ubonestale");
        const auto same_geometry = [](const Run& a, const Run& b) { return a.draws == b.draws; };
        test::require(u1.err.find("nxublock: mode=1 bind path") != std::string::npos, "word 1: bind path on");
        test::require(u1.digest != uo.digest, "=1: uniform images differ from the packed run (b[] gone, ranges bound)");
        for (const Run* r : {&u1p, &u1v, &u1vp})
            test::require(r->digest == u1.digest && same_geometry(*r, uo), "=1: same draws with packets / verify");
        const std::string l1 = last_line(u1), l1v = last_line(u1v), l1vp = last_line(u1vp), l1s = last_line(u1s);
        std::printf("%s\n%s\n", l1.c_str(), l1v.c_str());
        test::require(std::regex_search(l1, m, std::regex("bound_draws/f=([0-9.]+) packed_draws/f=([0-9.]+) ranges/f=([0-9.]+) .*fail=(\\d+)")) &&
                          std::stod(m[1]) > 0.0 && std::stod(m[2]) == 0.0 && std::stod(m[3]) > 0.0 && m[4] == "0",
                      "=1: block draws bound, none on the packed variant, no slot failure");
        test::require(std::regex_search(l1, m, std::regex("slot_fresh/f=([0-9.]+) slot_reuse/f=([0-9.]+)")) &&
                          std::stod(m[2]) > std::stod(m[1]),
                      "=1: unchanged blocks reuse their slot");
        for (const std::string* l : {&l1v, &l1vp})
            test::require(std::regex_search(*l, m, std::regex("unkeyed/f=([0-9.]+) .*checked/f=([0-9.]+) stale=(\\d+) bad=(\\d+)")) &&
                              std::stod(m[1]) == 0.0 && std::stod(m[2]) > 0.0 && m[3] == "0" && m[4] == "0",
                          "=1 verify: keyed, vectors checked, stale=0 bad=0");
        test::require(u1v.err.find("nxublock-mismatch") == std::string::npos, "=1 verify: no mismatch line");
        test::require(std::regex_search(l1s, m, std::regex("stale=(\\d+) bad=(\\d+)")) &&
                          (std::stoull(m[1]) > 0 || std::stoull(m[2]) > 0),
                      "NEG =1 stale-slot control is caught");
        // reads past the block: zero in the packed image, the slot's zero tail when bound
        const Words u_short{{"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_RFG_UBLOCK_SHORT", "1"},
                            {"NWIIU_NX_UBLOCK_BIND", "1"}, {"NWIIU_NX_UBLOCK_VERIFY", "1"}};
        const Run sh = run_mode(argv[0], dir, nullptr, nullptr, u_short, "ubshort");
        const Run shz = run_mode(argv[0], dir, nullptr, nullptr, with(u_short, {{"NWIIU_NX_UBLOCK_TEST_NOZERO", "1"}}), "ubshortnz");
        const std::string lsh = last_line(sh), lshz = last_line(shz);
        test::require(std::regex_search(lsh, m, std::regex("checked/f=([0-9.]+) stale=(\\d+) bad=(\\d+)")) &&
                          std::stod(m[1]) > 0.0 && m[2] == "0" && m[3] == "0",
                      "=1 short block: past-the-end reads are zero, bad=0");
        test::require(std::regex_search(lshz, m, std::regex("bad=(\\d+)")) && std::stoull(m[1]) > 0,
                      "NEG no-zero-tail control is caught (bad>0)");
        // the bound ranges reach the draws: the block edit at frame 200 changes only block bytes (not c[]), and
        // run_mode requires every scheduled edit to be visible in =1 as well (the fake folds the bound ranges' bytes
        // into each draw). Re-binding at a pass begin is the shim's (bind_uniforms over all 16 slots).
        // nxreview1225: no GPU memory for block slots at all: never a bind of GPU address 0 (the zero slot failed
        // too); the block draws take the fallback instead
        {
            const Run nm = run_mode(argv[0], dir, nullptr, nullptr, with(u_one, {{"NWIIU_RFG_UBLOCK_NOMEM", "1"}}), "ubnomem",
                                    false);
            test::require(nm.err.find("no GPU memory for block slots") != std::string::npos, "=1 no memory: logged");
            test::require(nm.null_binds == 0, "=1 no memory: no bind of GPU address 0");
        }
        // refused without the stream path: runs as profile, packed draws
        const Run rf = run_mode(argv[0], dir, nullptr, nullptr, with(u_one, {{"NWIIU_GPU_BATCH", "1"}}), "ubrefuse");
        test::require(rf.err.find("word 1 refused: needs NWIIU_GPU_BATCH=2") != std::string::npos, "=1 without BATCH=2: refused");
        // no block reads: =1 changes nothing
        const Run plain1 = run_mode(argv[0], dir, "1", nullptr, {{"NWIIU_NX_UBLOCK_BIND", "1"}}, "ubplain1");
        test::require(plain1.digest == fast.digest && plain1.draws == fast.draws, "=1 without block reads: same draws");
        // step 0b T4: render thread behind, block rewritten + flushed every frame
        const Words l_off{{"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_RFG_UBLOCK_LAG", "1"}},
            l_prof{{"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_RFG_UBLOCK_LAG", "1"}, {"NWIIU_NX_UBLOCK_BIND", "profile"}},
            l_ver{{"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_RFG_UBLOCK_LAG", "1"}, {"NWIIU_NX_UBLOCK_BIND", "verify"}};
        const Run lo = run_mode(argv[0], dir, nullptr, nullptr, l_off, "ublag");
        const Run lp2 = run_mode(argv[0], dir, nullptr, nullptr, l_prof, "ublagprof");
        const Run lv2 = run_mode(argv[0], dir, nullptr, nullptr, l_ver, "ublagver");
        const Run lv3 = run_mode(argv[0], dir, "1", nullptr, l_ver, "ublagver");
        test::require(lo.digest == uo.digest, "T4 lag scenario: the same draws as the synced one (referenced bytes equal)");
        for (const Run* r : {&lp2, &lv2, &lv3})
            test::require(r->digest == lo.digest && r->draws == lo.draws, "T4: same draws off / profile / verify");
        const Run lb1 = run_mode(argv[0], dir, nullptr, nullptr,
                                 with(l_off, {{"NWIIU_NX_UBLOCK_BIND", "1"}, {"NWIIU_NX_UBLOCK_VERIFY", "1"}}), "ublagone");
        test::require(lb1.draws == lo.draws, "T4 =1: same draw count");
        {
            const std::string l = last_line(lb1);
            std::printf("%s\n", l.c_str());
            test::require(std::regex_search(l, m, std::regex("unkeyed/f=([0-9.]+) .*fail=(\\d+) checked/f=([0-9.]+) stale=(\\d+) bad=(\\d+)")) &&
                              std::stod(m[1]) == 0.0 && m[2] == "0" && std::stod(m[3]) > 0.0 && m[4] == "0" && m[5] == "0",
                          "T4 =1 verify: keyed, checked, stale=0 bad=0");
        }
        for (const Run* r : {&lv2, &lv3}) {
            const std::string l = last_line(*r);
            std::printf("%s\n", l.c_str());
            test::require(std::regex_search(l, m, std::regex("checked/f=([0-9.]+) unkeyed/f=([0-9.]+) .*stale=(\\d+) bad=(\\d+)")) &&
                              std::stod(m[1]) > 0.0 && std::stod(m[2]) == 0.0 && m[3] == "0" && m[4] == "0",
                          "T4 verify: checked, unkeyed=0 stale=0 bad=0");
            test::require(r->err.find("nxublock-mismatch") == std::string::npos, "T4: no mismatch line");
        }
    }
    // nxscanmemo NWIIU_NX_SCAN_MEMO=2 / NWIIU_NX_CAP_CENSUS=1: the same draws. GEN_MIN=1 (floor 16) + SNAP=2 so the
    // 24-byte index buffers of IDXEDIT come from the store and their scan goes through the memo; it rewrites one of them.
    {
        const auto with = [](std::initializer_list<std::pair<const char*, const char*>> more) {
            Words w{{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_GEN_MIN", "1"}, {"NWIIU_RFG_IDXEDIT", "1"}};
            w.insert(w.end(), more.begin(), more.end());
            return w;
        };
        const Run m0 = run_mode(argv[0], dir, "1", nullptr, with({}), "scanmemo0");
        const Run m2 = run_mode(argv[0], dir, "1", nullptr, with({{"NWIIU_NX_SCAN_MEMO", "2"}}), "scanmemo2");
        const Run mc = run_mode(argv[0], dir, "1", nullptr,
                                with({{"NWIIU_NX_SCAN_MEMO", "2"}, {"NWIIU_NX_CAP_CENSUS", "1"}}), "scanmemo2_cap");
        const Run c2 = run_mode(argv[0], dir, "1", nullptr, {{"NWIIU_NX_SCAN_MEMO", "2"}, {"NWIIU_NX_CAP_CENSUS", "1"}},
                                "plain_scanmemo2_cap");
        test::require(m2.draws == m0.draws && m2.digest == m0.digest, "SCAN_MEMO=2: same draws as the word off");
        test::require(mc.draws == m0.draws && mc.digest == m0.digest, "CAP_CENSUS=1: same draws");
        test::require(c2.draws == off.draws && c2.digest == off.digest, "both words, plain stack: same draws");
        for (const Run* r : {&m0, &m2}) {
            const auto at = r->err.rfind(" scan(hit/fill per f)=");
            test::require(at != std::string::npos, "the nxgen line has the scan counters");
            const std::string l = r->err.substr(at, r->err.find('\n', at) - at);
            std::printf("%s\n", l.c_str());
            std::smatch m;
            test::require(std::regex_search(l, m, std::regex("per f\\)=([0-9.]+)/([0-9.]+) scanwhy\\(new/collide/gen/base\\)=")) &&
                              std::stod(m[1]) > 0.0, "the scan memo is exercised (hits > 0)");
        }
        test::require(m0.err.find("nxscanmemo:") == std::string::npos && m0.err.find("capcensus:") == std::string::npos,
                      "words off: no lines");
        const auto at = mc.err.find("capcensus: swap=300 ");
        test::require(at != std::string::npos, "the capcensus line is printed");
        std::printf("%s\n", mc.err.substr(at, mc.err.find('\n', at) - at).c_str());
        // NEG: a memo that ignores the generation serves the old range after the index rewrite. The guest's range
        // only plans the vertex copies (the renderer scans its own and reads what was not copied live), so the draws
        // cannot show it: the read check's cover_miss does.
        const auto checked = [&](Words w, const char* tag) {
            w.push_back({"NWIIU_RENDER_THREAD_VERIFY", "1"});
            const Run r = run_mode(argv[0], dir, "1", nullptr, w, tag);
            test::require(r.draws == m0.draws && r.digest == m0.digest, std::string("same draws: ") + tag);
            std::smatch m;
            test::require(std::regex_search(r.err, m, std::regex("cover_miss:[^\n]*? vertex=([0-9]+)")),
                          std::string("the read check line: ") + tag);
            const unsigned long long miss = std::stoull(m[1]);
            std::printf("%s: vertex cover_miss=%llu\n", tag, miss);
            return miss;
        };
        test::require(checked(with({}), "scanmemo0_check") == 0, "word off: every vertex read was copied");
        test::require(checked(with({{"NWIIU_NX_SCAN_MEMO", "2"}}), "scanmemo2_check") == 0,
                      "SCAN_MEMO=2: every vertex read was copied");
        test::require(checked(with({{"NWIIU_NX_SCAN_MEMO", "2"}, {"NWIIU_NX_SCAN_MEMO_FAULT", "nogen"}}),
                              "scanmemo_nogen") > 0,
                      "NEG nogen: a generation-blind memo plans the old vertex range");
    }
    std::printf("render_new/draw: stable pkt %.2f -> %.2f, nx_malloc %.2f -> %.2f, legacy %.2f -> %.2f, "
                "churn %.2f -> %.2f\n",
                fast.news_per_draw, ra_fast.news_per_draw, nm_fast.news_per_draw, nm_ra_fast.news_per_draw,
                lg_off.news_per_draw, lg_ra.news_per_draw, ch_off.news_per_draw, ch_ra.news_per_draw);
    test::require(ch_ra.news_per_draw < ch_off.news_per_draw, "churn: fewer allocations per draw with the word");
    test::require(lg_ra.news_per_draw < lg_off.news_per_draw, "legacy: fewer allocations per draw with the word");
    // nxregspan NWIIU_NX_UNIFORM_REGSPAN: the same draws (uniform bytes included) off / profile / verify / 1 in the
    // plain, INPLACE, UBLOCK=1 and DRAW_DELTA_STATE configurations; the short fault changes them and verify says so.
    {
        const Words base{{"NWIIU_RFG_REGS", "1"}, {"NWIIU_UNIFORM_DIRECT", "1"}, {"NWIIU_NX_UNIFORM_ZERO_RING", "1"}};
        const struct { const char* name; Words words; } configs[] = {
            {"plain", {}},
            {"inplace", {{"NWIIU_NX_UNIFORM_INPLACE", "1"}, {"NWIIU_NX_ZFILL_SKIP", "1"}}},
            {"ublock", {{"NWIIU_NX_UNIFORM_INPLACE", "1"}, {"NWIIU_RFG_UBLOCK", "1"}, {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_UBLOCK_BIND", "1"}}},
            {"dstate", {{"NWIIU_NX_UNIFORM_INPLACE", "1"}, {"NWIIU_NX_DRAW_DELTA_STATE", "1"}}},
        };
        std::string plain_off;
        for (const auto& c : configs) {
            Words w = base;
            w.insert(w.end(), c.words.begin(), c.words.end());
            const std::string tag = std::string("rs_") + c.name;
            const Run r0 = run_mode(argv[0], dir, "1", nullptr, w, tag + "_off", false);  // registers change every frame: no edit check
            for (const char* rmode : {"profile", "verify", "1"}) {
                Words rw = w;
                rw.push_back({"NWIIU_NX_UNIFORM_REGSPAN", rmode});
                const Run r = run_mode(argv[0], dir, "1", nullptr, rw, tag + "_" + rmode, false);
                test::require(r.draws == r0.draws && r.digest == r0.digest,
                              std::string("REGSPAN ") + c.name + " " + rmode + ": same draws");
                const auto at = r.err.rfind("regspan: swap=");
                test::require(at != std::string::npos, "the regspan: line is printed");
                const std::string line = r.err.substr(at, r.err.find('\n', at) - at);
                std::printf("%s\n", line.c_str());
                std::smatch m;
                test::require(std::regex_search(line, m, std::regex("images/f=([0-9.]+) .*reg_words_max=(\\d+),(\\d+) .*checked=(\\d+) bad=(\\d+)")) &&
                                  std::stod(m[1]) > 0 && std::stoi(m[2]) > 0 && m[5] == "0",
                              "counted, bad=0");
                test::require((std::string(rmode) == "verify") == (std::stoull(m[4]) > 0), "verify alone checks");
            }
            if (std::string(c.name) == "inplace") {
                for (const char* rmode : {"verify", "1"}) {
                    Words fw = w;
                    fw.push_back({"NWIIU_NX_UNIFORM_REGSPAN", rmode});
                    fw.push_back({"NWIIU_NX_UNIFORM_REGSPAN_FAULT", "short"});
                    const Run f = run_mode(argv[0], dir, "1", nullptr, fw, tag + "_fault_" + rmode, false);
                    test::require(f.digest != r0.digest, "REGSPAN fault=short changes the draws");
                    if (std::string(rmode) == "verify") {
                        const auto at = f.err.rfind("regspan: swap=");
                        const std::string line = f.err.substr(at, f.err.find('\n', at) - at);
                        std::smatch m;
                        test::require(std::regex_search(line, m, std::regex("bad=(\\d+)")) && std::stoull(m[1]) > 0,
                                      "verify reports the fault");
                    }
                }
            }
        }
    }
    // nxsnapview NWIIU_NX_SNAPVIEW_FAST: by-value snapshots + descriptor targets, word off vs on: the same draws
    {
        const Words sv0{{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"}, {"NWIIU_NX_SNAPVIEW_FAST", "0"}},
            sv1{{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"}, {"NWIIU_NX_SNAPVIEW_FAST", "1"}};
        const Run s0 = run_mode(argv[0], dir, "1", nullptr, sv0, "snapview0");
        const Run s1 = run_mode(argv[0], dir, "1", nullptr, sv1, "snapview1");
        test::require(s0.draws == off.draws && s1.draws == off.draws, "SNAP=2 + SNAP_TARGETS: same draw count");
        test::require(s1.digest == s0.digest, "SNAPVIEW_FAST=1: same draws as =0 (snapshots on)");
        test::require(s0.digest == off.digest, "snapshots on: same draws as the live path");
        test::require(s1.err.find("snap-targets: mode=1") != std::string::npos, "SNAP_TARGETS active in the child");
        if (const auto at = s1.err.rfind("snap-targets: reused"); at != std::string::npos)
            std::printf("%s\n", s1.err.substr(at, s1.err.find('\n', at) - at).c_str());
    }
    // nxresolve1 NWIIU_NX_RESOLVE_AHEAD=1|verify: stage 1 on the helper thread, the same draws as off in every
    // configuration and schedule (helper normal / always first / never started / slow); verify finds bad=0; the
    // scramble control (helper corrupts its result) changes the draws and verify catches it.
    if (std::getenv("NWIIU_RFG_RESOLVE_ONLY") == nullptr || true) {
        const auto resolve_line = [](const Run& r) {
            const auto at = r.err.rfind("resolve: swap=");
            test::require(at != std::string::npos, "the resolve: line is printed");
            return r.err.substr(at, r.err.find('\n', at) - at);
        };
        const auto num = [](const std::string& line, const std::string& name) {
            const auto at = line.find(" " + name + "=");
            test::require(at != std::string::npos, "resolve field " + name);
            return std::stod(line.substr(at + name.size() + 2));
        };
        struct Cfg {
            const char* tag;
            const char* pkt;
            Words extra;
            const Run* ref;
        };
        const Words base{{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"}};
        const std::vector<Cfg> cfgs = {
            {"plain", nullptr, {}, &off},
            {"pkt", "1", {}, &off},
            {"best", "1", base, &off},
            {"legacy", nullptr, {{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_VTX_RANGE", "0"}}, &lg_off},
            {"churn", "1", {{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_RFG_CHURN", "1"}, {"NWIIU_NX_DRAW_PACKET_N", "16"},
                            {"NWIIU_NX_RENDER_ARENA", "1"}}, &ch_off},
            {"snap2", "1", {{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"}}, &off},
        };
        for (const auto& c : cfgs) {
            for (const char* sched : {"normal", "first", "never", "slow"}) {
                for (const char* mode : {"1", "verify"}) {
                    if (std::string(mode) == "verify" && std::string(sched) != "first" && std::string(sched) != "slow")
                        continue;
                    Words w = c.extra;
                    w.push_back({"NWIIU_NX_RESOLVE_AHEAD", mode});
                    if (std::string(sched) != "normal") w.push_back({"NWIIU_NX_RESOLVE_TEST", sched});
                    const std::string tag = std::string("ra_") + c.tag + "_" + sched + "_" + mode;
                    const Run r = run_mode(argv[0], dir, c.pkt, nullptr, w, tag);
                    test::require(r.draws == c.ref->draws && r.digest == c.ref->digest,
                                  "RESOLVE_AHEAD " + tag + ": same draws as off");
                    test::require(r.err.find("nxresolve: mode=") != std::string::npos &&
                                      r.err.find("refused") == std::string::npos, tag + ": helper on");
                    const std::string line = resolve_line(r);
                    test::require(num(line, "bad") == 0 && r.err.find("nxresolve-bad") == std::string::npos,
                                  tag + ": bad=0");
                    if (std::string(sched) == "first")
                        test::require(num(line, "helper/f") > 0 && num(line, "self/f") == 0,
                                      tag + ": every draw resolved by the helper: " + line);
                    if (std::string(sched) == "never")
                        test::require(num(line, "helper/f") == 0 && num(line, "self/f") > 0, tag + ": no helper");
                    if (std::string(mode) == "verify" && std::string(sched) == "first")
                        test::require(num(line, "verified/f") > 0, tag + ": verify compared draws");
                    if (c.ref == &off && std::string(c.tag) == "best")
                        std::printf("%s render_new/draw=%.2f (off %.2f)\n", tag.c_str(), r.news_per_draw,
                                    nm_ra_fast.news_per_draw);
                }
            }
        }
        // negative control: a corrupted helper result must change the draws and verify must report it
        const Words scr1{{"NWIIU_NX_RESOLVE_AHEAD", "1"}, {"NWIIU_NX_RESOLVE_TEST", "scramble"}};
        const Run s1 = run_mode(argv[0], dir, "1", nullptr, scr1, "ra_neg_scramble", false);
        test::require(s1.digest != off.digest, "NEG scramble: the corrupted helper result changes the draws");
        const Words scrv{{"NWIIU_NX_RESOLVE_AHEAD", "verify"}, {"NWIIU_NX_RESOLVE_TEST", "scramble"}};
        const Run sv = run_mode(argv[0], dir, "1", nullptr, scrv, "ra_neg_scramble_verify", false);
        test::require(sv.err.find("nxresolve-bad") != std::string::npos && num(resolve_line(sv), "bad") > 0,
                      "NEG scramble: verify reports bad>0");
        // NWIIU_NX_RESOLVE_TEST=race (stage 2 reads S1 state without the baton) is the TSan control:
        // renderer_fake_gpu_resolve_race_tsan_test in the NWIIU_TSAN build (child mode "race_child").
        // NWIIU_SO_BATCH=1 (the play env): pending stream-out records (NWIIU_RFG_SOJOB: every 5th draw queues a job
        // over a vertex buffer, flushed by the next draw that reads it) make the reading draw a barrier. Same draws
        // as the helper off with the same jobs, in every schedule; NEG nosopend (pending reads resolved ahead) caught.
        // SNAP=2: the guest snapshots vertex bytes the jobs overwrite whenever it gets there, so the digest is timing
        // dependent with the helper off too (seen: two digests over three runs); there only bad=0 is required.
        {
            const Words so_base{{"NWIIU_SO_BATCH", "1"}, {"NWIIU_RFG_SOJOB", "1"}, {"NWIIU_NX_MALLOC", "1"},
                                {"NWIIU_NX_RENDER_ARENA", "1"}};
            for (const char* snap : {"0", "2"}) {
                Words wref = so_base;
                wref.push_back({"NWIIU_RENDER_THREAD_SNAP", snap});
                const Run so_off = run_mode(argv[0], dir, "1", nullptr, wref, std::string("so_off_s") + snap, false);
                const auto sat = so_off.err.rfind("SO-BATCH swap=");
                test::require(sat != std::string::npos &&
                                  so_off.err.substr(sat, so_off.err.find('\n', sat) - sat).find(" read=0") ==
                                      std::string::npos,
                              "SOJOB: read flushes happen");
                if (std::string(snap) == "0")
                    test::require(so_off.digest != off.digest, "SOJOB: the pending records change the draws");
                for (const char* sched : {"normal", "first", "slow", "never"})
                    for (const char* mode : {"1", "verify"}) {
                        Words w = wref;
                        w.push_back({"NWIIU_NX_RESOLVE_AHEAD", mode});
                        if (std::string(sched) != "normal") w.push_back({"NWIIU_NX_RESOLVE_TEST", sched});
                        const std::string tag = std::string("ra_so_s") + snap + "_" + sched + "_" + mode;
                        const Run r = run_mode(argv[0], dir, "1", nullptr, w, tag, false);
                        test::require((std::string(snap) == "2" || r.digest == so_off.digest) && r.draws == so_off.draws,
                                      "SO_BATCH=1 + RESOLVE_AHEAD " + tag + ": same draws as the helper off");
                        test::require(r.err.find("nxresolve: mode=") != std::string::npos &&
                                          r.err.find("refused") == std::string::npos, tag + ": helper on with SO_BATCH=1");
                        const std::string line = resolve_line(r);
                        test::require(num(line, "bad") == 0 && r.err.find("nxresolve-bad") == std::string::npos,
                                      tag + ": bad=0");
                        if (std::string(sched) == "first")
                            test::require(num(line, "helper/f") > 0 && num(line, "pass/f") > 1.0,
                                          tag + ": helper runs, pending reads are barriers: " + line);
                    }
                Words neg = wref;
                neg.push_back({"NWIIU_NX_RESOLVE_AHEAD", "1"});
                neg.push_back({"NWIIU_NX_RESOLVE_TEST", "nosopend"});
                const Run n = run_mode(argv[0], dir, "1", nullptr, neg, std::string("ra_so_neg_s") + snap, false);
                test::require(n.err.find("what=so-flush-after-resolve") != std::string::npos,
                              "NEG nosopend: a pending read resolved ahead is reported");
                if (std::string(snap) == "0")
                    test::require(n.digest != so_off.digest, "NEG nosopend: the stale reads change the draws");
            }
        }
        // refusal: verify packets are not combined with the helper
        const Words refuse{{"NWIIU_NX_RESOLVE_AHEAD", "1"}};
        const Run rf = run_mode(argv[0], dir, "verify", nullptr, refuse, "ra_refused");
        test::require(rf.err.find("nxresolve: mode=1 refused (NWIIU_NX_DRAW_PACKET=verify)") != std::string::npos,
                      "DRAW_PACKET=verify refuses the helper");
        test::require(rf.digest == off.digest, "refused: same draws");
        test::require(off.err.find("nxresolve:") == std::string::npos, "word off: no nxresolve line");
    }
    // nxdelta1 NWIIU_NX_DRAW_DELTA_STATE=1|verify: the slot carries only the state chunks that changed, the render
    // thread executes its own shadow. Same draws as the word off in every configuration (packets, arena, legacy
    // index path, churn, SNAP 2 + SNAP_TARGETS, the DTEX scenario with its units on, the uniform-block scenario);
    // verify compares every command's shadow with the full copy (bad=0). NEG dropchunk: word 1 changes the draws,
    // verify reports bad>0 and keeps the draws. Refused with the resolve helper (reads queued slots).
    {
        const auto ds_line = [](const Run& r) {
            const auto at = r.err.rfind("dstate: swap=");
            test::require(at != std::string::npos, "the dstate: line is printed");
            return r.err.substr(at, r.err.find('\n', at) - at);
        };
        const auto ds_num = [](const std::string& line, const std::string& name) {
            const auto at = line.find(" " + name + "=");
            test::require(at != std::string::npos, "dstate field " + name);
            return std::stod(line.substr(at + name.size() + 2));
        };
        struct DsCfg {
            const char* tag;
            const char* pkt;
            Words extra;
        };
        const std::vector<DsCfg> cfgs = {
            {"plain", nullptr, {}},
            {"pkt", "1", {}},
            {"pktv", "verify", {}},
            {"best", "1", {{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"}}},
            {"stable", "1", {{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"}, {"NWIIU_NX_PKT_STABLE", "1"}}},
            {"legacy", nullptr, {{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_VTX_RANGE", "0"}}},
            {"churn", "1", {{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_RFG_CHURN", "1"}, {"NWIIU_NX_DRAW_PACKET_N", "16"},
                            {"NWIIU_NX_RENDER_ARENA", "1"}}},
            {"snap2", "1", {{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"}}},
            {"dtex", "1", {{"NWIIU_RFG_DTEX", "1"}, {"NWIIU_SAMPLER_STATE", "1"}, {"NWIIU_RT_MIP", "1"},
                           {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_DRAW_DELTA_TEX", "1"}}},
            {"ublock", "1", {{"NWIIU_RFG_UBLOCK", "1"}}},
            // nxcore2free: the B37 card word set (BEST-fast minus RESOLVE_AHEAD / S2) with DELTA_TEX on, the arm F4
            // candidate. No refusal may fire with these words (boot line checked below).
            {"b37", "1", {{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"}, {"NWIIU_NX_PKT_STABLE", "1"},
                          {"NWIIU_SO_FAST", "1"}, {"NWIIU_SO_SPEC", "1"}, {"NWIIU_SO_BATCH", "1"},
                          {"NWIIU_NX_SNAPSPAN", "1"}, {"NWIIU_NX_SCAN_MEMO", "2"}, {"NWIIU_NX_RENDER_DIET", "all"},
                          {"NWIIU_NX_RENDER_BOUND", "1"}, {"NWIIU_NX_UNIFORM_INPLACE", "1"},
                          {"NWIIU_NX_UNIFORM_ZERO_RING", "1"}, {"NWIIU_NX_TEX_BYTEKEY", "1"},
                          {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"},
                          {"NWIIU_NX_DRAW_DELTA_TEX", "1"}, {"NWIIU_SAMPLER_STATE", "1"}}},
        };
        for (const auto& c : cfgs) {
            const Run ref = run_mode(argv[0], dir, c.pkt, nullptr, c.extra, std::string("ds_ref_") + c.tag);
            test::require(ref.err.find("dstate:") == std::string::npos && ref.err.find("nxdelta1:") == std::string::npos,
                          "word off: no dstate lines");
            for (const char* mode : {"1", "verify"}) {
                Words w = c.extra;
                w.push_back({"NWIIU_NX_DRAW_DELTA_STATE", mode});
                const std::string tag = std::string("ds_") + c.tag + "_" + mode;
                const Run r = run_mode(argv[0], dir, c.pkt, nullptr, w, tag);
                test::require(r.draws == ref.draws && r.digest == ref.digest, "DRAW_DELTA_STATE " + tag + ": same draws");
                test::require(r.err.find(std::string("nxdelta1: NWIIU_NX_DRAW_DELTA_STATE=") + mode + " (") !=
                                  std::string::npos, tag + ": boot line");
                const std::string line = ds_line(r);
                test::require(ds_num(line, "bad") == 0 && r.err.find("dstate-mismatch") == std::string::npos,
                              tag + ": bad=0");
                test::require(ds_num(line, "cmds/f") > 0 && ds_num(line, "sent%") < 100.0, tag + ": chunks sent < whole");
                if (std::string(mode) == "verify") test::require(ds_num(line, "checked") > 0, tag + ": verify checked");
                if (std::string(c.tag) == "plain" || std::string(c.tag) == "dtex") std::printf("%s %s\n", tag.c_str(), line.c_str());
            }
        }
        const Words neg1{{"NWIIU_NX_DRAW_DELTA_STATE", "1"}, {"NWIIU_NX_DRAW_DELTA_STATE_FAULT", "dropchunk"}};
        const Run n1 = run_mode(argv[0], dir, "1", nullptr, neg1, "ds_neg_drop", false);
        test::require(n1.digest != fast.digest, "NEG dropchunk: word 1 changes the draws");
        const Words negv{{"NWIIU_NX_DRAW_DELTA_STATE", "verify"}, {"NWIIU_NX_DRAW_DELTA_STATE_FAULT", "dropchunk"}};
        const Run nv = run_mode(argv[0], dir, "1", nullptr, negv, "ds_neg_drop_verify");
        test::require(nv.digest == fast.digest && ds_num(ds_line(nv), "bad") > 0 &&
                          nv.err.find("dstate-mismatch") != std::string::npos,
                      "NEG dropchunk: verify reports bad>0 and draws the full copy");
        const Words dref{{"NWIIU_NX_DRAW_DELTA_STATE", "1"}, {"NWIIU_NX_RESOLVE_AHEAD", "1"}};
        const Run dr = run_mode(argv[0], dir, "1", nullptr, dref, "ds_refused");
        test::require(dr.err.find("nxdelta1: NWIIU_NX_DRAW_DELTA_STATE=1 refused (NWIIU_NX_RESOLVE_AHEAD") !=
                              std::string::npos && dr.err.find("dstate:") == std::string::npos &&
                          dr.digest == fast.digest,
                      "refused with the resolve helper: word off, same draws");
    }
    // nxdeltatex NWIIU_NX_DRAW_DELTA_TEX=1|verify: texture + sampler units kept per stage slot. The A, A, B, A
    // scenario (SAMPLER_STATE + RT_MIP as in the Yoshi profile; frame 80 rewrites list A's texture image, frame 100
    // its sampler word) must give the same draws with the word off / 1 / verify, packets off / 1, live reads and
    // SNAP=2 snapshots; word 1 hits both kinds of unit, verify checks hits with bad=0. With the reset dropped the
    // remaining rules must still be exact; negative controls (a rule dropped as well, by
    // NWIIU_NX_DRAW_DELTA_TEX_FAULT) must lose an edit.
    {
        const auto words = [](std::initializer_list<std::pair<const char*, const char*>> extra) {
            Words w{{"NWIIU_RFG_DTEX", "1"}, {"NWIIU_SAMPLER_STATE", "1"}, {"NWIIU_RT_MIP", "1"}};
            w.insert(w.end(), extra.begin(), extra.end());
            return w;
        };
        const Run dt_ref = run_mode(argv[0], dir, nullptr, nullptr, words({}), "dtex_ref");
        test::require(dt_ref.draws == 4 * 320 && dt_ref.err.find("dtex:") == std::string::npos &&
                          dt_ref.err.find("nxdeltatex:") == std::string::npos,
                      "DTEX scenario: draws, word off prints nothing");
        const auto dline = [](const Run& r) {
            const auto at = r.err.rfind("dtex: swap=");
            test::require(at != std::string::npos, "the dtex: line is printed");
            return r.err.substr(at, r.err.find('\n', at) - at);
        };
        for (const char* snap : {"0", "2"})
            for (const char* pkt : {static_cast<const char*>(nullptr), "1"})
                for (const char* dm : {"0", "1", "verify"}) {
                    const std::string tag = std::string("dtex_s") + snap + "_p" + (pkt ? pkt : "0") + "_" + dm;
                    const Run r = run_mode(argv[0], dir, pkt, nullptr,
                                           words({{"NWIIU_RENDER_THREAD_SNAP", snap}, {"NWIIU_NX_DRAW_DELTA_TEX", dm}}),
                                           tag);
                    test::require(r.draws == dt_ref.draws && r.digest == dt_ref.digest,
                                  "DRAW_DELTA_TEX: same draws as the word off (" + tag + ")");
                    if (std::string(dm) == "0") continue;
                    const std::string line = dline(r);
                    std::printf("%s: %s\n", tag.c_str(), line.c_str());
                    std::smatch m;
                    test::require(std::regex_search(line, m, std::regex("tex look/f=[0-9.]+ hit/f=([0-9.]+) .*samp look/f="
                                                                        "[0-9.]+ hit/f=([0-9.]+) .*checked=(\\d+) bad=(\\d+)")),
                                  "dtex line fields");
                    test::require(std::stod(m[1]) > 0.0 && std::stod(m[2]) > 0.0, "texture and sampler units hit");
                    test::require(m[4] == "0", "bad=0");
                    test::require(std::string(dm) == "verify" ? std::stoull(m[3]) > 0 : m[3] == "0", "verify checks hits");
                    test::require(r.err.find("dtex-mismatch") == std::string::npos, "no dtex-mismatch line");
                }
        {
            const Run nr = run_mode(argv[0], dir, "1", nullptr,
                                    words({{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_DRAW_DELTA_TEX", "1"},
                                           {"NWIIU_NX_DRAW_DELTA_TEX_FAULT", "noreset"}}),
                                    "dtex_noreset");
            test::require(nr.digest == dt_ref.digest, "no reset: the unit rules alone keep the draws");
            std::printf("dtex_noreset: %s\n", dline(nr).c_str());
        }
        for (const char* fault : {"norefresh,noreset", "samp,noreset"}) {
            const Run c = run_mode(argv[0], dir, "1", nullptr,
                                   words({{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_DRAW_DELTA_TEX", "1"},
                                          {"NWIIU_NX_DRAW_DELTA_TEX_FAULT", fault}}),
                                   std::string("dtex_neg_") + fault, false);
            std::printf("NEG dtex fault=%s: edits %s digest %s\n", fault, c.visible ? "visible" : "NOT visible",
                        c.digest == dt_ref.digest ? "same" : "differs");
            test::require(!c.visible && c.digest != dt_ref.digest,
                          std::string("NEG control caught (an edit is lost): ") + fault);
        }
        // nxresolve1 x nxdeltatex: the helper resolves stage 1 only; texture + sampler units stay on the render
        // thread (stage 2: per-slot state, stage 2's packet). Both words together: the same draws, dtex bad=0 with
        // hits, resolve bad=0, in every helper schedule.
        for (const char* snap : {"0", "2"})
            for (const char* dm : {"1", "verify"})
                for (const char* ra : {"1", "verify"})
                    for (const char* sched : {"normal", "first", "slow"}) {
                        const std::string tag = std::string("dtex_ra_s") + snap + "_" + dm + "_" + ra + "_" + sched;
                        Words w = words({{"NWIIU_RENDER_THREAD_SNAP", snap}, {"NWIIU_NX_DRAW_DELTA_TEX", dm},
                                         {"NWIIU_NX_RESOLVE_AHEAD", ra}, {"NWIIU_NX_MALLOC", "1"},
                                         {"NWIIU_NX_RENDER_ARENA", "1"}});
                        if (std::string(sched) != "normal") w.push_back({"NWIIU_NX_RESOLVE_TEST", sched});
                        const Run r = run_mode(argv[0], dir, "1", nullptr, w, tag);
                        test::require(r.draws == dt_ref.draws && r.digest == dt_ref.digest,
                                      "DELTA_TEX + RESOLVE_AHEAD: same draws as both off (" + tag + ")");
                        test::require(r.err.find("nxresolve: mode=") != std::string::npos &&
                                          r.err.find("refused") == std::string::npos, tag + ": helper on");
                        const std::string line = dline(r);
                        std::smatch m;
                        test::require(std::regex_search(line, m, std::regex("tex look/f=[0-9.]+ hit/f=([0-9.]+) .*bad=(\\d+)")) &&
                                          std::stod(m[1]) > 0.0 && m[2] == "0",
                                      tag + ": dtex hits, bad=0: " + line);
                        test::require(r.err.find("dtex-mismatch") == std::string::npos &&
                                          r.err.find("nxresolve-bad") == std::string::npos,
                                      tag + ": no mismatch lines");
                        const auto at = r.err.rfind("resolve: swap=");
                        test::require(at != std::string::npos &&
                                          r.err.substr(at, r.err.find('\n', at) - at).find(" bad=0 ") != std::string::npos,
                                      tag + ": resolve bad=0");
                        if (std::string(sched) == "first") std::printf("%s ok\n", tag.c_str());
                    }
    }
    // nxsnapspan NWIIU_NX_SNAPSPAN=1|verify (+ NWIIU_NX_READ32_CENSUS=1): descriptor / sampler / uniform words from one
    // lookup. Same draws as the word off in every configuration (plain, packets, SNAP 2 + SNAP_TARGETS, the DTEX
    // scenario, RESOLVE_AHEAD, the uniform-block scenario, the legacy index path); verify bad=0; the census line is
    // printed and changes nothing. (The negative control for wrong span bytes is in snap_span_test.)
    {
        const auto sline = [](const Run& r, const char* head) {
            const auto at = r.err.rfind(head);
            test::require(at != std::string::npos, std::string("line printed: ") + head);
            return r.err.substr(at, r.err.find('\n', at) - at);
        };
        struct SsCfg {
            const char* tag;
            const char* pkt;
            Words extra;
            bool expect_used;
        };
        const std::vector<SsCfg> cfgs = {
            {"plain", nullptr, {}, false},
            {"pkt", "1", {{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"}}, false},
            {"snap2", "1", {{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"}}, true},
            {"dtex", "1", {{"NWIIU_RFG_DTEX", "1"}, {"NWIIU_SAMPLER_STATE", "1"}, {"NWIIU_RT_MIP", "1"},
                           {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_DRAW_DELTA_TEX", "1"}}, true},
            {"smp", "1", {{"NWIIU_RFG_DTEX", "1"}, {"NWIIU_SAMPLER_STATE", "1"}, {"NWIIU_RT_MIP", "1"},
                          {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"}}, true},
            {"ra", "1", {{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"}, {"NWIIU_NX_RESOLVE_AHEAD", "1"},
                         {"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_SNAP_TARGETS", "1"}}, true},
            {"ublock", "1", {{"NWIIU_RFG_UBLOCK", "1"}}, false},
            {"legacy", nullptr, {{"NWIIU_NX_MALLOC", "1"}, {"NWIIU_VTX_RANGE", "0"}}, false},
        };
        for (const auto& c : cfgs) {
            const Run ref = run_mode(argv[0], dir, c.pkt, nullptr, c.extra, std::string("ss_ref_") + c.tag,
                                     std::string(c.tag) != "ublock");
            test::require(ref.err.find("sspan:") == std::string::npos && ref.err.find("rd32:") == std::string::npos,
                          "words off: no sspan / rd32 lines");
            for (const char* mode : {"1", "verify", "census"}) {
                Words w = c.extra;
                if (std::string(mode) == "census") {
                    w.push_back({"NWIIU_NX_READ32_CENSUS", "1"});
                } else {
                    w.push_back({"NWIIU_NX_SNAPSPAN", mode});
                }
                const std::string tag = std::string("ss_") + c.tag + "_" + mode;
                const Run r = run_mode(argv[0], dir, c.pkt, nullptr, w, tag, std::string(c.tag) != "ublock");
                test::require(r.draws == ref.draws && r.digest == ref.digest, tag + ": same draws");
                if (std::string(mode) == "census") {
                    const std::string line = sline(r, "rd32: swap=");
                    test::require(line.find(" all:") != std::string::npos, tag + ": census total");
                    std::printf("%s %s\n", tag.c_str(), line.c_str());
                    continue;
                }
                const std::string line = sline(r, "sspan: swap=");
                test::require(line.find(" bad=0") != std::string::npos, tag + ": bad=0: " + line);
                std::smatch m;
                test::require(std::regex_search(line, m, std::regex("used/f=([0-9.]+)")), tag + ": used/f");
                if (c.expect_used) test::require(std::stod(m[1]) > 0.0, tag + ": spans used: " + line);
                std::printf("%s %s\n", tag.c_str(), line.c_str());
            }
        }
    }
    // nxrdiet NWIIU_NX_RENDER_DIET: every part alone and all together draw what the word off draws, with the use
    // cache on the path (RENDER_THREAD_SNAP=2) and under the resolve helper.
    for (const char* ra : {"off", "1"}) {
        const Words base{{"NWIIU_RENDER_THREAD_SNAP", "2"}, {"NWIIU_NX_MALLOC", "1"}, {"NWIIU_NX_RENDER_ARENA", "1"},
                         {"NWIIU_NX_RESOLVE_AHEAD", ra}};
        const Run off = run_mode(argv[0], dir, "1", nullptr, base, std::string("diet_off_ra") + ra);
        test::require(off.err.find("nxrdiet:") == std::string::npos, "word off: no nxrdiet line");
        for (const char* diet : {"maps", "use", "flags", "all"}) {
            Words w = base;
            w.push_back({"NWIIU_NX_RENDER_DIET", diet});
            const Run r = run_mode(argv[0], dir, "1", nullptr, w, std::string("diet_") + diet + "_ra" + ra);
            test::require(r.err.find("nxrdiet: bits=") != std::string::npos, std::string("diet on: ") + diet);
            test::require(r.draws == off.draws && r.digest == off.digest,
                          std::string("RENDER_DIET changes no draw: ") + diet + " ra=" + ra);
        }
    }
    std::printf("renderer_fake_gpu_test: ok\n");
    return 0;
}
