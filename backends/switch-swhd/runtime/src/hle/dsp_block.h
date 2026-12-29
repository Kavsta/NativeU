#pragma once
// (swhd-base shared1) moved from yexp/title_pmcs/: AXDecodeAdpcmData (hle/ax.cpp) is generic, every title links it.
#include <algorithm>
#include <cstdint>
namespace pmcs {
// AXDecodeAdpcmData, non-looping DSP block. The caller owns the stream
// cursor and passes its predictor and two history samples for each call.
inline void dsp_block(const uint8_t* data, uint16_t ps, int16_t a, int16_t b,
                      int16_t newer, int16_t older, int16_t* output, unsigned n) {
    const int64_t scale = int64_t(2048) << (ps & 15);
    for (unsigned i=0; i<n; ++i) {
        const uint8_t byte=data[1+i/2];
        const int code=(i & 1) ? (byte & 15) : (byte >> 4);
        const int64_t value=scale * (code>=8 ? code-16 : code)
            + int64_t(a)*newer + int64_t(b)*older + 1024;
        older=newer;
        newer=int16_t(std::clamp<int64_t>(value>>11,-32768,32767));
        output[i]=newer;
    }
}
}
