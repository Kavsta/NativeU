// pmnx: picture size from an H.264 Annex B stream's SPS (no decoder needed).
// Used where no H.264 decoder exists (Switch): the movie player still gets frames of the right size (blank ones),
// so a game that waits on its movie's callbacks moves on instead of sitting on a black screen forever.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace nwii::runtime::h264sps {

struct Size {
    uint32_t width{}, height{};
};

namespace detail {
struct Bits {
    const std::vector<uint8_t>& b;
    size_t pos = 0;  // bit position
    bool bad = false;
    uint32_t bit() {
        if (pos >= b.size() * 8) { bad = true; return 0; }
        const uint32_t v = (b[pos / 8] >> (7 - pos % 8)) & 1u;
        ++pos;
        return v;
    }
    uint32_t bits(int n) {
        uint32_t v = 0;
        while (n-- > 0) v = (v << 1) | bit();
        return v;
    }
    uint32_t ue() {
        int zeros = 0;
        while (!bad && bit() == 0) {
            if (++zeros > 31) { bad = true; return 0; }
        }
        return zeros == 0 ? 0 : ((1u << zeros) - 1u) + bits(zeros);
    }
    int32_t se() {
        const uint32_t k = ue();
        return (k & 1u) ? static_cast<int32_t>((k + 1) / 2) : -static_cast<int32_t>(k / 2);
    }
};

inline void skip_scaling_list(Bits& r, int count) {
    int last = 8, next = 8;
    for (int j = 0; j < count && !r.bad; ++j) {
        if (next != 0) next = (last + r.se() + 256) % 256;
        last = next == 0 ? last : next;
    }
}
}  // namespace detail

// RBSP of one SPS NAL (header byte included), emulation-prevention bytes removed.
inline std::optional<Size> parse_sps_nal(std::span<const uint8_t> nal) {
    if (nal.size() < 4 || (nal[0] & 0x1F) != 7) return std::nullopt;
    std::vector<uint8_t> rbsp;
    rbsp.reserve(nal.size());
    int zeros = 0;
    for (size_t i = 1; i < nal.size(); ++i) {
        if (zeros >= 2 && nal[i] == 3) { zeros = 0; continue; }
        zeros = nal[i] == 0 ? zeros + 1 : 0;
        rbsp.push_back(nal[i]);
    }
    detail::Bits r{rbsp};
    const uint32_t profile = r.bits(8);
    r.bits(16);  // constraint flags + level
    r.ue();      // sps id
    uint32_t chroma = 1;
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 ||
        profile == 83 || profile == 86 || profile == 118 || profile == 128 || profile == 138 ||
        profile == 139 || profile == 134 || profile == 135) {
        chroma = r.ue();
        if (chroma == 3) r.bit();
        r.ue();  // bit depth luma
        r.ue();  // bit depth chroma
        r.bit();
        if (r.bit()) {
            const int lists = chroma != 3 ? 8 : 12;
            for (int i = 0; i < lists; ++i)
                if (r.bit()) detail::skip_scaling_list(r, i < 6 ? 16 : 64);
        }
    }
    r.ue();  // log2_max_frame_num
    const uint32_t poc_type = r.ue();
    if (poc_type == 0) {
        r.ue();
    } else if (poc_type == 1) {
        r.bit();
        r.se();
        r.se();
        const uint32_t n = r.ue();
        if (n > 255) return std::nullopt;
        for (uint32_t i = 0; i < n; ++i) r.se();
    }
    r.ue();   // max refs
    r.bit();  // gaps
    const uint32_t w_mbs = r.ue() + 1;
    const uint32_t h_units = r.ue() + 1;
    const uint32_t frame_mbs_only = r.bit();
    if (!frame_mbs_only) r.bit();
    r.bit();  // direct 8x8
    uint32_t crop_l = 0, crop_r = 0, crop_t = 0, crop_b = 0;
    if (r.bit()) {
        crop_l = r.ue(); crop_r = r.ue(); crop_t = r.ue(); crop_b = r.ue();
    }
    if (r.bad) return std::nullopt;
    const uint32_t sub_w = (chroma == 1 || chroma == 2) ? 2 : 1;
    const uint32_t sub_h = chroma == 1 ? 2 : 1;
    const uint32_t crop_x = chroma == 0 ? 1 : sub_w;
    const uint32_t crop_y = (chroma == 0 ? 1 : sub_h) * (2 - frame_mbs_only);
    const uint64_t w = uint64_t{w_mbs} * 16;
    const uint64_t h = uint64_t{h_units} * 16 * (2 - frame_mbs_only);
    const uint64_t cw = uint64_t{crop_l + crop_r} * crop_x, ch = uint64_t{crop_t + crop_b} * crop_y;
    if (w > 4096 || h > 4096 || cw >= w || ch >= h) return std::nullopt;
    return Size{static_cast<uint32_t>(w - cw), static_cast<uint32_t>(h - ch)};
}

// First SPS in an Annex B buffer (start codes 00 00 01 / 00 00 00 01).
inline std::optional<Size> find_size(std::span<const uint8_t> annexb) {
    const size_t n = annexb.size();
    size_t i = 0;
    auto next_start = [&](size_t from) -> size_t {
        for (size_t k = from; k + 2 < n; ++k)
            if (annexb[k] == 0 && annexb[k + 1] == 0 && annexb[k + 2] == 1) return k;
        return n;
    };
    i = next_start(0);
    while (i < n) {
        const size_t begin = i + 3;
        size_t end = next_start(begin);
        const size_t nal_end = (end < n && end > begin && annexb[end - 1] == 0) ? end - 1 : end;
        if (begin < nal_end && (annexb[begin] & 0x1F) == 7) {
            if (auto s = parse_sps_nal(annexb.subspan(begin, nal_end - begin))) return s;
        }
        i = end;
    }
    return std::nullopt;
}

// Pitch the Cafe decoder output uses (Cemu / the VideoToolbox path: width rounded up to 256).
inline uint32_t output_pitch(uint32_t width) { return (width + 255u) & ~255u; }

}  // namespace nwii::runtime::h264sps
