#include "runtime/gx2_mrt.h"
#include "test_support.h"

namespace {
using namespace nwii::runtime;

void test_prewarm_attachment_formats() {
    constexpr uint64_t recorded = 0x0500000000d6b6edULL;
    constexpr uint64_t live = 0x0500000000d0000dULL;
    constexpr uint32_t masks = 0x8000f000u;
    const auto expected = unpack_host_format_pack(live);
    test::require(prewarm_target_formats(recorded, masks) == expected,
                  "older MRT records use RGBA8 placeholders for the three masked slots");
    test::require(prewarm_target_formats(live, masks) == expected,
                  "already canonical attachments stay unchanged");
    for (uint32_t mask : {0u, 0x8000ffffu, 0x80001234u}) {
        test::require(prewarm_target_formats(recorded, mask) == unpack_host_format_pack(recorded),
                      "legacy and writable attachments retain their recorded formats");
    }
    test::require(prewarm_target_formats(0, masks).empty() &&
                      prewarm_target_formats(13, masks) == unpack_host_format_pack(13),
                  "single attachment and legacy RGBA8 keys stay unchanged");
}

void test_masked_blend_equivalence() {
    const std::array<uint32_t, 7> original{
        0xc1010101, 0xc0000001, 0xc5040504, 0xc5040504, 0x123, 0x456, 0x789};
    auto a = original;
    auto b = original;
    b[0] = 0xc5040504;
    b[1] = 0xc1010101;
    normalize_mrt_blend(a, 0x8000f000u, 5);
    normalize_mrt_blend(b, 0x8000f000u, 5);
    test::require(a == b && a[3] == original[3], "masked blend registers share a pipeline");
    test::require(a[4] == original[4] && a[5] == original[5] && a[6] == original[6],
                  "unattached words carry polygon offset");
    a = original;
    normalize_mrt_blend(a, 0, 5);
    test::require(a == original, "no normalization without explicit per-target masks");
    normalize_mrt_blend(a, 0x80001234u, 5);
    test::require(a == original, "partial write masks keep their blend state");
}

void test_component_map_is_captured_per_sampled_view() {
    std::array<uint32_t, 16> maps;
    maps.fill(0x00010203u);
    // Two slots bound from the same temporary descriptor, each with its
    // own view. Keep their swizzles even after the descriptor is rewritten.
    uint32_t selector = 0x01020300u;
    unsigned reads = 0;
    auto read = [&] { ++reads; return selector; };
    capture_rt_component_map(maps, 4, TexSource::rt_bind, read);
    selector = 0x00010405u;
    capture_rt_component_map(maps, 6, TexSource::rt_gpucopy, read);
    selector = 0x00040405u;
    capture_rt_component_map(maps, 15, TexSource::depth_gpu, read);
    selector = 0;
    capture_rt_component_map(maps, 16, TexSource::rt_bind, read);
    for (auto source : {TexSource::static_upload, TexSource::rt_cpucopy,
                        TexSource::depth_ram_fallback, TexSource::null_texture}) {
        capture_rt_component_map(maps, 2, source, read);
    }
    test::require(maps[4] == 0x01020300u && maps[6] == 0x00010405u &&
                  maps[15] == 0x00040405u, "per-view GPU sample component maps");
    test::require(maps[2] == 0x00010203u && reads == 3,
                  "skip CPU-swizzled, absent and out-of-range slots");
}

void test_stale_targets_do_not_limit_pass() {
    test::require(use_active_mrt(nullptr, true, true), "filter attachments by default");
    test::require(!use_active_mrt(nullptr, false, true) &&
                  !use_active_mrt(nullptr, true, false), "legacy paths unchanged");
    test::require(!use_active_mrt("0", true, true) && use_active_mrt("1", false, false),
                  "explicit overrides take precedence");
    // Switching from a six-output pass to a larger one, slots 1..5
    // remain bound to 32x32 textures but only slot 0 receives RGB.
    const auto prior = plan_mrt(0x3f, 0x3f, 0x00777777u);
    const auto next = plan_mrt(0x3f, 0x01, 0x00000007u);
    test::require(prior.count == 6 && next.count == 1 && next.active == 1 &&
                  next.write_mask[0] == 7, "drop stale attachments and retain RGB");
}

void test_active_mask_is_the_three_way_intersection() {
    // bound 0,1,2; shader exports 0,1,2; every nibble non-zero
    test::require(active_color_mask(0x07, 0x07, 0xFFFFFFFFu) == 0x07, "all active");
    // stale slot: buffer 1 and 2 still bound, shader exports only colour 0
    test::require(active_color_mask(0x07, 0x01, 0xFFFFFFFFu) == 0x01,
                  "stale bound slots are not active");
    // zero nibble disables target 1 even though it is bound and exported
    test::require(active_color_mask(0x07, 0x07, 0xFFFFFF0Fu) == 0x05,
                  "zero nibble disables a target");
    test::require(active_color_mask(0x07, 0x07, 0x00000111u) == 0x07, "nibbles 1");
    test::require(active_color_mask(0x07, 0x07, 0x00000101u) == 0x05, "target 1 masked");
    test::require(active_color_mask(0x00, 0xFF, 0xFFFFFFFFu) == 0, "nothing bound");
    test::require(active_color_mask(0xFF, 0x00, 0xFFFFFFFFu) == 0, "shader exports nothing");
    test::require(active_color_mask(0x81, 0x81, 0xF000000Fu) == 0x81, "target 7");
}

void test_color_control_can_disable_all_color_writes() {
    test::require(!gx2_color_writes_enabled(0x00CC0010u),
                  "DISABLE suppresses color even when the target mask permits writes");
    test::require(gx2_color_writes_enabled(0x00CCFF00u),
                  "ordinary color control permits writes");
    test::require(gx2_color_writes_enabled(0x00CC0030u),
                  "other special operations do not decode as DISABLE");
}

void test_write_mask_per_target() {
    // trace values seen on the title: tm=FFFFF111, tm=FFFFFFF3
    test::require(target_write_mask(0xFFFFF111u, 0) == 1, "t0 nibble");
    test::require(target_write_mask(0xFFFFF111u, 2) == 1, "t2 nibble");
    test::require(target_write_mask(0xFFFFF111u, 3) == 0xF, "t3 nibble");
    test::require(target_write_mask(0xFFFFFFF3u, 0) == 3, "t0 = RG");
    test::require(target_write_mask(0xFFFFFFFFu, 8) == 0, "out of range");
}

void test_plan_drops_trailing_and_masks_holes() {
    // shader exports colour 0 only, slots 1,2 stale: single attachment
    auto plan = plan_mrt(0x07, 0x01, 0xFFFFFFFFu);
    test::require(plan.count == 1 && plan.active == 0x01 && plan.write_mask[0] == 0xF,
                  "colour-0 shader -> one attachment");
    // G-buffer pass 0,1,2
    plan = plan_mrt(0x07, 0x07, 0xFFFFF111u);
    test::require(plan.count == 3 && plan.write_mask[0] == 1 &&
                      plan.write_mask[1] == 1 && plan.write_mask[2] == 1,
                  "G-buffer pass keeps three attachments");
    // exports 0 and 2 only: slot 1 kept as a hole with mask 0
    plan = plan_mrt(0x07, 0x05, 0xFFFFFFFFu);
    test::require(plan.count == 3 && plan.write_mask[1] == 0 &&
                      plan.write_mask[2] == 0xF,
                  "hole below the highest active target is write-masked");
    // depth-only draw: tm == 0
    plan = plan_mrt(0x07, 0x07, 0);
    test::require(plan.active == 0 && plan.count == 1 && plan.write_mask[0] == 0,
                  "target mask 0 -> depth-only attachment 0 with no writes");
    // shadow map pass: R32F bound at 0 only
    plan = plan_mrt(0x01, 0x01, 0xFFFFFFFFu);
    test::require(plan.count == 1, "shadow pass");
}

void test_pack_roundtrip() {
    const auto plan = plan_mrt(0x07, 0x07, 0xFFFFF731u);
    const uint32_t packed = pack_mrt_write_masks(plan);
    test::require((packed >> 31) == 1, "flag set");
    test::require(packed_write_mask(packed, 0xF, 0) == 0xF, "target 0 from raster key");
    test::require(packed_write_mask(packed, 0xF, 1) == 3, "t1");
    test::require(packed_write_mask(packed, 0xF, 2) == 7, "t2");
    test::require(packed_write_mask(0, 0x5, 3) == 5, "legacy: every target uses target 0");
}

void test_depth_sample_path() {
    // legacy behaviour: stale bound match -> RAM
    test::require(depth_sample_path(false, true, false, true) == DepthSamplePath::ram_upload,
                  "legacy stale match falls back to RAM");
    test::require(depth_sample_path(false, true, false, false) == DepthSamplePath::gpu_bind,
                  "legacy bind");
    // fixed
    test::require(depth_sample_path(true, true, false, true) == DepthSamplePath::gpu_bind,
                  "fix: stale legacy match is ignored");
    test::require(depth_sample_path(true, true, true, false) == DepthSamplePath::gpu_snapshot,
                  "fix: current attachment is snapshotted");
    test::require(depth_sample_path(true, false, false, false) == DepthSamplePath::ram_upload,
                  "fix: no GPU entry at all -> RAM upload is right");
    test::require(depth_sample_path(true, false, true, true) == DepthSamplePath::ram_upload,
                  "fix: no GPU entry -> RAM");
}

void test_depth_feedback() {
    constexpr uint32_t image = 0xE1535000;
    constexpr std::array<uint32_t, 2> tv{1280, 720}, pad{848, 480};
    test::require(!depth_feedback_matches(false, image, tv, image, tv) &&
                  !depth_feedback_matches(true, 0, tv, 0, tv) &&
                  !depth_feedback_matches(true, image, pad, image, tv) &&
                  !depth_feedback_matches(true, image, tv, image + 1024, tv),
                  "feedback selection ignores non-overlapping views and disabled mode");
    const bool exact = depth_feedback_matches(true, image, tv, image, tv);
    test::require(exact && !depth_entry_matches(exact, image, pad, pad, image, tv) &&
                  !depth_entry_matches(exact, image, tv, pad, image, tv) &&
                  depth_entry_matches(exact, image, tv, tv, image, tv),
                  "feedback selection rejects smaller descriptors and attachments");
    for (const bool last_bound : {false, true})
        test::require(depth_sample_path(exact, true, true, last_bound) ==
                          DepthSamplePath::gpu_snapshot,
                      "depth feedback snapshots even if the previous binding changed");
}

void test_depth_entry_match_and_copy() {
    constexpr std::array<uint32_t, 2> scene{1280, 720};
    constexpr std::array<uint32_t, 2> shadow{1024, 1024};
    constexpr std::array<uint32_t, 2> effects{512, 512};
    constexpr uint32_t image = 0xE1535000;
    test::require(depth_entry_matches(false, image, shadow, shadow, image, scene),
                  "legacy: address only");
    test::require(!depth_entry_matches(true, image, shadow, shadow, image, scene),
                  "different descriptor size is a different surface");
    test::require(!depth_entry_matches(true, image, scene, effects, image, scene),
                  "the smaller effects attachment cannot back the full-size scene");
    test::require(depth_entry_matches(true, image, scene, scene, image, scene),
                  "the full-size attachment backs the scene");
    test::require(!depth_entry_matches(true, image, scene, scene, image + 0x1000, scene),
                  "other address");
    test::require(depth_copy_possible(true, true, 1280, 720, 1280, 720, 0),
                  "copy possible");
    test::require(!depth_copy_possible(false, true, 1280, 720, 1280, 720, 0) &&
                      !depth_copy_possible(true, false, 1280, 720, 1280, 720, 0) &&
                      !depth_copy_possible(true, true, 1280, 720, 640, 360, 0) &&
                      !depth_copy_possible(true, true, 1280, 720, 1280, 720, 3),
                  "copy refused: gate, no source, size mismatch, sub-resource");
}

void test_vertex_int() {
    test::require(vertex_attr_is_int(true, 1) && !vertex_attr_is_int(true, 0) &&
                      !vertex_attr_is_int(true, 2) && !vertex_attr_is_int(false, 1),
                  "only NUM_FORMAT INT with the gate on delivers integer bits");
    test::require(!vtx_int_enabled(nullptr) && !vtx_int_enabled("0") && vtx_int_enabled("1"),
                  "gate parsing");
}

void test_misc() {
    test::require(!mrt_active_enabled(nullptr) && !mrt_active_enabled("0") &&
                      !mrt_active_enabled("") && mrt_active_enabled("1"),
                  "gate parsing");
    test::require(gx2_is_depth_format(0x11) && gx2_is_depth_format(0x811) &&
                      !gx2_is_depth_format(0x1A),
                  "depth format");
    test::require(tex_source_name(TexSource::depth_ram_fallback) ==
                      "depth-RAM-FALLBACK",
                  "source names");
}
void test_r16() {
    test::require(unorm16_to_8(0, 0) == 0 && unorm16_to_8(0xFF, 0xFF) == 255 &&
                      unorm16_to_8(0x80, 0x00) == 128 && unorm16_to_8(0x00, 0x80) == 0,
                  "unorm16 -> 8");
    test::require(!tex_r16_enabled(nullptr) && !tex_r16_enabled("0") && tex_r16_enabled("1"),
                  "tex_r16 gate");
    // asa-light: =2 reads the texel little-endian (GPU order); "1" and others stay big-endian
    test::require(tex_r16_enabled("2") && tex_r16_little("2") && !tex_r16_little("1") &&
                      !tex_r16_little(nullptr) && !tex_r16_little("") && !tex_r16_little("0") &&
                      !tex_r16_little("22") && !tex_r16_little("2 "),
                  "tex_r16 little gate");
    // bytes 0x34 0x12 at the texel: value 0x1234 little-endian (-> 18), 0x3412 big-endian (-> 52)
    test::require(r16_texel_to_8(0x34, 0x12, true) == unorm16_to_8(0x12, 0x34) &&
                      r16_texel_to_8(0x34, 0x12, true) == 18 &&
                      r16_texel_to_8(0x34, 0x12, false) == 52 &&
                      r16_texel_to_8(0x00, 0xFF, true) == 254 && r16_texel_to_8(0xFF, 0x00, true) == 1 &&
                      r16_texel_to_8(0xFF, 0x00, false) == 254 && r16_texel_to_8(0xFF, 0xFF, true) == 255,
                  "r16 texel byte order");
    // a smooth little-endian ramp stays monotonic when read little-endian (the ASA rings: big-endian sawtooth)
    {
        int previous = 256, rises_le = 0, rises_be = 0, prev_be = 256;
        for (uint32_t v = 65535; v >= 300; v -= 300) {
            const uint8_t b0 = static_cast<uint8_t>(v & 0xFF), b1 = static_cast<uint8_t>(v >> 8);
            const int le = r16_texel_to_8(b0, b1, true), be = r16_texel_to_8(b0, b1, false);
            rises_le += le > previous;
            rises_be += be > prev_be;
            previous = le;
            prev_be = be;
        }
        test::require(rises_le == 0 && rises_be > 20, "r16 ramp monotonic only little-endian");
    }
}
}  // namespace

void test_per_target_blend() {
    // harbour water draws (Cemu register values): five targets, enable mask FF
    const std::array<uint32_t, kMrtMaxTargets> water{
        0x20010504u, 0x01010101u, 0x00000001u, 0x00000000u, 0x20010504u, 0, 0, 0};
    const uint32_t cc = 0x00CCFF00u;
    const uint8_t set = 0x1F;
    const auto b0 = target_blend(cc, water, set, 0);
    const auto b1 = target_blend(cc, water, set, 1);
    const auto b3 = target_blend(cc, water, set, 3);
    test::require(b0.enabled && b0.word == 0x20010504u, "target 0 alpha blend");
    test::require(b1.enabled && b1.word == 0x01010101u, "target 1 additive");
    test::require(b3.enabled && b3.word == 0u, "target 3 writes zero");
    test::require(target_blend(cc, water, set, 4).word == 0x20010504u, "target 4 alpha");
    // blend disabled for every target
    test::require(!target_blend(0x00CC0000u, water, set, 1).enabled &&
                      !target_blend(0x00CC0000u, water, set, 0).enabled,
                  "cc 00CC0000: all off");
    // only target 0 enabled
    test::require(target_blend(0x00CC0100u, water, set, 0).enabled &&
                      !target_blend(0x00CC0100u, water, set, 1).enabled &&
                      !target_blend(0x00CC0100u, water, set, 4).enabled,
                  "cc 00CC0100: only target 0");
    // a target the game never wrote follows target 0
    test::require(target_blend(cc, water, 0x01, 2).word == 0x20010504u,
                  "unset target falls back to target 0");
    // separate-alpha bit survives the 30-bit mask, control bits 31/30 are dropped
    test::require(target_blend(cc, {0xE0010504u, 0, 0, 0, 0, 0, 0, 0}, 1, 0).word ==
                      0x20010504u,
                  "top bits masked");
    const auto packed = pack_mrt_blend(cc, water, set, 5);
    test::require(packed[0] == (0xC0000000u | 0x01010101u) && packed[2] == 0xC0000000u &&
                      packed[3] == (0xC0000000u | 0x20010504u) && packed[4] == 0 &&
                      packed[6] == 0,
                  "packed words of targets 1..4, 5..7 unattached");
    auto other = water;
    other[3] = 0x00010100u;  // only target 3 differs
    test::require(pack_mrt_blend(cc, other, set, 5) != packed,
                  "key differs when only target 3 differs");
    test::require(pack_mrt_blend(cc, water, set, 1) ==
                      std::array<uint32_t, 7>{},
                  "single attachment: key stays zero");
    test::require(unpack_target_blend(0, 0x80000001u) == 0x80000001u,
                  "packed 0 = legacy word");
    test::require(unpack_target_blend(packed[0], 0x80000001u) ==
                      (0x80000000u | 0x01010101u),
                  "packed word unpacks to bit31 + control");
    test::require(unpack_target_blend(0x40000000u | 0x01010101u, 7u) == 0x01010101u,
                  "per-target disabled keeps bit 31 clear");
}

// tphd-ingame NWIIU_ROP_BLEND: OR / AND logic ops as MAX / MIN blends.
void test_rop_blend_word() {
    static_assert(rop3_of(0x00CC0000u) == kRop3Copy && rop3_of(0x00EE0000u) == kRop3Or);
    const uint32_t or_word = rop_blend_word(0x00EE0000u, 0);
    test::require((or_word & 0x80000000u) != 0 && (or_word & 0x1Fu) == 1 &&
                      ((or_word >> 5) & 7u) == 3 && ((or_word >> 8) & 0x1Fu) == 1 &&
                      ((or_word >> 29) & 1u) == 0,
                  "OR: blending on, ONE/ONE, MAX, alpha follows colour");
    const uint32_t and_word = rop_blend_word(0x00880000u, 0);
    test::require((and_word & 0x80000000u) != 0 && ((and_word >> 5) & 7u) == 2,
                  "AND: MIN");
    test::require(rop_blend_word(0x00CC0000u, 0) == 0 &&
                      rop_blend_word(0x00CC0000u, 0x80010203u) == 0x80010203u,
                  "copy keeps the game's blend word");
    test::require(rop_blend_word(0x00EE0100u, 0x80000504u) == 0x80000504u,
                  "a blending draw keeps its own equation");
    test::require(rop_blend_word(0x00660000u, 0) == 0, "other ROPs (XOR) stay copy");
    // exactness: for a source channel of 0x00 or 0xFF (the shadow-caster
    // masks) OR == MAX and AND == MIN for every destination value
    for (uint32_t d = 0; d < 256; ++d) {
        for (uint32_t s : {0x00u, 0xFFu}) {
            test::require((d | s) == (d > s ? d : s) && (d & s) == (d < s ? d : s),
                          "mask source: OR == MAX, AND == MIN for any destination");
        }
    }
}

int main() {
    using namespace nwii::runtime;
    static_assert(metal_alpha_accumulation(8, 0x81010104, true));
    static_assert(metal_alpha_accumulation(8, 0xA1040001, true));
    static_assert(!metal_alpha_accumulation(8, 0x80000000, true));
    static_assert(!metal_alpha_accumulation(8, 0x81010104, false));
    static_assert(!metal_alpha_accumulation(15, 0x81010104, true));
    static_assert(!metal_alpha_accumulation(8, 0x01010104, true));
    static_assert(kPreserveRgbAccumulateAlpha == 0xA104010D);
    test_prewarm_attachment_formats();
    test_masked_blend_equivalence();
    test_component_map_is_captured_per_sampled_view();
    test_stale_targets_do_not_limit_pass();
    test_r16();
    test_active_mask_is_the_three_way_intersection();
    test_color_control_can_disable_all_color_writes();
    test_write_mask_per_target();
    test_plan_drops_trailing_and_masks_holes();
    test_pack_roundtrip();
    test_depth_sample_path();
    test_depth_feedback();
    test_depth_entry_match_and_copy();
    test_vertex_int();
    test_misc();
    test_per_target_blend();
    test_rop_blend_word();
    return 0;
}
