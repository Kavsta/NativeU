// macshgen: MSL text passes on synthetic SPIRV-Cross-style MSL (hand-written, no game content).
#include "runtime/msl_shgen.h"
#include "test_support.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
using namespace nwii::runtime::msl::shgen;

const char* kFrag = R"(#pragma clang diagnostic ignored "-Wmissing-prototypes"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

template<typename T>
[[clang::optnone]] T spvFMul(T l, T r)
{
    return fma(l, r, T(0));
}

template<typename T, int Cols, int Rows>
[[clang::optnone]] vec<T, Rows> spvFMulMatrixVector(matrix<T, Cols, Rows> m, vec<T, Cols> v)
{
    vec<T, Rows> res = vec<T, Rows>(0);
    for (uint i = Cols; i > 0; --i)
    {
        res = fma(m[i - 1], vec<T, Rows>(v[i - 1]), res);
    }
    return res;
}

template<typename T>
[[clang::optnone]] T spvFAdd(T l, T r)
{
    return fma(T(1), l, r);
}

template<typename T>
[[clang::optnone]] T spvFSub(T l, T r)
{
    return fma(T(-1), r, l);
}

struct PsRegs
{
    float4 c[256];
    float4 b[15];
    float4 at;
    uint4 rsw[4];
};

struct main0_out
{
    float4 outColor0 [[color(0)]];
};

struct main0_in
{
    float4 v0 [[user(locn0)]];
};

fragment main0_out main0(main0_in in [[stage_in]], constant PsRegs& _203 [[buffer(0)]])
{
    main0_out out = {};
    out.outColor0 = float4(spvFMul(in.v0.x, _203.c[0].x), spvFAdd(in.v0.y, 1.0), spvFSub(in.v0.z, 0.5), in.v0.w);
    if (_203.at.x > 0.5)
    {
        int _1829 = int(spvFAdd(_203.at.x, 0.5)) - 1;
        bool _1839 = _1829 == 7;
        bool _1849;
        if (!_1839)
        {
            _1849 = (_1829 == 1) && (out.outColor0.w < _203.at.y);
        }
        else
        {
            _1849 = _1839;
        }
        if (!_1849)
        {
            discard_fragment();
        }
    }
    return out;
}
)";

const char* kPlainVertex = R"(#include <metal_stdlib>
using namespace metal;
struct VsRegs { float4 c[4]; };
vertex float4 main0(constant VsRegs& r [[buffer(0)]]) { return r.c[0]; }
)";

size_t count(const std::string& s, const std::string& what) {
    size_t n = 0;
    for (size_t p = s.find(what); p != std::string::npos; p = s.find(what, p + 1)) ++n;
    return n;
}
}  // namespace

int main() {
    const std::string frag = kFrag;
    test::require(has_invariant_helpers(frag), "helpers detected");
    test::require(!has_invariant_helpers(kPlainVertex), "no helpers in plain text");

    // inline: optnone gone, fma bodies kept, call sites untouched
    const std::string in = inline_invariant_helpers(frag);
    test::require(count(in, "[[clang::optnone]]") == 0, "inline drops every optnone");
    test::require(count(in, "return fma(l, r, T(0));") == 1, "inline keeps the mul body");
    test::require(count(in, "spvFAdd(") == count(frag, "spvFAdd("), "inline keeps call sites");
    test::require(inline_invariant_helpers(kPlainVertex) == kPlainVertex, "inline: no helper = unchanged");

    // plain: operator bodies
    const std::string pl = plain_invariant_helpers(frag);
    test::require(count(pl, "[[clang::optnone]]") == 0, "plain drops every optnone");
    test::require(pl.find("return l * r;") != std::string::npos, "plain mul");
    test::require(pl.find("return l + r;") != std::string::npos, "plain add");
    test::require(pl.find("return l - r;") != std::string::npos, "plain sub");
    test::require(pl.find("res = fma(m[i - 1]") != std::string::npos, "matrix helper keeps fma loop");
    test::require(plain_invariant_helpers(kPlainVertex) == kPlainVertex, "plain: no helper = unchanged");

    // alpha-test block removal
    const auto na = remove_alpha_test_block(frag);
    test::require(na.has_value(), "alpha block found");
    test::require(na->find("discard_fragment") == std::string::npos, "discard removed");
    test::require(na->find("_203.at.x > 0.5") == std::string::npos, "alpha condition removed");
    test::require(na->find("return out;") != std::string::npos, "tail kept");
    test::require(na->find("out.outColor0 = float4(") != std::string::npos, "body kept");
    test::require(!remove_alpha_test_block(kPlainVertex).has_value(), "no block = nullopt");
    // a discard outside the alpha block stays
    std::string kill = frag;
    kill.replace(kill.find("    return out;"), 0, "    if (in.v0.x < 0.0) discard_fragment();\n");
    const auto nk = remove_alpha_test_block(kill);
    test::require(nk.has_value() && count(*nk, "discard_fragment") == 1, "shader KILL kept");

    // uniform offset of at: 256*16 + 15*16 = 4336
    const auto off = alpha_test_uniform_offset(frag);
    test::require(off.has_value() && *off == 4336, "at offset 4336");
    std::string img(4416, '\0');
    float on = 4.0f, offv = 0.0f;
    std::memcpy(img.data() + 4336, &offv, 4);
    test::require(alpha_test_inactive(frag, img.data(), img.size()), "at.x 0 = inactive");
    std::memcpy(img.data() + 4336, &on, 4);
    test::require(!alpha_test_inactive(frag, img.data(), img.size()), "at.x 4 = active");
    test::require(!alpha_test_inactive(frag, img.data(), 100), "short image = not provable");

    // modes, list, pass selection
    test::require(parse_mode(nullptr) == 0 && parse_mode("") == 0 && parse_mode("0") == 0, "mode off");
    test::require(parse_mode("1") == 1 && parse_mode("all") == 2, "mode 1 / all");
    const auto dir = std::filesystem::temp_directory_path() / "msl_shgen_test";
    std::filesystem::create_directories(dir);
    { std::ofstream f(dir / "l.txt"); f << "# comment\n00000000000000ab\n0xCD\n\nzz\n"; }
    const auto list = load_hash_list((dir / "l.txt").string().c_str());
    test::require(list.size() == 2 && list.count(0xab) && list.count(0xcd), "hash list parsed");
    // the value may also be the list itself (profile rows carry no paths)
    const auto inl = load_hash_list("00000000000000ab,0xcd 12");
    test::require(inl.size() == 3 && inl.count(0xab) && inl.count(0xcd) && inl.count(0x12), "inline hash list");
    test::require(load_hash_list("").empty() && load_hash_list(nullptr).empty(), "empty list");
    const char* tag = nullptr;
    test::require(fragment_passes(frag, 0x1, 0, {}, 0, {}, &tag) == frag && std::strcmp(tag, "none") == 0, "words off");
    test::require(fragment_passes(frag, 0x1, 1, list, 0, {}, &tag) == frag, "plain: unlisted untouched");
    test::require(fragment_passes(frag, 0xab, 1, list, 0, {}, &tag) == pl && std::strcmp(tag, "plain") == 0, "plain listed");
    test::require(fragment_passes(frag, 0x1, 2, {}, 0, {}, &tag) == pl, "plain all");
    test::require(fragment_passes(frag, 0xcd, 0, {}, 1, list, &tag) == in && std::strcmp(tag, "inline") == 0, "inline listed");
    test::require(fragment_passes(frag, 0xcd, 2, {}, 2, {}, &tag) == pl, "plain wins over inline");
    // macvtx: vertex-stage inline word. Same text transform as the fragment inline, list mode only ("all" is refused).
    {
        const std::string vsrc = kFrag;  // SPIRV-Cross helpers are the same in the vertex stage
        test::require(vertex_mode(nullptr) == 0 && vertex_mode("0") == 0 && vertex_mode("1") == 1, "vert mode basic");
        test::require(vertex_mode("all") == 1 && vertex_mode("2") == 1, "vert mode: all is refused (list mode)");
        const char* vt = nullptr;
        test::require(vertex_passes(vsrc, 0xcd, 0, list, &vt) == vsrc && std::strcmp(vt, "none") == 0, "vert off");
        test::require(vertex_passes(vsrc, 0x1, 1, list, &vt) == vsrc && std::strcmp(vt, "none") == 0, "vert unlisted untouched");
        test::require(vertex_passes(vsrc, 0xcd, 1, list, &vt) == in && std::strcmp(vt, "inline") == 0, "vert listed = inline text");
        test::require(vertex_passes(vsrc, 0xcd, 1, {}, &vt) == vsrc, "vert empty list = nothing");
        test::require(vertex_passes(kPlainVertex, 0xcd, 1, list, &vt) == kPlainVertex && std::strcmp(vt, "none") == 0,
                      "vert without helpers unchanged");
    }
    std::filesystem::remove_all(dir);
    std::puts("msl_shgen_test: ok");
    return 0;
}
