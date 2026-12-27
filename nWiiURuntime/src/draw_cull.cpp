// nxcull NWIIU_NX_DRAW_CULL (draw_cull.h): position-slice proof, affine map, box test, verify.
#include "runtime/draw_cull.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace nwii::runtime::drawcull {
namespace {

using socpu::Op;

bool is_cnd(Op op) { return op >= Op::CndE && op <= Op::CndGei; }
bool is_int(Op op) { return op == Op::IMul || op == Op::IAdd || op == Op::Shl || op == Op::Shr || op == Op::Sar; }
float f32(uint32_t v) { return std::bit_cast<float>(v); }

// The scalar slots the vertex code and the stores read, closed over the scalar code.
std::vector<bool> used_scalars(const socpu::Program& p) {
    std::vector<bool> used(p.scalar_init.size(), false);
    const auto mark = [&](const socpu::Operand& o) {
        if (o.scalar && o.index < used.size()) used[o.index] = true;
    };
    for (const auto& ins : p.code) {
        if (ins.op == Op::Load || ins.op == Op::Vid) continue;  // a / b are slot / component there
        mark(ins.a);
        mark(ins.b);
        if (is_cnd(ins.op)) mark(ins.c);
    }
    for (const auto& st : p.stores) mark(st.src);
    for (size_t i = p.scalar_code.size(); i-- > 0;) {
        const auto& ins = p.scalar_code[i];
        if (ins.dst >= used.size() || !used[ins.dst]) continue;
        mark(ins.a);
        if (ins.op != Op::Neg && ins.op != Op::Abs) mark(ins.b);
        if (is_cnd(ins.op)) mark(ins.c);
    }
    return used;
}

}  // namespace

Slice prove(socpu::Program program) {
    Slice s;
    if (!program.ok()) {
        s.why = kParse;
        s.detail = program.error;
        s.program = std::move(program);
        return s;
    }
    bool have[3] = {};
    for (const auto& st : program.stores)
        if (st.buffer == 0 && st.offset < 3) have[st.offset] = true;
    if (!have[0] || !have[1] || !have[2]) {
        s.why = kNoPos;
        s.program = std::move(program);
        return s;
    }
    for (const auto& ins : program.code) {
        switch (ins.op) {
        case Op::Load:
            if (s.slot >= 0 && static_cast<uint32_t>(s.slot) != ins.a.index) s.why = kTwoInputs;
            s.slot = ins.a.index;
            s.comps |= 1u << (ins.b.index & 3u);
            if (ins.b.index > 3) s.why = kParse;
            break;
        case Op::Vid: s.why = kVid; break;
        case Op::Add: break;
        case Op::Mul:
        case Op::Mul0:
            if (!ins.a.scalar && !ins.b.scalar) s.why = kProduct;
            break;
        case Op::Neg: break;
        case Op::Abs: s.why = kAbs; break;
        default: s.why = is_cnd(ins.op) ? kSelect : kIntOp; break;
        }
        if (s.why != kOk) break;
    }
    const auto used = used_scalars(program);
    uint32_t ops = static_cast<uint32_t>(program.code.size());
    for (const auto& ins : program.scalar_code) ops += ins.dst < used.size() && used[ins.dst];
    s.ops = ops + 4;  // + the plane function's own add, + stores, slack
    s.program = std::move(program);
    if (s.why != kOk) s.slot = -1;
    return s;
}

Slice prove_text(std::string_view glsl) {
    socpu::CompileOptions o;
    o.poison_dead = true;
    return prove(socpu::compile(glsl, o));
}

double gamma(uint32_t n) {
    const double u = std::ldexp(1.0, -24);
    const double nu = static_cast<double>(n) * u;
    return nu / (1.0 - nu);
}

double margin(double mag, uint32_t ops) {
    return std::max(std::ldexp(1.0, -10), 8.0 * gamma(ops)) * mag + std::ldexp(1.0, -20);
}

bool reconstruct(const Slice& s, const uint32_t* uniforms, size_t words, Map& out, Why* why) {
    const auto fail = [&](Why w) {
        if (why) *why = w;
        return false;
    };
    if (!s.ok()) return fail(s.why);
    const auto& p = s.program;
    thread_local std::vector<uint32_t> val;
    if (uniforms == nullptr || !socpu::eval_scalars(p, uniforms, words, val)) return fail(kUniforms);
    const size_t n = p.scalar_init.size();
    thread_local std::vector<double> mag;
    thread_local std::vector<uint8_t> exact;
    mag.assign(n, 0.0);
    exact.assign(n, 1);
    for (size_t i = 0; i < n; ++i) mag[i] = std::fabs(static_cast<double>(f32(val[i])));
    const auto used = used_scalars(p);
    const double tolf = 4.0 * gamma(s.ops);
    for (const auto& ins : p.scalar_code) {
        const uint32_t d = ins.dst;
        if (d >= n || !used[d]) continue;
        const uint32_t a = ins.a.index, b = ins.b.index, c = ins.c.index;
        switch (ins.op) {
        case Op::Add:
            mag[d] = mag[a] + mag[b];
            exact[d] = 0;
            break;
        case Op::Mul:
        case Op::Mul0:
            mag[d] = mag[a] * mag[b];
            exact[d] = 0;
            break;
        case Op::Neg:
        case Op::Abs:
            mag[d] = mag[a];
            exact[d] = exact[a];
            break;
        default:
            if (is_int(ins.op)) {
                if (!exact[a] || !exact[b]) return fail(kAmbiguous);
                exact[d] = 1;  // mag[d] = |value| (set above)
            } else {           // CND select: the condition must pick the GPU's branch
                const bool int_cond = ins.op >= Op::CndEi;
                if (!exact[a]) {
                    if (int_cond) return fail(kAmbiguous);
                    const double av = std::fabs(static_cast<double>(f32(val[a])));
                    if (!(av > tolf * mag[a] + std::ldexp(1.0, -100))) return fail(kAmbiguous);
                }
                const uint32_t pick = val[d] == val[b] ? b : c;  // same bits: either is the value
                mag[d] = std::max(mag[pick], std::fabs(static_cast<double>(f32(val[d]))));
                exact[d] = exact[pick];
            }
            break;
        }
    }
    // vertex code, symbolically (physical columns are reused in program order)
    thread_local std::vector<Aff> col;
    col.assign(std::max<size_t>(1, p.columns), Aff{});
    const auto operand = [&](const socpu::Operand& o, Aff& r) {
        if (o.scalar) {
            r = Aff{};
            r.c[0] = static_cast<double>(f32(val[o.index]));
            r.m[0] = mag[o.index];
        } else {
            r = col[o.index];
        }
    };
    Aff a, b;
    for (const auto& ins : p.code) {
        Aff r{};
        switch (ins.op) {
        case Op::Load:
            r.c[1 + (ins.b.index & 3u)] = 1.0;
            r.m[1 + (ins.b.index & 3u)] = 1.0;
            break;
        case Op::Add:
            operand(ins.a, a);
            operand(ins.b, b);
            for (int k = 0; k < 5; ++k) r.c[k] = a.c[k] + b.c[k], r.m[k] = a.m[k] + b.m[k];
            break;
        case Op::Mul:
        case Op::Mul0: {
            // exactly one operand is a scalar (prove); latte_mul0 differs from the IEEE product
            // only where one side is 0 (value 0 either way) or the scalar is inf/NaN (rejected below)
            const socpu::Operand& so = ins.a.scalar ? ins.a : ins.b;
            operand(ins.a.scalar ? ins.b : ins.a, a);
            const double u = static_cast<double>(f32(val[so.index])), um = mag[so.index];
            for (int k = 0; k < 5; ++k) r.c[k] = u * a.c[k], r.m[k] = um * a.m[k];
            break;
        }
        case Op::Neg:
            operand(ins.a, a);
            for (int k = 0; k < 5; ++k) r.c[k] = -a.c[k], r.m[k] = a.m[k];
            break;
        default: return fail(kParse);  // prove() rejected every other form
        }
        col[ins.dst] = r;
    }
    Aff* dst[3] = {&out.x, &out.y, &out.w};
    for (const auto& st : p.stores) {
        if (st.buffer != 0 || st.offset >= 3) continue;
        operand(st.src, *dst[st.offset]);
    }
    for (const Aff* f : dst)
        for (int k = 0; k < 5; ++k)
            if (!std::isfinite(f->c[k]) || !std::isfinite(f->m[k])) return fail(kNonFinite);
    out.ops = s.ops;
    if (why) *why = kOk;
    return true;
}

int test_box(const Map& map, const Box& box, double slack) {
    for (int c = 0; c < 4; ++c)
        if ((box.comps >> c) & 1u)
            if (!std::isfinite(box.lo[c]) || !std::isfinite(box.hi[c]) || box.lo[c] > box.hi[c]) return -1;
    for (int plane = 0; plane < 4; ++plane) {
        const Aff& a = plane < 2 ? map.x : map.y;
        const double sign = (plane & 1) ? 1.0 : -1.0;
        double hi = map.w.c[0] + sign * a.c[0];
        double mag = map.w.m[0] + a.m[0];
        bool ok = true;
        for (int c = 0; c < 4 && ok; ++c) {
            const double k = map.w.c[1 + c] + sign * a.c[1 + c];
            const double km = map.w.m[1 + c] + a.m[1 + c];
            if (k == 0.0 && km == 0.0) continue;
            if (((box.comps >> c) & 1u) == 0) {
                ok = false;  // a component the box does not bound
                break;
            }
            const double lo = box.lo[c], up = box.hi[c];
            hi += k > 0.0 ? k * up : k * lo;
            mag += km * std::max(std::fabs(lo), std::fabs(up));
        }
        if (!ok || !std::isfinite(hi) || !std::isfinite(mag)) continue;
        if (hi < -slack * margin(mag, map.ops)) return plane;
    }
    return -1;
}

bool bounds(std::span<const uint8_t> data, uint32_t pitch, uint32_t comps, std::span<const uint32_t> idx,
            Box& out) {
    out = Box{};
    out.comps = comps & 0xFu;
    if (pitch == 0 || pitch % 4 != 0) return false;
    const size_t verts = data.size() / pitch;
    for (int c = 0; c < 4; ++c)
        if (((comps >> c) & 1u) && uint32_t(c) * 4u + 4u > pitch) return false;
    float lo[4], hi[4];
    for (int c = 0; c < 4; ++c) lo[c] = INFINITY, hi[c] = -INFINITY;
    bool any = false;
    bool bad = false;
    const auto take = [&](size_t v) {
        const uint8_t* q = data.data() + v * pitch;
        for (int c = 0; c < 4; ++c) {
            if (((comps >> c) & 1u) == 0) continue;
            float f;
            std::memcpy(&f, q + c * 4, 4);
            if (!std::isfinite(f)) bad = true;
            lo[c] = std::min(lo[c], f);
            hi[c] = std::max(hi[c], f);
        }
        any = true;
    };
    if (idx.empty()) {
        for (size_t v = 0; v < verts; ++v) take(v);
    } else {
        for (uint32_t v : idx) {
            if (v >= verts) return false;
            take(v);
        }
    }
    if (!any || bad) return false;
    for (int c = 0; c < 4; ++c) out.lo[c] = lo[c], out.hi[c] = hi[c];
    return true;
}

uint64_t verify_outside(const Slice& s, const uint32_t* uniforms, size_t words, std::span<const uint8_t> data,
                        uint32_t pitch, int plane, std::span<const uint32_t> idx) {
    if (!s.ok() || plane < 0 || plane > 3) return UINT64_MAX;
    const uint32_t verts = pitch == 0 ? 0u : static_cast<uint32_t>(data.size() / pitch);
    if (verts == 0) return UINT64_MAX;
    // every slot the front end saw a load of (dead ones too: run() checks input_slots), unread = null plane
    std::vector<const uint32_t*> planes(std::max<size_t>({size_t{1}, size_t(s.program.input_slots),
                                                          s.slot >= 0 ? size_t(s.slot) + 1 : size_t{1}}),
                                        nullptr);
    std::vector<uint32_t> plane_words(planes.size(), 0);
    thread_local std::vector<uint32_t> copy;  // aligned word copy of the stream
    copy.resize(data.size() / 4);
    std::memcpy(copy.data(), data.data(), copy.size() * 4);
    if (s.slot >= 0) {
        planes[s.slot] = copy.data();
        plane_words[s.slot] = pitch / 4;
    }
    socpu::Job job;
    job.slots = static_cast<uint32_t>(planes.size());
    job.planes = planes.data();
    job.plane_words = plane_words.data();
    job.uniforms = uniforms;
    job.uniform_words = words;
    job.vertices = verts;
    job.stride = {3, 0, 0, 0};
    thread_local std::vector<uint32_t> out;
    out.assign(size_t{verts} * 3, 0);
    job.out = out.data();
    job.out_words = out.size();
    if (!socpu::run(s.program, job)) return UINT64_MAX;
    uint64_t bad = 0;
    const auto check = [&](uint32_t v) {
        const float x = f32(out[v * 3 + 0]), y = f32(out[v * 3 + 1]), w = f32(out[v * 3 + 2]);
        if (!(plane_value(plane, x, y, w) < 0.0f)) ++bad;
    };
    if (idx.empty()) {
        for (uint32_t v = 0; v < verts; ++v) check(v);
    } else {
        for (uint32_t v : idx) {
            if (v >= verts) return UINT64_MAX;
            check(v);
        }
    }
    return bad;
}

void Stats::note_class(uint32_t key, bool would_drop) {
    for (auto& c : cls) {
        if (c.draws != 0 && c.key != key) continue;
        c.key = key;
        ++c.draws;
        c.would += would_drop;
        return;
    }
    ++other_draws;
    other_would += would_drop;
}

std::string format_line(const Stats& s, Mode mode, uint64_t swap, double frames) {
    const double f = frames > 0 ? frames : 1.0;
    const auto pct = [](uint64_t a, uint64_t b) { return b ? 100.0 * double(a) / double(b) : 0.0; };
    char buf[1024];
    int n = std::snprintf(buf, sizeof buf,
                          "cull: swap=%llu mode=%s draws/f=%.1f elig/f=%.1f proven_vs%%=%.1f bounds%%=%.1f "
                          "would/f=%.1f would%%=%.1f dropped/f=%.1f kept(clear/query)/f=%.1f/%.1f slice_us/f=%.1f "
                          "slices=%llu cullbad=%llu verified=%llu",
                          static_cast<unsigned long long>(swap), mode_name(mode), s.draws / f, s.eligible / f,
                          pct(s.proven, s.eligible), pct(s.bounded, s.eligible), s.would / f,
                          pct(s.would, s.draws), s.dropped / f, s.kept_clear / f, s.kept_query / f,
                          s.slice_ns / 1000.0 / f, static_cast<unsigned long long>(s.slices),
                          static_cast<unsigned long long>(s.cullbad), static_cast<unsigned long long>(s.verified));
    std::string line(buf, n > 0 ? size_t(n) : 0);
    // by target class, most draws first
    Stats::Class c[8];
    std::copy(std::begin(s.cls), std::end(s.cls), c);
    std::sort(std::begin(c), std::end(c), [](const auto& a, const auto& b) { return a.draws > b.draws; });
    line += " by_class(";
    bool first = true;
    for (const auto& k : c) {
        if (k.draws == 0) continue;
        std::snprintf(buf, sizeof buf, "%s%ux%u:%.1f/%.1f", first ? "" : " ", k.key >> 16, k.key & 0xFFFFu,
                      k.would / f, k.draws / f);
        line += buf;
        first = false;
    }
    if (s.other_draws) {
        std::snprintf(buf, sizeof buf, "%sother:%.1f/%.1f", first ? "" : " ", s.other_would / f,
                      s.other_draws / f);
        line += buf;
    }
    line += ") why/f(";
    first = true;
    for (uint32_t w = 1; w < kWhyCount; ++w) {
        if (s.why[w] == 0) continue;
        std::snprintf(buf, sizeof buf, "%s%s=%.1f", first ? "" : " ", why_name(w), s.why[w] / f);
        line += buf;
        first = false;
    }
    line += ")";
    return line;
}

}  // namespace nwii::runtime::drawcull
