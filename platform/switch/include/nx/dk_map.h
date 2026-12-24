// nxm2: pure SDL_GPU -> deko3d state/format translation (no device calls), shared by the Switch SDL_GPU shim
// (src/sdl_nx/nx_sdl_gpu.cpp) and the Mac unit test (tests/nx_dk_map_test.cpp, synthetic values).
// Needs <SDL3/SDL_gpu.h> and <deko3d.h> (the devkitPro header; plain C, also compiles on the host).
#pragma once

#include "nx/code_hash.h"

#include <SDL3/SDL_gpu.h>
#include <deko3d.h>

#include <cstddef>
#include <cstdint>
#include <span>

namespace nwii::nx::dkmap {

struct FormatInfo {
    DkImageFormat dk{DkImageFormat_None};
    uint8_t block_bytes{0};   // bytes per texel (or per 4x4 block for BCn)
    uint8_t block_dim{1};     // 1 = plain texels, 4 = BCn 4x4 blocks
    bool depth{false};
    bool stencil{false};
};

constexpr FormatInfo format(SDL_GPUTextureFormat f) {
    switch (f) {
    case SDL_GPU_TEXTUREFORMAT_A8_UNORM: return {DkImageFormat_R8_Unorm, 1};
    case SDL_GPU_TEXTUREFORMAT_R8_UNORM: return {DkImageFormat_R8_Unorm, 1};
    case SDL_GPU_TEXTUREFORMAT_R8_SNORM: return {DkImageFormat_R8_Snorm, 1};
    case SDL_GPU_TEXTUREFORMAT_R8_UINT: return {DkImageFormat_R8_Uint, 1};
    case SDL_GPU_TEXTUREFORMAT_R8_INT: return {DkImageFormat_R8_Sint, 1};
    case SDL_GPU_TEXTUREFORMAT_R8G8_UNORM: return {DkImageFormat_RG8_Unorm, 2};
    case SDL_GPU_TEXTUREFORMAT_R8G8_SNORM: return {DkImageFormat_RG8_Snorm, 2};
    case SDL_GPU_TEXTUREFORMAT_R8G8_UINT: return {DkImageFormat_RG8_Uint, 2};
    case SDL_GPU_TEXTUREFORMAT_R8G8_INT: return {DkImageFormat_RG8_Sint, 2};
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM: return {DkImageFormat_RGBA8_Unorm, 4};
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB: return {DkImageFormat_RGBA8_Unorm_sRGB, 4};
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_SNORM: return {DkImageFormat_RGBA8_Snorm, 4};
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UINT: return {DkImageFormat_RGBA8_Uint, 4};
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_INT: return {DkImageFormat_RGBA8_Sint, 4};
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM: return {DkImageFormat_BGRA8_Unorm, 4};
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB: return {DkImageFormat_BGRA8_Unorm_sRGB, 4};
    case SDL_GPU_TEXTUREFORMAT_R16_FLOAT: return {DkImageFormat_R16_Float, 2};
    case SDL_GPU_TEXTUREFORMAT_R16_UNORM: return {DkImageFormat_R16_Unorm, 2};
    case SDL_GPU_TEXTUREFORMAT_R16_SNORM: return {DkImageFormat_R16_Snorm, 2};
    case SDL_GPU_TEXTUREFORMAT_R16_UINT: return {DkImageFormat_R16_Uint, 2};
    case SDL_GPU_TEXTUREFORMAT_R16_INT: return {DkImageFormat_R16_Sint, 2};
    case SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT: return {DkImageFormat_RG16_Float, 4};
    case SDL_GPU_TEXTUREFORMAT_R16G16_UNORM: return {DkImageFormat_RG16_Unorm, 4};
    case SDL_GPU_TEXTUREFORMAT_R16G16_SNORM: return {DkImageFormat_RG16_Snorm, 4};
    case SDL_GPU_TEXTUREFORMAT_R16G16_UINT: return {DkImageFormat_RG16_Uint, 4};
    case SDL_GPU_TEXTUREFORMAT_R16G16_INT: return {DkImageFormat_RG16_Sint, 4};
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT: return {DkImageFormat_RGBA16_Float, 8};
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM: return {DkImageFormat_RGBA16_Unorm, 8};
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_SNORM: return {DkImageFormat_RGBA16_Snorm, 8};
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UINT: return {DkImageFormat_RGBA16_Uint, 8};
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_INT: return {DkImageFormat_RGBA16_Sint, 8};
    case SDL_GPU_TEXTUREFORMAT_R32_FLOAT: return {DkImageFormat_R32_Float, 4};
    case SDL_GPU_TEXTUREFORMAT_R32_UINT: return {DkImageFormat_R32_Uint, 4};
    case SDL_GPU_TEXTUREFORMAT_R32_INT: return {DkImageFormat_R32_Sint, 4};
    case SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT: return {DkImageFormat_RG32_Float, 8};
    case SDL_GPU_TEXTUREFORMAT_R32G32_UINT: return {DkImageFormat_RG32_Uint, 8};
    case SDL_GPU_TEXTUREFORMAT_R32G32_INT: return {DkImageFormat_RG32_Sint, 8};
    case SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT: return {DkImageFormat_RGBA32_Float, 16};
    case SDL_GPU_TEXTUREFORMAT_R32G32B32A32_UINT: return {DkImageFormat_RGBA32_Uint, 16};
    case SDL_GPU_TEXTUREFORMAT_R32G32B32A32_INT: return {DkImageFormat_RGBA32_Sint, 16};
    case SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM: return {DkImageFormat_RGB10A2_Unorm, 4};
    case SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT: return {DkImageFormat_RG11B10_Float, 4};
    case SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM: return {DkImageFormat_RGBA_BC1, 8, 4};
    case SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB: return {DkImageFormat_RGBA_BC1_sRGB, 8, 4};
    case SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM: return {DkImageFormat_RGBA_BC2, 16, 4};
    case SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM_SRGB: return {DkImageFormat_RGBA_BC2_sRGB, 16, 4};
    case SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM: return {DkImageFormat_RGBA_BC3, 16, 4};
    case SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM_SRGB: return {DkImageFormat_RGBA_BC3_sRGB, 16, 4};
    case SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM: return {DkImageFormat_R_BC4_Unorm, 8, 4};
    case SDL_GPU_TEXTUREFORMAT_BC5_RG_UNORM: return {DkImageFormat_RG_BC5_Unorm, 16, 4};
    case SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM: return {DkImageFormat_RGBA_BC7_Unorm, 16, 4};
    case SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB: return {DkImageFormat_RGBA_BC7_Unorm_sRGB, 16, 4};
    case SDL_GPU_TEXTUREFORMAT_D16_UNORM: return {DkImageFormat_Z16, 2, 1, true, false};
    case SDL_GPU_TEXTUREFORMAT_D24_UNORM: return {DkImageFormat_Z24X8, 4, 1, true, false};
    case SDL_GPU_TEXTUREFORMAT_D32_FLOAT: return {DkImageFormat_ZF32, 4, 1, true, false};
    case SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT: return {DkImageFormat_Z24S8, 4, 1, true, true};
    case SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT: return {DkImageFormat_ZF32_X24S8, 8, 1, true, true};
    default: return {};
    }
}

// Tightly packed bytes of a w x h region (BCn: whole 4x4 blocks).
constexpr uint64_t region_bytes(const FormatInfo& f, uint32_t w, uint32_t h) {
    if (f.block_dim > 1) {
        const uint64_t bw = (w + f.block_dim - 1) / f.block_dim;
        const uint64_t bh = (h + f.block_dim - 1) / f.block_dim;
        return bw * bh * f.block_bytes;
    }
    return uint64_t{w} * h * f.block_bytes;
}
// Bytes of one row of blocks (the DkCopyBuf rowLength).
constexpr uint32_t row_bytes(const FormatInfo& f, uint32_t w) {
    return f.block_dim > 1 ? (w + f.block_dim - 1) / f.block_dim * f.block_bytes : w * f.block_bytes;
}
constexpr uint32_t row_count(const FormatInfo& f, uint32_t h) {
    return f.block_dim > 1 ? (h + f.block_dim - 1) / f.block_dim : h;
}

constexpr DkCompareOp compare(SDL_GPUCompareOp op) {
    switch (op) {
    case SDL_GPU_COMPAREOP_NEVER: return DkCompareOp_Never;
    case SDL_GPU_COMPAREOP_LESS: return DkCompareOp_Less;
    case SDL_GPU_COMPAREOP_EQUAL: return DkCompareOp_Equal;
    case SDL_GPU_COMPAREOP_LESS_OR_EQUAL: return DkCompareOp_Lequal;
    case SDL_GPU_COMPAREOP_GREATER: return DkCompareOp_Greater;
    case SDL_GPU_COMPAREOP_NOT_EQUAL: return DkCompareOp_NotEqual;
    case SDL_GPU_COMPAREOP_GREATER_OR_EQUAL: return DkCompareOp_Gequal;
    case SDL_GPU_COMPAREOP_ALWAYS: return DkCompareOp_Always;
    default: return DkCompareOp_Always;
    }
}

constexpr DkStencilOp stencil(SDL_GPUStencilOp op) {
    switch (op) {
    case SDL_GPU_STENCILOP_KEEP: return DkStencilOp_Keep;
    case SDL_GPU_STENCILOP_ZERO: return DkStencilOp_Zero;
    case SDL_GPU_STENCILOP_REPLACE: return DkStencilOp_Replace;
    case SDL_GPU_STENCILOP_INCREMENT_AND_CLAMP: return DkStencilOp_Incr;
    case SDL_GPU_STENCILOP_DECREMENT_AND_CLAMP: return DkStencilOp_Decr;
    case SDL_GPU_STENCILOP_INVERT: return DkStencilOp_Invert;
    case SDL_GPU_STENCILOP_INCREMENT_AND_WRAP: return DkStencilOp_IncrWrap;
    case SDL_GPU_STENCILOP_DECREMENT_AND_WRAP: return DkStencilOp_DecrWrap;
    default: return DkStencilOp_Keep;
    }
}

constexpr DkBlendFactor blend_factor(SDL_GPUBlendFactor f) {
    switch (f) {
    case SDL_GPU_BLENDFACTOR_ZERO: return DkBlendFactor_Zero;
    case SDL_GPU_BLENDFACTOR_ONE: return DkBlendFactor_One;
    case SDL_GPU_BLENDFACTOR_SRC_COLOR: return DkBlendFactor_SrcColor;
    case SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR: return DkBlendFactor_InvSrcColor;
    case SDL_GPU_BLENDFACTOR_DST_COLOR: return DkBlendFactor_DstColor;
    case SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR: return DkBlendFactor_InvDstColor;
    case SDL_GPU_BLENDFACTOR_SRC_ALPHA: return DkBlendFactor_SrcAlpha;
    case SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA: return DkBlendFactor_InvSrcAlpha;
    case SDL_GPU_BLENDFACTOR_DST_ALPHA: return DkBlendFactor_DstAlpha;
    case SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA: return DkBlendFactor_InvDstAlpha;
    case SDL_GPU_BLENDFACTOR_CONSTANT_COLOR: return DkBlendFactor_ConstColor;
    case SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR: return DkBlendFactor_InvConstColor;
    case SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE: return DkBlendFactor_SrcAlphaSaturate;
    default: return DkBlendFactor_One;
    }
}

constexpr DkBlendOp blend_op(SDL_GPUBlendOp op) {
    switch (op) {
    case SDL_GPU_BLENDOP_ADD: return DkBlendOp_Add;
    case SDL_GPU_BLENDOP_SUBTRACT: return DkBlendOp_Sub;
    case SDL_GPU_BLENDOP_REVERSE_SUBTRACT: return DkBlendOp_RevSub;
    case SDL_GPU_BLENDOP_MIN: return DkBlendOp_Min;
    case SDL_GPU_BLENDOP_MAX: return DkBlendOp_Max;
    default: return DkBlendOp_Add;
    }
}

// SDL_GPUColorComponentFlags (R=1,G=2,B=4,A=8) has the same bit order as DkColorMask.
constexpr uint32_t color_mask(const SDL_GPUColorTargetBlendState& b) {
    return b.enable_color_write_mask ? (b.color_write_mask & 0xFu) : uint32_t{DkColorMask_RGBA};
}

// Opt-in tolerance for masked LEQUAL prepasses whose following colour
// shaders recompute the same geometry with different floating-point rounding.
// Do not change a guest bias, EQUAL comparisons, or depth-only shadow maps.
inline bool masked_prepass(const SDL_GPUGraphicsPipelineCreateInfo& info) {
    const auto& z = info.depth_stencil_state;
    const auto& t = info.target_info;
    if (!t.has_depth_stencil_target || info.rasterizer_state.enable_depth_bias ||
        !z.enable_depth_test || !z.enable_depth_write || !z.enable_stencil_test ||
        z.compare_op != SDL_GPU_COMPAREOP_LESS_OR_EQUAL ||
        !t.num_color_targets || !t.color_target_descriptions) return false;
    for (Uint32 i = 0; i < t.num_color_targets; ++i)
        if (color_mask(t.color_target_descriptions[i].blend_state)) return false;
    return true;
}

constexpr DkBlendState blend_state(const SDL_GPUColorTargetBlendState& b) {
    DkBlendState s{};
    s.colorBlendOp = blend_op(b.color_blend_op);
    s.srcColorBlendFactor = blend_factor(b.src_color_blendfactor);
    s.dstColorBlendFactor = blend_factor(b.dst_color_blendfactor);
    s.alphaBlendOp = blend_op(b.alpha_blend_op);
    s.srcAlphaBlendFactor = blend_factor(b.src_alpha_blendfactor);
    s.dstAlphaBlendFactor = blend_factor(b.dst_alpha_blendfactor);
    return s;
}

constexpr DkFace cull(SDL_GPUCullMode m) {
    switch (m) {
    case SDL_GPU_CULLMODE_FRONT: return DkFace_Front;
    case SDL_GPU_CULLMODE_BACK: return DkFace_Back;
    default: return DkFace_None;
    }
}

// deko3d keeps the OpenGL/SDL facing rule (winding seen with NDC +Y up). invert=1 flips it (diagnostic).
constexpr DkFrontFace front_face(SDL_GPUFrontFace f, bool invert = false) {
    const bool ccw = f == SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    return (ccw != invert) ? DkFrontFace_CCW : DkFrontFace_CW;
}

constexpr DkPrimitive primitive(SDL_GPUPrimitiveType p) {
    switch (p) {
    case SDL_GPU_PRIMITIVETYPE_TRIANGLELIST: return DkPrimitive_Triangles;
    case SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP: return DkPrimitive_TriangleStrip;
    case SDL_GPU_PRIMITIVETYPE_LINELIST: return DkPrimitive_Lines;
    case SDL_GPU_PRIMITIVETYPE_LINESTRIP: return DkPrimitive_LineStrip;
    case SDL_GPU_PRIMITIVETYPE_POINTLIST: return DkPrimitive_Points;
    default: return DkPrimitive_Triangles;
    }
}

struct VtxFormat {
    DkVtxAttribSize size{DkVtxAttribSize_1x32};
    DkVtxAttribType type{DkVtxAttribType_None};
    uint8_t bytes{0};
};

constexpr VtxFormat vertex_format(SDL_GPUVertexElementFormat f) {
    switch (f) {
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT: return {DkVtxAttribSize_1x32, DkVtxAttribType_Float, 4};
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2: return {DkVtxAttribSize_2x32, DkVtxAttribType_Float, 8};
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3: return {DkVtxAttribSize_3x32, DkVtxAttribType_Float, 12};
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4: return {DkVtxAttribSize_4x32, DkVtxAttribType_Float, 16};
    case SDL_GPU_VERTEXELEMENTFORMAT_INT: return {DkVtxAttribSize_1x32, DkVtxAttribType_Sint, 4};
    case SDL_GPU_VERTEXELEMENTFORMAT_INT2: return {DkVtxAttribSize_2x32, DkVtxAttribType_Sint, 8};
    case SDL_GPU_VERTEXELEMENTFORMAT_INT3: return {DkVtxAttribSize_3x32, DkVtxAttribType_Sint, 12};
    case SDL_GPU_VERTEXELEMENTFORMAT_INT4: return {DkVtxAttribSize_4x32, DkVtxAttribType_Sint, 16};
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT: return {DkVtxAttribSize_1x32, DkVtxAttribType_Uint, 4};
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT2: return {DkVtxAttribSize_2x32, DkVtxAttribType_Uint, 8};
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT3: return {DkVtxAttribSize_3x32, DkVtxAttribType_Uint, 12};
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT4: return {DkVtxAttribSize_4x32, DkVtxAttribType_Uint, 16};
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM: return {DkVtxAttribSize_4x8, DkVtxAttribType_Unorm, 4};
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE4_NORM: return {DkVtxAttribSize_4x8, DkVtxAttribType_Snorm, 4};
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4: return {DkVtxAttribSize_4x8, DkVtxAttribType_Uint, 4};
    case SDL_GPU_VERTEXELEMENTFORMAT_HALF2: return {DkVtxAttribSize_2x16, DkVtxAttribType_Float, 4};
    case SDL_GPU_VERTEXELEMENTFORMAT_HALF4: return {DkVtxAttribSize_4x16, DkVtxAttribType_Float, 8};
    default: return {};
    }
}

constexpr DkWrapMode wrap(SDL_GPUSamplerAddressMode m) {
    switch (m) {
    case SDL_GPU_SAMPLERADDRESSMODE_REPEAT: return DkWrapMode_Repeat;
    case SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT: return DkWrapMode_MirroredRepeat;
    case SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE: return DkWrapMode_ClampToEdge;
    default: return DkWrapMode_Repeat;
    }
}

constexpr DkFilter filter(SDL_GPUFilter f) {
    return f == SDL_GPU_FILTER_LINEAR ? DkFilter_Linear : DkFilter_Nearest;
}

constexpr DkMipFilter mip_filter(SDL_GPUSamplerMipmapMode m) {
    return m == SDL_GPU_SAMPLERMIPMAPMODE_LINEAR ? DkMipFilter_Linear : DkMipFilter_Nearest;
}

constexpr DkSampler sampler(const SDL_GPUSamplerCreateInfo& info) {
    DkSampler s{};
    s.minFilter = filter(info.min_filter);
    s.magFilter = filter(info.mag_filter);
    s.mipFilter = mip_filter(info.mipmap_mode);
    s.wrapMode[0] = wrap(info.address_mode_u);
    s.wrapMode[1] = wrap(info.address_mode_v);
    s.wrapMode[2] = wrap(info.address_mode_w);
    s.lodClampMin = info.min_lod;
    // SDL: max_lod 0 with min 0 is a valid "level 0 only" clamp; SDL's backends pass it through as-is.
    s.lodClampMax = info.max_lod;
    s.lodBias = info.mip_lod_bias;
    s.lodSnap = 0.0f;
    s.compareEnable = info.enable_compare;
    s.compareOp = compare(info.compare_op);
    s.maxAnisotropy = info.enable_anisotropy ? (info.max_anisotropy < 1.0f ? 1.0f : info.max_anisotropy) : 1.0f;
    s.reductionMode = DkSamplerReduction_WeightedAverage;
    return s;
}

constexpr DkImageType image_type(SDL_GPUTextureType t) {
    switch (t) {
    case SDL_GPU_TEXTURETYPE_2D: return DkImageType_2D;
    case SDL_GPU_TEXTURETYPE_2D_ARRAY: return DkImageType_2DArray;
    case SDL_GPU_TEXTURETYPE_3D: return DkImageType_3D;
    case SDL_GPU_TEXTURETYPE_CUBE: return DkImageType_Cubemap;
    case SDL_GPU_TEXTURETYPE_CUBE_ARRAY: return DkImageType_CubemapArray;
    default: return DkImageType_2D;
    }
}

// SDL_GPU viewport (top-left origin, NDC +Y up, like Metal/D3D) -> deko3d. deko3d's default device flags
// (OriginUpperLeft + YAxisPointsUp) already map NDC +Y to the top row, so the rectangle passes through.
constexpr DkViewport viewport(const SDL_GPUViewport& v) {
    return DkViewport{v.x, v.y, v.w, v.h, v.min_depth, v.max_depth};
}

// DKSH file name of a shader's code bytes (nx/code_hash.h).
constexpr uint64_t code_hash(std::span<const uint8_t> code) { return fnv1a64(code); }
using nwii::nx::hex16;

// Best-fit range allocator over one arena (offsets only; the shim backs arenas with DkMemBlocks).
// nxm4: best fit (smallest free range that fits) keeps big holes for big images; first fit split them up.
class RangeAllocator {
public:
    explicit RangeAllocator(uint64_t size = 0) { reset(size); }
    void reset(uint64_t size) {
        size_ = size;
        free_count_ = 0;
        used_ = 0;
        if (size) push_free(0, size);
    }
    // Returns UINT64_MAX when no range fits.
    uint64_t allocate(uint64_t bytes, uint64_t align) {
        if (bytes == 0) bytes = 1;
        size_t best = free_count_;
        uint64_t best_size = UINT64_MAX;
        for (size_t i = 0; i < free_count_; ++i) {
            const uint64_t start = (free_[i].offset + align - 1) / align * align;
            const uint64_t end = free_[i].offset + free_[i].size;
            if (start + bytes > end || free_[i].size >= best_size) continue;
            best = i;
            best_size = free_[i].size;
        }
        if (best == free_count_) return UINT64_MAX;
        const Range r = free_[best];
        const uint64_t start = (r.offset + align - 1) / align * align;
        const uint64_t end = r.offset + r.size;
        erase(best);
        if (start > r.offset) push_free(r.offset, start - r.offset);
        if (start + bytes < end) push_free(start + bytes, end - (start + bytes));
        used_ += bytes;
        return start;
    }
    void release(uint64_t offset, uint64_t bytes) {
        if (bytes == 0) bytes = 1;
        used_ -= bytes;
        push_free(offset, bytes);
        coalesce();
    }
    uint64_t used() const { return used_; }
    uint64_t size() const { return size_; }
    size_t free_ranges() const { return free_count_; }

private:
    struct Range {
        uint64_t offset, size;
    };
    void push_free(uint64_t offset, uint64_t size) {
        if (free_count_ == cap_) grow();
        free_[free_count_++] = Range{offset, size};
    }
    void erase(size_t i) {
        free_[i] = free_[free_count_ - 1];
        --free_count_;
    }
    void coalesce() {
        // insertion sort by offset (lists stay short), then merge neighbours
        for (size_t i = 1; i < free_count_; ++i) {
            Range k = free_[i];
            size_t j = i;
            while (j > 0 && free_[j - 1].offset > k.offset) {
                free_[j] = free_[j - 1];
                --j;
            }
            free_[j] = k;
        }
        size_t w = 0;
        for (size_t i = 0; i < free_count_; ++i) {
            if (w > 0 && free_[w - 1].offset + free_[w - 1].size == free_[i].offset) {
                free_[w - 1].size += free_[i].size;
            } else {
                free_[w++] = free_[i];
            }
        }
        free_count_ = w;
    }
    void grow() {
        const size_t cap = cap_ ? cap_ * 2 : 16;
        Range* n = new Range[cap];
        for (size_t i = 0; i < free_count_; ++i) n[i] = free_[i];
        delete[] free_;
        free_ = n;
        cap_ = cap;
    }

public:
    ~RangeAllocator() { delete[] free_; }
    RangeAllocator(const RangeAllocator&) = delete;
    RangeAllocator& operator=(const RangeAllocator&) = delete;

private:
    Range* free_{nullptr};
    size_t free_count_{0};
    size_t cap_{0};
    uint64_t size_{0};
    uint64_t used_{0};
};

}  // namespace nwii::nx::dkmap
