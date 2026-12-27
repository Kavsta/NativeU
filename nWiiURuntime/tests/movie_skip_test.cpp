// pmnx3: NWIIU_MOVIE_SKIP moov trimming on a synthetic two-track mp4 (video 30 fps, audio 1024 / 48000).
#include "runtime/movie_skip.h"
#include "test_support.h"

#include <cstring>

namespace ms = nwii::runtime::movie_skip;
using ms::detail::Bytes;
using ms::detail::fourcc;

namespace {
Bytes box(const char (&t)[5], const Bytes& body) {
    Bytes b; ms::detail::push32(b, uint32_t(8 + body.size())); ms::detail::push32(b, fourcc(t));
    b.insert(b.end(), body.begin(), body.end()); return b;
}
Bytes cat(std::initializer_list<Bytes> l) { Bytes o; for (const auto& x : l) o.insert(o.end(), x.begin(), x.end()); return o; }
Bytes words(std::initializer_list<uint32_t> l) { Bytes o; for (uint32_t w : l) ms::detail::push32(o, w); return o; }

// samples: count, delta; chunks of `per` samples (last chunk shorter), sizes 100+i
Bytes trak(uint32_t ts, uint32_t count, uint32_t delta, uint32_t per, bool video) {
    Bytes szs = words({0, 0, count});
    for (uint32_t i = 0; i < count; ++i) ms::detail::push32(szs, 100 + i);
    const uint32_t chunks = (count + per - 1) / per;
    Bytes co = words({0, chunks});
    for (uint32_t i = 0; i < chunks; ++i) ms::detail::push32(co, 1000 + i * 5000);
    Bytes stsc;
    if (count % per == 0 || chunks == 1) stsc = words({0, 1, 1, per, 1});
    else stsc = words({0, 2, 1, per, 1, chunks, count % per, 1});
    Bytes stbl = cat({box("stts", words({0, 1, count, delta})), box("stsz", szs), box("stsc", stsc), box("stco", co)});
    if (video) {
        stbl = cat({stbl, box("ctts", words({0, 2, count / 2, 7, count - count / 2, 9})), box("stss", words({0, 3, 1, 31, 61})),
                    box("sbgp", words({0, 0})), box("sgpd", words({0, 0}))});
    }
    const uint64_t dur = uint64_t(count) * delta;
    Bytes mdhd = words({0, 0, 0, ts, uint32_t(dur), 0});
    Bytes tkhd = words({0, 0, 0, 1, 0, uint32_t(dur * 1000 / ts), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    Bytes elst = words({0, 1, uint32_t(dur * 1000 / ts), 0, 0x10000});
    return box("trak", cat({box("tkhd", tkhd), box("edts", box("elst", elst)),
                            box("mdia", cat({box("mdhd", mdhd), box("minf", box("stbl", stbl))}))}));
}
Bytes make_moov() {
    Bytes mvhd = words({0, 0, 0, 1000, 10000, 0x10000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    return box("moov", cat({box("mvhd", mvhd), trak(30000, 300, 1000, 7, true), trak(48000, 470, 1024, 4, false)}));
}
const Bytes* find_leaf(ms::detail::Box& b, uint32_t t) {
    for (auto& k : b.kids) {
        if (k.type == t && !k.container) return &k.body;
        if (k.container) if (auto* r = find_leaf(k, t)) return r;
    }
    return nullptr;
}
}  // namespace

int main() {
    test::require(ms::parse_seconds(nullptr) == 0 && ms::parse_seconds("") == 0 && ms::parse_seconds("0") == 0 &&
                      ms::parse_seconds("abc") == 0 && ms::parse_seconds("99999") == 0,
                  "env parsing: off / junk");
    test::require(ms::parse_seconds("2") == 2, "env parsing: seconds");

    const Bytes moov = make_moov();
    const Bytes out = ms::trim_moov(moov.data(), moov.size(), 2);
    test::require(!out.empty() && out.size() < moov.size(), "trimmed moov is smaller");
    std::vector<ms::detail::Box> top;
    test::require(ms::detail::parse(out.data(), out.size(), top) && top.size() == 1, "trimmed moov parses");
    auto& m = top[0];
    int checked = 0;
    for (auto& t : m.kids) {
        if (t.type != fourcc("trak")) continue;
        const Bytes* stts = find_leaf(t, fourcc("stts"));
        const Bytes* stsz = find_leaf(t, fourcc("stsz"));
        const Bytes* stco = find_leaf(t, fourcc("stco"));
        const Bytes* stsc = find_leaf(t, fourcc("stsc"));
        test::require(stts && stsz && stco && stsc, "tables present");
        const uint32_t n = ms::detail::be32(stts->data() + 8);
        const uint32_t sz_count = ms::detail::be32(stsz->data() + 8);
        test::require(sz_count == n, "stsz count equals stts samples");
        test::require(stsz->size() == 12 + size_t(n) * 4, "stsz table cut");
        if (find_leaf(t, fourcc("ctts"))) {  // video: 2 s of 30 fps = 60 samples, 7 per chunk -> 9 chunks, last has 4
            test::require(n == 60, "video keeps 60 samples");
            test::require(ms::detail::be32(stco->data() + 4) == 9, "video keeps 9 chunks");
            const uint32_t entries = ms::detail::be32(stsc->data() + 4);
            test::require(entries == 2 && ms::detail::be32(stsc->data() + 8 + 12) == 9 &&
                              ms::detail::be32(stsc->data() + 8 + 16) == 4,
                          "last chunk gets a short stsc entry");
            const Bytes* ctts = find_leaf(t, fourcc("ctts"));
            test::require(ms::detail::be32(ctts->data() + 4) == 1 && ms::detail::be32(ctts->data() + 8) == 60, "ctts cut to 60 samples");
            const Bytes* stss = find_leaf(t, fourcc("stss"));
            test::require(ms::detail::be32(stss->data() + 4) == 2, "stss keeps sync samples <= 60");
            test::require(find_leaf(t, fourcc("sbgp")) == nullptr, "sample groups dropped");
        } else {  // audio: ceil(96000/1024) = 94 samples, 4 per chunk -> 24 chunks, 94 = 23*4+2
            test::require(n == 94, "audio keeps 94 samples");
            test::require(ms::detail::be32(stco->data() + 4) == 24, "audio keeps 24 chunks");
        }
        ++checked;
    }
    test::require(checked == 2, "both tracks checked");
    const uint32_t movie_dur = ms::detail::be32(find_leaf(m, fourcc("mvhd"))->data() + 16);
    test::require(movie_dur >= 1990 && movie_dur <= 2100, "mvhd duration ~2 s in the movie timescale");

    const uint64_t file_size = 5000000 + moov.size();
    const Bytes tail = ms::build_tail(moov.data(), moov.size(), file_size, 5000000, 2);
    test::require(tail.size() == moov.size(), "tail fills the original moov span");
    const uint32_t moov_len = ms::detail::be32(tail.data());
    test::require(ms::detail::be32(tail.data() + 4) == fourcc("moov") && moov_len == out.size(), "tail starts with the trimmed moov");
    test::require(ms::detail::be32(tail.data() + moov_len + 4) == fourcc("free") &&
                      ms::detail::be32(tail.data() + moov_len) == moov.size() - moov_len,
                  "padding is a free box");
    test::require(ms::build_tail(moov.data(), moov.size(), 5000000 + out.size() + 3, 5000000, 2).empty(),
                  "leftover of 1..7 bytes is declined");
    Bytes bad = moov; bad[4] = 'x';
    test::require(ms::trim_moov(bad.data(), bad.size(), 2).empty(), "not a moov: declined");
    Bytes cut(moov.begin(), moov.begin() + moov.size() / 2);
    test::require(ms::trim_moov(cut.data(), cut.size(), 2).empty(), "truncated moov: declined");
    return 0;
}
