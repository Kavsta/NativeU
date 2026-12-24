// nxm2: SDL_GPU -> deko3d translation tables (nx/dk_map.h) on synthetic values: formats + copy sizes, blend
// (separate alpha dst factor kept), depth/stencil, vertex formats, sampler, the DKSH name hash, the range
// allocator the shim's memory pools use.
#include "nx/dk_map.h"

#include <cstdio>
#include <cstring>
#include <vector>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

using namespace nwii::nx::dkmap;

int main() {
    {
        SDL_GPUGraphicsPipelineCreateInfo info{};
        SDL_GPUColorTargetDescription colors[2]{};
        auto& z = info.depth_stencil_state;
        auto& t = info.target_info;
        z.enable_depth_test = z.enable_depth_write = z.enable_stencil_test = true;
        z.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        t.has_depth_stencil_target = true;
        t.color_target_descriptions = colors;
        CHECK(!masked_prepass(info));
        t.num_color_targets = 2;
        colors[0].blend_state.enable_color_write_mask = true;
        CHECK(!masked_prepass(info));
        colors[1].blend_state.enable_color_write_mask = true;
        CHECK(masked_prepass(info));
        colors[1].blend_state.color_write_mask = SDL_GPU_COLORCOMPONENT_R;
        CHECK(!masked_prepass(info));
        colors[1].blend_state.color_write_mask = 0;
        z.compare_op = SDL_GPU_COMPAREOP_EQUAL;
        CHECK(!masked_prepass(info));
        z.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        info.rasterizer_state.enable_depth_bias = true;
        CHECK(!masked_prepass(info));
        info.rasterizer_state.enable_depth_bias = false;
        z.enable_depth_write = false;
        CHECK(!masked_prepass(info));
    }
    // formats used by the NativeU renderer (wiiu_gpu.h sdl_format / depth candidates)
    CHECK(format(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM).dk == DkImageFormat_RGBA8_Unorm);
    CHECK(format(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB).dk == DkImageFormat_RGBA8_Unorm_sRGB);
    CHECK(format(SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT).dk == DkImageFormat_RG11B10_Float);
    CHECK(format(SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM).dk == DkImageFormat_RGB10A2_Unorm);
    CHECK(format(SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT).dk == DkImageFormat_ZF32_X24S8);
    CHECK(format(SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT).depth && format(SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT).stencil);
    CHECK(format(SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT).dk == DkImageFormat_Z24S8);
    CHECK(!format(SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT).depth);
    CHECK(format(SDL_GPU_TEXTUREFORMAT_ASTC_4x4_UNORM).dk == DkImageFormat_None);  // unsupported -> None
    const int used[] = {SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM, SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM,
                        SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM, SDL_GPU_TEXTUREFORMAT_BC5_RG_UNORM,
                        SDL_GPU_TEXTUREFORMAT_R16_FLOAT, SDL_GPU_TEXTUREFORMAT_R16_UNORM,
                        SDL_GPU_TEXTUREFORMAT_R16G16_UNORM, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
                        SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM, SDL_GPU_TEXTUREFORMAT_R32_FLOAT,
                        SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT, SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT,
                        SDL_GPU_TEXTUREFORMAT_R8_SNORM, SDL_GPU_TEXTUREFORMAT_R8_UNORM,
                        SDL_GPU_TEXTUREFORMAT_R8G8_SNORM, SDL_GPU_TEXTUREFORMAT_R8G8_UNORM,
                        SDL_GPU_TEXTUREFORMAT_R8G8B8A8_SNORM, SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB,
                        SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM_SRGB};
    for (int f : used) CHECK(format(SDL_GPUTextureFormat(f)).dk != DkImageFormat_None);

    // copy sizes: plain texels and BCn blocks (partial blocks round up)
    const auto rgba = format(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    CHECK(region_bytes(rgba, 1280, 720) == 1280ull * 720 * 4);
    CHECK(row_bytes(rgba, 1280) == 5120 && row_count(rgba, 720) == 720);
    const auto bc1 = format(SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM);
    CHECK(bc1.block_dim == 4 && bc1.block_bytes == 8);
    CHECK(region_bytes(bc1, 6, 6) == 4 * 8);   // 2x2 blocks
    CHECK(row_bytes(bc1, 6) == 16 && row_count(bc1, 6) == 2);
    const auto bc3 = format(SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM);
    CHECK(region_bytes(bc3, 4, 4) == 16 && region_bytes(bc3, 1, 1) == 16);
    CHECK(region_bytes(format(SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT), 2, 2) == 32);

    // blend: the alpha dst factor is its own (the stock deko3d 0.5 bug wrote the colour one)
    SDL_GPUColorTargetBlendState b{};
    b.enable_blend = true;
    b.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    b.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    b.color_blend_op = SDL_GPU_BLENDOP_ADD;
    b.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    b.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    b.alpha_blend_op = SDL_GPU_BLENDOP_MAX;
    const DkBlendState s = blend_state(b);
    CHECK(s.srcColorBlendFactor == DkBlendFactor_SrcAlpha);
    CHECK(s.dstColorBlendFactor == DkBlendFactor_InvSrcAlpha);
    CHECK(s.srcAlphaBlendFactor == DkBlendFactor_One);
    CHECK(s.dstAlphaBlendFactor == DkBlendFactor_Zero);
    CHECK(s.colorBlendOp == DkBlendOp_Add && s.alphaBlendOp == DkBlendOp_Max);
    CHECK(blend_factor(SDL_GPU_BLENDFACTOR_CONSTANT_COLOR) == DkBlendFactor_ConstColor);
    CHECK(blend_factor(SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR) == DkBlendFactor_InvConstColor);
    CHECK(blend_factor(SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE) == DkBlendFactor_SrcAlphaSaturate);
    CHECK(blend_op(SDL_GPU_BLENDOP_REVERSE_SUBTRACT) == DkBlendOp_RevSub);
    // write mask: R|B only, and "no mask" = all four
    b.enable_color_write_mask = true;
    b.color_write_mask = SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_B;
    CHECK(color_mask(b) == (DkColorMask_R | DkColorMask_B));
    b.enable_color_write_mask = false;
    CHECK(color_mask(b) == DkColorMask_RGBA);

    // depth / stencil / raster
    CHECK(compare(SDL_GPU_COMPAREOP_LESS_OR_EQUAL) == DkCompareOp_Lequal);
    CHECK(compare(SDL_GPU_COMPAREOP_GREATER_OR_EQUAL) == DkCompareOp_Gequal);
    CHECK(compare(SDL_GPU_COMPAREOP_NEVER) == DkCompareOp_Never);
    CHECK(stencil(SDL_GPU_STENCILOP_INCREMENT_AND_WRAP) == DkStencilOp_IncrWrap);
    CHECK(stencil(SDL_GPU_STENCILOP_DECREMENT_AND_CLAMP) == DkStencilOp_Decr);
    CHECK(cull(SDL_GPU_CULLMODE_NONE) == DkFace_None && cull(SDL_GPU_CULLMODE_BACK) == DkFace_Back);
    CHECK(front_face(SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE) == DkFrontFace_CCW);
    CHECK(front_face(SDL_GPU_FRONTFACE_CLOCKWISE) == DkFrontFace_CW);
    CHECK(front_face(SDL_GPU_FRONTFACE_CLOCKWISE, true) == DkFrontFace_CCW);
    CHECK(primitive(SDL_GPU_PRIMITIVETYPE_LINELIST) == DkPrimitive_Lines);
    CHECK(primitive(SDL_GPU_PRIMITIVETYPE_TRIANGLELIST) == DkPrimitive_Triangles);

    // vertex formats (the renderer feeds decoded float streams)
    CHECK(vertex_format(SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4).size == DkVtxAttribSize_4x32);
    CHECK(vertex_format(SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3).bytes == 12);
    CHECK(vertex_format(SDL_GPU_VERTEXELEMENTFORMAT_FLOAT).type == DkVtxAttribType_Float);
    CHECK(vertex_format(SDL_GPU_VERTEXELEMENTFORMAT_INVALID).type == DkVtxAttribType_None);

    // sampler
    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = SDL_GPU_FILTER_LINEAR;
    si.mag_filter = SDL_GPU_FILTER_NEAREST;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    si.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    si.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT;
    si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    si.max_lod = 8.0f;
    si.enable_compare = true;
    si.compare_op = SDL_GPU_COMPAREOP_LESS;
    const DkSampler ds = sampler(si);
    CHECK(ds.minFilter == DkFilter_Linear && ds.magFilter == DkFilter_Nearest && ds.mipFilter == DkMipFilter_Nearest);
    CHECK(ds.wrapMode[0] == DkWrapMode_ClampToEdge && ds.wrapMode[1] == DkWrapMode_MirroredRepeat &&
          ds.wrapMode[2] == DkWrapMode_Repeat);
    CHECK(ds.lodClampMax == 8.0f && ds.compareEnable && ds.compareOp == DkCompareOp_Less);
    CHECK(ds.maxAnisotropy == 1.0f);

    // viewport: SDL top-left rectangle passes through (device flags carry the Y convention)
    const DkViewport vp = viewport(SDL_GPUViewport{10, 20, 640, 360, 0.0f, 1.0f});
    CHECK(vp.x == 10 && vp.y == 20 && vp.width == 640 && vp.height == 360 && vp.near == 0.0f && vp.far == 1.0f);
    CHECK(image_type(SDL_GPU_TEXTURETYPE_2D_ARRAY) == DkImageType_2DArray);
    CHECK(image_type(SDL_GPU_TEXTURETYPE_3D) == DkImageType_3D);

    // DKSH name hash: FNV-1a 64 (known vectors), and hex form
    CHECK(code_hash({}) == 0xcbf29ce484222325ull);
    const uint8_t a[1] = {'a'};
    CHECK(code_hash(a) == 0xaf63dc4c8601ec8cull);
    char hex[17];
    hex16(0x0123456789abcdefull, hex);
    CHECK(std::strcmp(hex, "0123456789abcdef") == 0);

    // range allocator: alignment, reuse after release, coalescing back to one range
    RangeAllocator r(4096);
    const uint64_t x = r.allocate(100, 256), y = r.allocate(100, 256), z = r.allocate(1000, 1024);
    CHECK(x == 0 && y == 256 && z == 1024);
    CHECK(r.allocate(4096, 1) == UINT64_MAX);
    r.release(y, 100);
    CHECK(r.allocate(64, 64) == 128);  // first fit inside the gap after x
    r.release(128, 64);
    r.release(x, 100);
    r.release(z, 1000);
    CHECK(r.used() == 0 && r.free_ranges() == 1);
    CHECK(r.allocate(4096, 4096) == 0);

    // best fit: a small request takes the smallest hole that fits, the big hole stays whole
    RangeAllocator bf(10000);
    const uint64_t a0 = bf.allocate(1000, 1), a1 = bf.allocate(100, 1), a2 = bf.allocate(2000, 1), a3 = bf.allocate(100, 1);
    CHECK(a0 == 0 && a1 == 1000 && a2 == 1100 && a3 == 3100);
    bf.release(a0, 1000);  // hole 1000 at 0
    bf.release(a2, 2000);  // hole [1100,3100) = 2000 (not adjacent to a0's hole: a1 still live)
    CHECK(bf.allocate(900, 1) == 0);      // the 1000 hole, not the 2000 one nor the 6800 tail
    CHECK(bf.allocate(1900, 1) == 1100);  // then the 2000 hole
    CHECK(bf.allocate(5000, 1) == 3200);  // the tail

    if (g_failures == 0) std::printf("nx_dk_map_test: all passed\n");
    return g_failures == 0 ? 0 : 1;
}
