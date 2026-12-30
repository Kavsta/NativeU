// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yexpshbench) YEXP_SHADER_CAPTURE: the draw path's hooks (shcap_dk.cpp; the format and words in shcap.h). Compiled
// only in development builds (YEXP_DEV_TOOLS); a player build has inline no-ops and g_shcapFrame stays false.
// Render thread only.
#pragma once
#include <deko3d.h>

#include <cstdint>

namespace gfxdk {
struct Surface;
struct Shader;

// what the draw path hands over after a draw was recorded (draw.cpp draw_impl, everything as bound)
struct ShcapDraw {
    const Shader* vs = nullptr;
    const Shader* ps = nullptr;
    const DkBufExtents* ubo[2] = {};  // per stage (0 vertex, 1 pixel), by slot
    uint32_t uboMask[2] = {};
    const DkResHandle* tex[2] = {};
    uint32_t texMask[2] = {};
    const DkBufExtents* vtx = nullptr;
    uint32_t vtxMask = 0;
    const DkVtxAttribState* attribs = nullptr;
    uint32_t attribCount = 0;
    const DkVtxBufferState* bufferStates = nullptr;
    uint32_t bufferCount = 0;
    const DkRasterizerState* raster = nullptr;
    const DkColorState* color = nullptr;
    const DkColorWriteState* colorWrite = nullptr;
    const DkBlendState* blend = nullptr;  // [8]
    const DkDepthStencilState* depthStencil = nullptr;
    Surface* const* colors = nullptr;  // [8]
    const uint32_t* slices = nullptr;
    const bool* srgbViews = nullptr;
    Surface* depth = nullptr;
    uint32_t depthSlice = 0;
    DkViewport viewport{};
    bool flipY = false;
    DkScissor scissor{};
    uint32_t blendConst[4] = {};  // float bits
    uint32_t stencil[2] = {};     // DB_STENCILREFMASK words as bound (bit 31 set: known)
    bool hasBias = false;
    float bias[3] = {};
    float pointSize = 0;
    DkPrimitive prim = DkPrimitive_Triangles;
    bool indexed = false;
    uint32_t idxFormat = 0;
    DkGpuAddr idxAddr = 0;
    uint32_t count = 0, instances = 1, first = 0;
    int32_t vertexOffset = 0;
    bool restart = false;
    uint32_t restartIndex = 0;
};

#if YEXP_DEV_TOOLS
extern bool g_shcapOn;     // the word asked for a capture (read once at memory_init)
extern bool g_shcapFrame;  // the frame being recorded is a capture frame
bool shcap_requested();                        // memory_init: reads the word once
void shcap_frame_start(uint64_t frame);        // begin_commands
bool shcap_wants(uint64_t psHash);             // the draw path: this pixel shader is listed
void shcap_draw_begin();                       // a new draw is being prepared (its texture notes dropped)
void shcap_note_texture(bool vertex, int slot, const Surface* s);  // prepare_stage: the final surface (null: none)
void shcap_draw(const ShcapDraw& d);           // after the draw call
void shcap_present();                          // present(), after the frame's submit: images copied, file written
void shcap_note_descriptor(bool sampler, uint32_t id, const void* desc);  // every descriptor write (32 bytes)
void shcap_code_loaded(const char* name, const void* dksh, uint32_t size);  // code_load
void shcap_memory(DkGpuAddr gpu, const void* cpu, uint64_t size);         // CPU-visible GPU memory (stream, arenas)
// (shaders_dk.cpp) the ufBlock as packed last (pack_uniforms_cached's copy); false without one
bool uniform_cache_bytes(const Shader& sh, const uint8_t** data, uint32_t* size);
#else
constexpr bool g_shcapOn = false, g_shcapFrame = false;
inline bool shcap_requested() { return false; }
inline void shcap_frame_start(uint64_t) {}
inline bool shcap_wants(uint64_t) { return false; }
inline void shcap_draw_begin() {}
inline void shcap_note_texture(bool, int, const Surface*) {}
inline void shcap_draw(const ShcapDraw&) {}
inline void shcap_present() {}
inline void shcap_note_descriptor(bool, uint32_t, const void*) {}
inline void shcap_code_loaded(const char*, const void*, uint32_t) {}
inline void shcap_memory(DkGpuAddr, const void*, uint64_t) {}
#endif

}  // namespace gfxdk
