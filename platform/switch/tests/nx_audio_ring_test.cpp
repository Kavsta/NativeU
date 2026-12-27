// nxbest3: audout pump ring (nx/audio_ring.h): silence on underrun (no catch-up), drop on overflow, gain.
#undef NDEBUG
#include "nx/audio_ring.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using nwii::nx::audio::Ring;
    Ring r(1000);
    require(r.capacity() == 1024 && r.queued() == 0, "capacity rounds up to a power of two");
    std::vector<int16_t> in(2 * 600);
    for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<int16_t>(i + 1);
    require(r.push(in.data(), 600) == 600 && r.queued() == 600, "push");
    std::vector<int16_t> out(2 * 1024, 7);
    require(r.pop_fill(out.data(), 1024) == 600, "pop returns the real frames");
    require(out[0] == 1 && out[1199] == 1200 && out[1200] == 0 && out[2047] == 0, "missing part is silence");
    require(r.underruns() == 1 && r.silent_frames() == 424 && r.queued() == 0, "underrun counted, ring empty");
    require(r.pop_fill(out.data(), 1024) == 0 && r.silent_frames() == 1448, "no data: a whole silent buffer, no wait");
    // after an underrun the next data plays at once: no catch-up of the silent time
    require(r.push(in.data(), 2) == 2 && r.pop_fill(out.data(), 2) == 2 && out[0] == 1, "fresh data plays next");
    std::vector<int16_t> big(2 * 2000, 5);
    require(r.push(big.data(), 2000) == 1024 && r.dropped() == 2000 - 1024, "overflow drops the newest input");
    // wrap-around keeps order
    Ring w(256);
    std::vector<int16_t> a(2 * 200), b(2 * 200);
    for (int i = 0; i < 400; ++i) { a[i] = static_cast<int16_t>(i); b[i] = static_cast<int16_t>(1000 + i); }
    w.push(a.data(), 200);
    std::vector<int16_t> o(2 * 200);
    w.pop_fill(o.data(), 150);
    w.push(b.data(), 200);
    w.pop_fill(o.data(), 200);
    require(o[0] == 300 && o[99] == 399 && o[100] == 1000 && o[399] == 1299, "order across the wrap");
    Ring g(256);
    int16_t s[2] = {1000, -1000};
    g.push(s, 1);
    int16_t q[2];
    g.pop_fill(q, 1, 0.5f);
    require(q[0] == 500 && q[1] == -500, "gain");
    g.push(s, 1);
    g.pop_fill(q, 1, 0.0f);
    require(q[0] == 0 && q[1] == 0, "mute");
    // ---- nxaudio2: underrun concealment ----
    {
        const double kPi = 3.14159265358979;
        auto tone = [&](int16_t* o, uint32_t from, uint32_t n) {
            for (uint32_t i = 0; i < n; ++i) {
                o[i * 2] = static_cast<int16_t>(12000 * std::sin(2 * kPi * 440.0 * (from + i) / 48000.0));
                o[i * 2 + 1] = static_cast<int16_t>(9000 * std::sin(2 * kPi * 660.0 * (from + i) / 48000.0));
            }
        };
        Ring c(8192);
        c.set_conceal(true);
        std::vector<int16_t> src(2 * 4096), o(2 * 1024);
        tone(src.data(), 0, 4096);
        std::vector<int16_t> all;  // everything the pump would play
        auto play = [&](uint32_t frames, uint32_t n) {  // feed n frames then pop `frames`
            if (n) c.push(src.data(), n);
            uint32_t real = c.pop_fill(o.data(), frames);
            all.insert(all.end(), o.begin(), o.begin() + frames * 2);
            return real;
        };
        // real audio, then a long starvation, then real again
        for (int i = 0; i < 3; ++i) {
            c.push(src.data() + i * 2048, 1024);
            require(play(1024, 0) == 1024, "real buffer");
        }
        const size_t before = all.size() / 2;
        const uint64_t silent0 = c.silent_frames();
        for (int i = 0; i < 10; ++i) require(play(1024, 0) == 0, "starved");
        require(c.underruns() == 10, "underruns counted");
        require(c.concealed_frames() > 0 && c.concealed_frames() <= Ring::kMaxConceal + Ring::kFadeOut, "concealment bounded");
        require(c.concealed_frames() + (c.silent_frames() - silent0) == 10 * 1024, "ring accounting: concealed + silent = missing");
        // concealed part is not silence at first, and is silence after the bound + fade
        bool loud = false;
        for (uint32_t i = 0; i < 1024; ++i) loud |= std::abs(all[(before + i) * 2]) > 2000;
        require(loud, "first concealed buffer repeats the audio");
        const size_t quiet_at = before + Ring::kMaxConceal + Ring::kFadeOut;
        for (size_t i = quiet_at; i < all.size() / 2; ++i) require(all[i * 2] == 0 && all[i * 2 + 1] == 0, "silent after bound");
        require(c.queued() == 0, "ring empty, tail never ran ahead");
        // data returns: partial buffer (600 real frames + conceal for the rest) and ring stays consistent
        c.push(src.data(), 600);
        require(c.pop_fill(o.data(), 1024) == 600 && c.queued() == 0, "partial real buffer");
        all.insert(all.end(), o.begin(), o.begin() + 2048);
        // continuity: no click anywhere (largest sample step bounded by a clean 660 Hz/12000 amplitude sine step)
        // clean max step: 2*pi*660/48000*9000 ~ 778 (ch1), 440 Hz ch0 12000 -> ~ 691; allow 3x for the seams
        int worst = 0;
        size_t at = 0;
        for (size_t i = 1; i < all.size() / 2; ++i)
            for (int ch = 0; ch < 2; ++ch) {
                int d = std::abs(all[i * 2 + ch] - all[(i - 1) * 2 + ch]);
                if (d > worst) { worst = d; at = i; }
            }
        if (worst > 2400) std::fprintf(stderr, "worst step %d at frame %zu\n", worst, at);
        require(worst <= 2400, "no clicks across loss start, loop seams, fade-out and recovery");
        // off by default: silence on underrun, identical to before
        Ring z(256);
        z.push(src.data(), 100);
        z.pop_fill(o.data(), 200);
        require(!z.conceal() && z.concealed_frames() == 0 && o[199] != 0 && o[200] == 0 && z.silent_frames() == 100, "off = silence");
        // nothing heard yet: nothing to repeat
        Ring e(256);
        e.set_conceal(true);
        e.pop_fill(o.data(), 64);
        require(e.concealed_frames() == 0 && e.silent_frames() == 64 && o[0] == 0, "no history = silence");
        // gain applies to the concealed audio
        Ring g2(256);
        g2.set_conceal(true);
        g2.push(src.data(), 1024 > 256 ? 256 : 0);
        g2.pop_fill(o.data(), 256);
        g2.pop_fill(o.data(), 256, 0.0f);
        require(o[100] == 0, "mute covers concealment");
        // nxaudio3: worst sample step over everything a ring played (both channels)
        auto worst_step = [](const std::vector<int16_t>& v) {
            int w = 0;
            for (size_t i = 1; i < v.size() / 2; ++i)
                for (int ch = 0; ch < 2; ++ch) {
                    const int d = std::abs(v[i * 2 + ch] - v[(i - 1) * 2 + ch]);
                    if (d > w) w = d;
                }
            return w;
        };
        // nxaudio3 (a): real data after a long gap must not splice the pre-gap history into the next loop
        {
            Ring h(8192);
            h.set_conceal(true);
            std::vector<int16_t> heard, big(2 * 8192);
            tone(big.data(), 0, 4096);
            auto pop = [&](uint32_t n) { h.pop_fill(o.data(), n); heard.insert(heard.end(), o.begin(), o.begin() + n * 2); };
            h.push(big.data(), 1152);
            pop(1024);
            pop(1024);                                  // loss starts (128 real + loop)
            for (int i = 0; i < 12; ++i) pop(1024);     // loop, fade, silence
            std::vector<int16_t> later(2 * 1152);
            tone(later.data(), 30000, 1152);            // new, unrelated phase
            h.push(later.data(), 1152);
            pop(1024);                                  // crossfade back in
            pop(1024);                                  // 128 real + loop over the post-gap audio only
            pop(1024);
            require(worst_step(heard) <= 2400, "no click from a stale history after a gap (nxaudio3)");
        }
        // nxaudio3 (b): a history shorter than the 240-frame seam crossfade still loops without clicks
        {
            Ring sh(8192);
            sh.set_conceal(true);
            std::vector<int16_t> heard;
            auto pop = [&](uint32_t n) { sh.pop_fill(o.data(), n); heard.insert(heard.end(), o.begin(), o.begin() + n * 2); };
            sh.push(src.data(), 288);                   // only 288 frames of history
            pop(1024);
            pop(1024);
            pop(1024);
            require(sh.concealed_frames() > 0, "short history is concealed");
            require(worst_step(heard) <= 2400, "short loop: no click at the wrap (nxaudio3)");
        }
    }
    std::puts("nx_audio_ring_test OK");
    return 0;
}
