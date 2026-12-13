#include "runtime/async_render.h"
#include "runtime/gx2_vertex_cache.h"
#include "runtime/mp10_indices.h"
#include "runtime/gx2_text_mask.h"
#include "runtime/shader_word_memo.h"
#include "test_support.h"

using namespace nwii::runtime;

static void check_geometry(GmemMode mode) {
    GuestMemory memory(mode);
    constexpr uint32_t base = 0x20000000;
    memory.map(base, 8192, {true, true, false}, {});
    constexpr uint32_t address = base + 4092;
    memory.write32(address, 0x12345678, 0);
    memory.write32(address + 4, 0xabcdef01, 0);
    RenderMemory render(memory);
    Gx2VertexCache cache;
    const Gx2VertexCache::Layout layout{};
    cache.begin_draw();
    const auto raw = cache.prepare(render, 0, address, 8, true);
    test::require(raw.read32(address + 4, 0) == 0xabcdef01, "cross-page read");
    std::vector<uint8_t> bytes{1, 2, 3};
    const auto decoded = cache.remember(0, layout, bytes);
    cache.begin_draw();
    cache.prepare(render, 0, address, 8, true);
    test::require(cache.find(0, layout) == decoded, "unchanged guest buffer hit");

    // A different index range must see a same-swap change outside the
    // previous draw, even when both draws share the same buffer and layout.
    memory.write32(address + 4, 0x11223344, 0);
    cache.begin_draw();
    cache.prepare(render, 0, address, 8, true, gx2_vertex_window(8, 4, 0, 0));
    test::require(cache.find(0, layout) == decoded, "untouched prefix still reusable");
    cache.begin_draw();
    const auto tail = cache.prepare(render, 0, address, 8, true, gx2_vertex_window(8, 4, 1, 1));
    test::require(!cache.find(0, layout) && tail.read32(address + 4, 0) == 0x11223344,
                  "freshly referenced suffix invalidates all layouts");
    bytes = {4, 5, 6};
    const auto refreshed = cache.remember(0, layout, bytes);
    test::require(gx2_vertex_window(8, 0, 0, 1).end == 0 &&
                  gx2_vertex_window(8, 4, 2, 2).end == 0 &&
                  gx2_vertex_window(8, 4, 1, 0).end == 0 &&
                  gx2_vertex_window(23, 4, 1, 2, 16).end == 23 &&
                  gx2_vertex_window(UINT32_MAX, 1, 4, UINT32_MAX, 16).end == UINT32_MAX,
                  "empty, partial and overflow-safe comparison windows");

    RenderSnapshot snapshot;
    snapshot.add(address, 8);
    snapshot.finalize(memory);
    memory.write32(address, 0x87654321, 0);
    test::require(tail.read32(address, 0) == 0x12345678, "cache owns a stable copy");
    render.bind(&snapshot);
    test::require(render.contiguous_read(address, 8).empty(), "snapshot forbids live view");
    cache.begin_draw();
    cache.prepare(render, 0, address, 8, true);
    test::require(cache.find(0, layout) == refreshed, "snapshot sees old bytes");
    render.bind(nullptr);
    cache.begin_draw();
    const auto changed = cache.prepare(render, 0, address, 8, true);
    test::require(!cache.find(0, layout) && changed.read32(address, 0) == 0x87654321,
                  "in-place writes invalidate decoded data");
    std::vector<uint8_t> scratch;
    test::require(!read_gx2_bulk(render, base + 8190, 4, scratch), "unmapped tail falls back");
    test::require(!read_gx2_bulk(render, 0xFFFFFFFE, 4, scratch), "wrapped read falls back");
}

static void check_text_mask() {
    Gx2TextMask mask;
    std::array<uint8_t, 6> glyphs{1, 2, 99, 3, 4, 99};
    test::require(Gx2TextMask::supports(1, 1, 0x05050500u) &&
                      !Gx2TextMask::supports(1, 2, 0x05050500u) &&
                      !Gx2TextMask::supports(1, 1, 0x00010203u),
                  "only linear white alpha masks use this path");
    test::require(!mask.checked(0), "initial mask needs an upload");
    mask.remember(0, glyphs);
    test::require(mask.checked(0) && !mask.checked(1) && mask.matches(glyphs),
                  "recheck once per frame, skip identical uploads");
    mask.reuse(1);
    glyphs[3] = 87;
    test::require(mask.checked(1) && !mask.matches(glyphs),
                  "same descriptor with a rewritten glyph needs a new upload");
    const auto rgba = Gx2TextMask::expand(glyphs, 2, 2, 3);
    test::require(rgba == std::vector<uint8_t>{255,255,255,1, 255,255,255,2,
                                               255,255,255,87, 255,255,255,4},
                  "respect the row pitch and replicate white");
    test::require(Gx2TextMask::expand(glyphs, 2, 3, 3).empty(),
                  "short source is rejected");
}

static void check_indices() {
    Mp10IndexCache cache;
    std::array<uint8_t, 256> raw{};
    Mp10IndexOwner owner;
    unsigned decodes = 0;
    uint32_t minimum = 0, maximum = 0;
    auto fetch = [&](uint32_t address, uint32_t offset, uint32_t type) {
        const auto& result = cache.get(address, type, offset, 128, raw, maximum,
            [&](auto& decoded) {
                ++decodes;
                for (size_t i = 0; i < decoded.size(); ++i)
                    decoded[i] = offset + raw[i * 2 + (type == 4)];
            }, &owner, &minimum);
        return result[27];
    };
    fetch(1, 0, 0);
    const auto first = owner;
    fetch(1, 0, 0);
    test::require(owner && owner == first, "immutable upload reused on cache hit");
    test::require(decodes == 1, "repeated indices decoded once");
    raw[54] = 42;
    test::require(fetch(1, 0, 0) == 42 && maximum == 42, "in-place index write");
    test::require(owner != first && first->at(27) == 0 && owner->at(27) == 42,
                  "guest rewrite leaves in-flight indices intact");
    test::require(fetch(1, 2, 0) == 44 && fetch(1, 2, 4) == 2, "index offset and endian");
    test::require(fetch(1, 2, 0) == 44 && minimum == 2 && maximum == 44,
                  "cached bounds include the base vertex");
    for (unsigned i = 2; i < 1030; ++i) fetch(i, 0, 0);
    const auto before = decodes;
    test::require(fetch(1, 0, 0) == 42 && decodes == before + 1, "bounded index eviction");
}

static void check_stream_pool() {
    Gx2StreamPool pool;
    std::vector<uint8_t> bytes(512, 1);
    auto take = [&] { return pool.take(std::vector<uint8_t>(bytes)); };
    const auto first = take();
    test::require(first == take(), "identical streams share an immutable allocation");
    bytes[10] = 2; // Between samples, so the candidate key is unchanged.
    auto second = take();
    test::require(first != second && first->at(10) == 1 && second->at(10) == 2,
                  "sample collision preserves both immutable streams");
    std::weak_ptr<const std::vector<uint8_t>> weak = second;
    second.reset();
    test::require(weak.expired(), "pool releases unreferenced data");
}

int main() {
    {
        GuestMemory guest;
        guest.map(0x10000, 4096, {false, true, false});
        guest.map(0x20040, 64, {true, true, false});
        guest.write32(0x20040, 0x12345678, 0);
        test::require(!guest.may_read_page(0x10000) &&
                          !guest.may_read_page(0x1f000) &&
                          guest.may_read_page(0x20000),
                      "exclude unreadable pages but preserve partial mappings");
        RenderSnapshot capture;
        capture.add(0x10000, 0x20000);
        capture.finalize(guest);
        test::require(capture.pages.size() == 1 && capture.bytes[64] == 0x12,
                      "sparse snapshot keeps the readable piece");
        guest.map(0x1f000, 4096, {true, true, false});
        test::require(guest.may_read_page(0x1f000), "new mapping becomes visible");
    }

    check_stream_pool();
    check_indices();
    check_text_mask();
    check_geometry(GmemMode::legacy);
    check_geometry(GmemMode::fast);
    std::array<uint8_t, 8> code{};
    std::array<uint8_t, 4> regs{};
    ShaderWordMemo entry;
    entry.set(42, 8, regs, code, 999);
    test::require(entry.matches(42, 8, regs, code) && entry.result == 999, "exact match");
    test::require(!entry.matches(43, 8, regs, code) && !entry.matches(42, 9, regs, code),
                  "previous stage and program length contribute");
    code[4]++;
    test::require(!entry.matches(42, 8, regs, code), "changed code");
    code[4]--;
    regs[0]++;
    test::require(!entry.matches(42, 8, regs, code), "changed register");
}
