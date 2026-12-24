#pragma once
// pmnx3 NWIIU_MOVIE_SKIP=<seconds> (default off): play only the first <seconds> of a title's .mp4 movie.
// Where the platform has no video decoder (Switch: the H.264 HLE yields black frames) and sound is muted, the movie is pure
// waste and its guest audio decode gates the title (Color Splash: ~5 G guest instructions over ~2500 frames). The guest
// keeps driving demux, timing and end of movie: it just sees a shorter file. The sample tables in moov (stts, ctts, stss,
// stsz, stsc, stco/co64, durations, edit list) are cut to the first <seconds>; mdat is untouched; the rewritten moov is
// padded with a `free` box to the original file size so every offset and the file size stay as they were.
// A first attempt that returned EOF in the middle of mdat (no table edit) made the title's Mp4 callbacks fault. Generic.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace nwii::runtime::movie_skip {

// Seconds to keep (>0) or 0 = off.
inline uint32_t parse_seconds(const char* value) {
    if (value == nullptr || value[0] == '\0') return 0;
    char* end = nullptr;
    const unsigned long long n = std::strtoull(value, &end, 10);
    if (end == value || *end != '\0' || n > 3600) return 0;
    return static_cast<uint32_t>(n);
}
inline uint32_t keep_seconds() {
    static const uint32_t v = parse_seconds(std::getenv("NWIIU_MOVIE_SKIP"));
    return v;
}

namespace detail {
using Bytes = std::vector<uint8_t>;
inline uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
inline uint64_t be64(const uint8_t* p) { return (uint64_t(be32(p)) << 32) | be32(p + 4); }
inline void put32(Bytes& b, size_t at, uint32_t v) {
    b[at] = uint8_t(v >> 24); b[at + 1] = uint8_t(v >> 16); b[at + 2] = uint8_t(v >> 8); b[at + 3] = uint8_t(v);
}
inline void put64(Bytes& b, size_t at, uint64_t v) { put32(b, at, uint32_t(v >> 32)); put32(b, at + 4, uint32_t(v)); }
inline void push32(Bytes& b, uint32_t v) { b.resize(b.size() + 4); put32(b, b.size() - 4, v); }
inline constexpr uint32_t fourcc(const char (&s)[5]) {
    return (uint32_t(uint8_t(s[0])) << 24) | (uint32_t(uint8_t(s[1])) << 16) | (uint32_t(uint8_t(s[2])) << 8) | uint8_t(s[3]);
}
inline bool is_container(uint32_t t) {
    return t == fourcc("moov") || t == fourcc("trak") || t == fourcc("mdia") || t == fourcc("minf") ||
           t == fourcc("stbl") || t == fourcc("edts");
}
struct Box {
    uint32_t type = 0;
    Bytes body;            // leaf payload
    std::vector<Box> kids; // container children
    bool container = false;
};
inline bool parse(const uint8_t* p, size_t n, std::vector<Box>& out, int depth = 0) {
    if (depth > 8) return false;
    size_t off = 0;
    while (off < n) {
        if (n - off < 8) return false;
        const uint32_t size = be32(p + off);
        if (size < 8 || size > n - off) return false;  // size 0 / 1 (64-bit) not handled: caller declines
        Box b;
        b.type = be32(p + off + 4);
        if (is_container(b.type)) {
            b.container = true;
            if (!parse(p + off + 8, size - 8, b.kids, depth + 1)) return false;
        } else {
            b.body.assign(p + off + 8, p + off + size);
        }
        out.push_back(std::move(b));
        off += size;
    }
    return true;
}
inline void serialize(const Box& b, Bytes& out) {
    const size_t start = out.size();
    push32(out, 0);
    push32(out, b.type);
    if (b.container) {
        for (const Box& k : b.kids) serialize(k, out);
    } else {
        out.insert(out.end(), b.body.begin(), b.body.end());
    }
    put32(out, start, uint32_t(out.size() - start));
}
inline Box* find(std::vector<Box>& v, uint32_t type) {
    for (Box& b : v) if (b.type == type) return &b;
    return nullptr;
}
}  // namespace detail

// Cut one trak to `limit_ticks` of its media timescale. Returns false on a table it cannot read. Outputs the media
// duration kept (ticks) and the timescale.
inline bool trim_trak(detail::Box& trak, uint32_t seconds, uint64_t& media_ticks, uint32_t& media_ts) {
    using namespace detail;
    Box* mdia = find(trak.kids, fourcc("mdia"));
    if (!mdia) return false;
    Box* mdhd = find(mdia->kids, fourcc("mdhd"));
    Box* minf = find(mdia->kids, fourcc("minf"));
    Box* stbl = minf ? find(minf->kids, fourcc("stbl")) : nullptr;
    if (!mdhd || !stbl || mdhd->body.size() < 24) return false;
    const bool v1 = mdhd->body[0] == 1;
    if (mdhd->body.size() < (v1 ? 36u : 24u)) return false;
    media_ts = be32(mdhd->body.data() + (v1 ? 20 : 12));
    if (media_ts == 0) return false;
    const uint64_t limit = uint64_t(seconds) * media_ts;
    Box* stts = find(stbl->kids, fourcc("stts"));
    Box* stsz = find(stbl->kids, fourcc("stsz"));
    Box* stsc = find(stbl->kids, fourcc("stsc"));
    Box* stco = find(stbl->kids, fourcc("stco"));
    const bool co64 = stco == nullptr;
    if (co64) stco = find(stbl->kids, fourcc("co64"));
    if (!stts || !stsz || !stsc || !stco) return false;
    // stts -> n samples and the kept duration
    if (stts->body.size() < 8) return false;
    const uint32_t entries = be32(stts->body.data() + 4);
    if (stts->body.size() < 8 + size_t(entries) * 8) return false;
    uint64_t n = 0, acc = 0;
    Bytes new_stts(stts->body.begin(), stts->body.begin() + 8);
    uint32_t kept_entries = 0;
    for (uint32_t i = 0; i < entries; ++i) {
        const uint32_t c = be32(stts->body.data() + 8 + i * 8), d = be32(stts->body.data() + 12 + i * 8);
        uint64_t k = c;
        if (acc >= limit && n > 0) break;
        if (d != 0 && acc + uint64_t(c) * d > limit) k = std::max<uint64_t>(1, (limit - std::min(limit, acc) + d - 1) / d);
        k = std::min<uint64_t>(k, c);
        push32(new_stts, uint32_t(k)); push32(new_stts, d);
        ++kept_entries;
        n += k; acc += k * d;
        if (k < c) break;
    }
    if (n == 0) return false;
    put32(new_stts, 4, kept_entries);
    // stsz
    if (stsz->body.size() < 12) return false;
    const uint32_t fixed = be32(stsz->body.data() + 4), count = be32(stsz->body.data() + 8);
    if (fixed == 0 && stsz->body.size() < 12 + size_t(count) * 4) return false;
    if (n > count) return false;
    // stsc -> chunk C holding sample n
    if (stsc->body.size() < 8) return false;
    const uint32_t sc_entries = be32(stsc->body.data() + 4);
    if (sc_entries == 0 || stsc->body.size() < 8 + size_t(sc_entries) * 12) return false;
    if (stco->body.size() < 8) return false;
    const uint32_t chunks = be32(stco->body.data() + 4);
    const size_t off_sz = co64 ? 8 : 4;
    if (stco->body.size() < 8 + size_t(chunks) * off_sz) return false;
    uint64_t cum = 0, C = 0, last_needed = 0;
    for (uint32_t i = 0; i < sc_entries && C == 0; ++i) {
        const uint32_t first = be32(stsc->body.data() + 8 + i * 12), spc = be32(stsc->body.data() + 12 + i * 12);
        const uint32_t next = i + 1 < sc_entries ? be32(stsc->body.data() + 8 + (i + 1) * 12) : chunks + 1;
        for (uint32_t ch = first; ch < next && ch <= chunks; ++ch) {
            if (cum + spc >= n) { C = ch; last_needed = n - cum; break; }
            cum += spc;
        }
    }
    if (C == 0 || last_needed == 0) return false;
    Bytes new_stsc(stsc->body.begin(), stsc->body.begin() + 8);
    uint32_t kept = 0, last_spc = 0, last_first = 0, last_desc = 1;
    for (uint32_t i = 0; i < sc_entries; ++i) {
        const uint32_t first = be32(stsc->body.data() + 8 + i * 12);
        if (first > C) break;
        last_first = first; last_spc = be32(stsc->body.data() + 12 + i * 12); last_desc = be32(stsc->body.data() + 16 + i * 12);
        push32(new_stsc, first); push32(new_stsc, last_spc); push32(new_stsc, last_desc);
        ++kept;
    }
    if (last_spc != last_needed) {
        if (last_first == C) {
            put32(new_stsc, new_stsc.size() - 8, uint32_t(last_needed));
        } else {
            push32(new_stsc, uint32_t(C)); push32(new_stsc, uint32_t(last_needed)); push32(new_stsc, last_desc);
            ++kept;
        }
    }
    put32(new_stsc, 4, kept);
    stsc->body = std::move(new_stsc);
    stts->body = std::move(new_stts);
    {  // stsz
        Bytes b(stsz->body.begin(), stsz->body.begin() + 12);
        put32(b, 8, uint32_t(n));
        if (fixed == 0) b.insert(b.end(), stsz->body.begin() + 12, stsz->body.begin() + 12 + size_t(n) * 4);
        stsz->body = std::move(b);
    }
    {  // stco / co64
        Bytes b(stco->body.begin(), stco->body.begin() + 8);
        put32(b, 4, uint32_t(C));
        b.insert(b.end(), stco->body.begin() + 8, stco->body.begin() + 8 + size_t(C) * off_sz);
        stco->body = std::move(b);
    }
    if (Box* ctts = find(stbl->kids, fourcc("ctts"))) {
        if (ctts->body.size() >= 8) {
            const uint32_t ce = be32(ctts->body.data() + 4);
            if (ctts->body.size() >= 8 + size_t(ce) * 8) {
                Bytes b(ctts->body.begin(), ctts->body.begin() + 8);
                uint64_t left = n; uint32_t keep = 0;
                for (uint32_t i = 0; i < ce && left > 0; ++i) {
                    const uint32_t c = be32(ctts->body.data() + 8 + i * 8), o = be32(ctts->body.data() + 12 + i * 8);
                    const uint32_t k = uint32_t(std::min<uint64_t>(c, left));
                    push32(b, k); push32(b, o); left -= k; ++keep;
                }
                put32(b, 4, keep);
                ctts->body = std::move(b);
            }
        }
    }
    if (Box* stss = find(stbl->kids, fourcc("stss"))) {
        if (stss->body.size() >= 8) {
            const uint32_t se = be32(stss->body.data() + 4);
            if (stss->body.size() >= 8 + size_t(se) * 4) {
                Bytes b(stss->body.begin(), stss->body.begin() + 8);
                uint32_t keep = 0;
                for (uint32_t i = 0; i < se; ++i) {
                    const uint32_t s = be32(stss->body.data() + 8 + i * 4);
                    if (s <= n) { push32(b, s); ++keep; }
                }
                if (keep == 0) { push32(b, 1); keep = 1; }
                put32(b, 4, keep);
                stss->body = std::move(b);
            }
        }
    }
    // sample-group boxes count samples: drop them (rare roll/sync groups)
    stbl->kids.erase(std::remove_if(stbl->kids.begin(), stbl->kids.end(),
                                    [](const Box& b) { return b.type == fourcc("sbgp") || b.type == fourcc("sgpd"); }),
                     stbl->kids.end());
    media_ticks = acc;
    if (v1) put64(mdhd->body, 24, acc); else put32(mdhd->body, 16, uint32_t(acc));
    return true;
}

// Rewrite a moov box (whole box, 8-byte header included) to its first `seconds`. Empty on anything unreadable.
inline std::vector<uint8_t> trim_moov(const uint8_t* moov, size_t n, uint32_t seconds) {
    using namespace detail;
    std::vector<Box> top;
    if (seconds == 0 || n < 8 || !parse(moov, n, top) || top.size() != 1 || top[0].type != fourcc("moov")) return {};
    Box& m = top[0];
    Box* mvhd = find(m.kids, fourcc("mvhd"));
    if (!mvhd || mvhd->body.size() < 24) return {};
    const bool mv1 = mvhd->body[0] == 1;
    if (mvhd->body.size() < (mv1 ? 32u : 20u)) return {};
    const uint32_t movie_ts = be32(mvhd->body.data() + (mv1 ? 20 : 12));
    uint64_t movie_dur = 0;
    int traks = 0;
    for (Box& t : m.kids) {
        if (t.type != fourcc("trak")) continue;
        uint64_t ticks = 0; uint32_t ts = 0;
        if (!trim_trak(t, seconds, ticks, ts)) return {};
        ++traks;
        const uint64_t dur = ts ? ticks * movie_ts / ts : 0;
        movie_dur = std::max(movie_dur, dur);
        if (Box* tkhd = find(t.kids, fourcc("tkhd"))) {
            const bool v1 = !tkhd->body.empty() && tkhd->body[0] == 1;
            if (tkhd->body.size() >= (v1 ? 36u : 24u)) {
                if (v1) put64(tkhd->body, 28, dur); else put32(tkhd->body, 20, uint32_t(dur));
            }
        }
        if (Box* edts = find(t.kids, fourcc("edts"))) {
            if (Box* elst = find(edts->kids, fourcc("elst"))) {
                if (elst->body.size() >= 8) {
                    const bool v1 = elst->body[0] == 1;
                    const size_t esz = v1 ? 20 : 12;
                    const uint32_t ec = be32(elst->body.data() + 4);
                    if (elst->body.size() >= 8 + size_t(ec) * esz) {
                        for (uint32_t i = 0; i < ec; ++i) {
                            uint8_t* e = elst->body.data() + 8 + i * esz;
                            if (v1) put64(elst->body, e - elst->body.data(), std::min<uint64_t>(be64(e), dur));
                            else put32(elst->body, e - elst->body.data(), uint32_t(std::min<uint64_t>(be32(e), dur)));
                        }
                    }
                }
            }
        }
    }
    if (traks == 0) return {};
    if (mv1) put64(mvhd->body, 24, movie_dur); else put32(mvhd->body, 16, uint32_t(movie_dur));
    Bytes out;
    serialize(m, out);
    return out;
}

// The bytes the guest sees from `moov_offset` to the end of a `file_size`-byte file: the trimmed moov + a free box filling
// the rest. Empty if the file cannot be represented (leftover 1..7 bytes, or the trimmed moov is not smaller).
inline std::vector<uint8_t> build_tail(const uint8_t* moov, size_t moov_size, uint64_t file_size, uint64_t moov_offset,
                                       uint32_t seconds) {
    std::vector<uint8_t> t = trim_moov(moov, moov_size, seconds);
    if (t.empty() || moov_offset + t.size() > file_size) return {};
    const uint64_t rest = file_size - moov_offset - t.size();
    if (rest == 0) return t;
    if (rest < 8 || rest > 0xFFFFFFFFull) return {};
    const size_t at = t.size();
    t.resize(at + rest, 0);
    detail::put32(t, at, uint32_t(rest));
    t[at + 4] = 'f'; t[at + 5] = 'r'; t[at + 6] = 'e'; t[at + 7] = 'e';
    return t;
}

}  // namespace nwii::runtime::movie_skip
