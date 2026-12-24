#include "runtime/bpe_hook.h"
#include "runtime/nx_malloc_mode.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <map>
#include <span>
#include <stdexcept>
#include <string>

namespace nwii::runtime::bpe {
namespace {
std::atomic<uint64_t> g_calls{}, g_declined{}, g_inputs{}, g_outputs{};

// Guest instruction estimate per step of the guest loop (accounting only: the
// clock follows wall time; this keeps slices and budgets in proportion).
constexpr uint64_t kPerInput = 29;    // head test, stream bounds, fetch, table test
constexpr uint64_t kPerPush = 11;     // push pair + pop
constexpr uint64_t kPerLiteral = 12;  // output store + pop / loop test

uint32_t parse_reg(const std::string& v, std::string_view spec) {
    if (v.size() < 2 || v[0] != 'r') throw std::runtime_error("HLE hook '" + std::string(spec) + "': register must be r0..r31");
    const unsigned long n = std::strtoul(v.c_str() + 1, nullptr, 10);
    if (n > 31) throw std::runtime_error("HLE hook '" + std::string(spec) + "': register must be r0..r31");
    return static_cast<uint32_t>(n);
}
uint32_t parse_off(const std::string& v, std::string_view spec) {
    char* end = nullptr;
    const unsigned long n = std::strtoul(v.c_str(), &end, 0);
    if (end == v.c_str() || *end != '\0' || n > 0xFFFF) throw std::runtime_error("HLE hook '" + std::string(spec) + "': bad offset " + v);
    return static_cast<uint32_t>(n);
}
}  // namespace

bool is_bpe_hook(std::string_view name) {
    const size_t open = name.find('(');
    return (open == std::string_view::npos ? name : name.substr(0, open)) == "BpeLoop";
}

int mode() {
    const char* raw = std::getenv("NWIIU_HLE_BPE");
    if (raw == nullptr || raw[0] == '\0' || std::strcmp(raw, "0") == 0) return 0;
    return 1;
}

Params parse(std::string_view spec) {
    if (!is_bpe_hook(spec)) throw std::runtime_error("not a BpeLoop hook: " + std::string(spec));
    const size_t open = spec.find('(');
    if (open == std::string_view::npos || spec.back() != ')') throw std::runtime_error("HLE hook '" + std::string(spec) + "': needs parameters");
    std::map<std::string, std::string> kv;
    std::string_view body = spec.substr(open + 1, spec.size() - open - 2);
    while (!body.empty()) {
        const size_t comma = body.find(',');
        const std::string_view item = body.substr(0, comma);
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0) throw std::runtime_error("HLE hook '" + std::string(spec) + "': parameter needs key=value");
        kv[std::string(item.substr(0, eq))] = std::string(item.substr(eq + 1));
        body = comma == std::string_view::npos ? std::string_view{} : body.substr(comma + 1);
    }
    Params p;
    const auto need = [&](const char* k) {
        const auto it = kv.find(k);
        if (it == kv.end()) throw std::runtime_error("HLE hook '" + std::string(spec) + "': missing parameter " + k);
        std::string v = it->second;
        kv.erase(it);
        return v;
    };
    p.ctx = parse_reg(need("ctx"), spec);
    p.count = parse_reg(need("count"), spec);
    p.stack = parse_reg(need("stack"), spec);
    p.left = parse_off(need("left"), spec);
    p.right = parse_off(need("right"), spec);
    for (const auto& f : {std::pair<const char*, uint32_t*>{"stream", &p.stream}, {"out", &p.out}, {"size", &p.size},
                    {"rem", &p.rem}, {"ptr", &p.ptr}, {"pos", &p.pos}}) {
        if (const auto it = kv.find(f.first); it != kv.end()) {
            *f.second = parse_off(it->second, spec);
            kv.erase(it);
        }
    }
    if (!kv.empty()) throw std::runtime_error("HLE hook '" + std::string(spec) + "': unknown parameter " + kv.begin()->first);
    return p;
}

bool expand_byte(uint8_t c, const uint8_t* left, const uint8_t* right, std::vector<uint8_t>& out,
                 uint32_t& pushes) {
    std::array<uint8_t, kMaxDepth> st;
    uint32_t n = 0;
    st[n++] = c;
    while (n != 0) {
        const uint8_t v = st[--n];
        const uint8_t l = left[v];
        if (l == v) {
            out.push_back(v);
        } else {
            if (n + 2 > kMaxDepth) return false;
            st[n++] = right[v];
            st[n++] = l;
            ++pushes;
        }
    }
    return true;
}

Outcome run(const Params& p, CPUContext& cpu, GuestMemory& m, uint32_t hook, uint64_t limit) {
    Outcome o;
    g_calls.fetch_add(1, std::memory_order_relaxed);
    const auto decline = [&](const char* why) {
        g_declined.fetch_add(1, std::memory_order_relaxed);
        o.why = why;
        return o;
    };
    if (cpu.gpr[p.stack] != 0) return decline("stack");
    uint32_t count = cpu.gpr[p.count];
    if (count == 0) return decline("count0");
    const uint32_t ctx = cpu.gpr[p.ctx];
    const uint32_t sp = cpu.gpr[1];
    // All reads first; nothing is written until the result is known.
    std::array<uint8_t, 256> left{}, right{};
    const uint32_t stream = m.read32(ctx + p.stream, hook);
    const uint32_t out_ptr = m.read32(ctx + p.out, hook);
    const uint32_t size = m.read32(stream + p.size, hook);
    uint32_t rem = m.read32(stream + p.rem, hook);
    uint32_t ptr = m.read32(stream + p.ptr, hook);
    uint32_t pos = m.read32(stream + p.pos, hook);
    if (pos >= size) return decline("eof");
    if (rem == 0) return decline("refill");
    m.read_bytes(sp + p.left, left, hook);
    m.read_bytes(sp + p.right, right, hook);
    uint32_t avail = std::min({count, rem, size - pos});
    // nxmalloc NWIIU_NX_MALLOC=1: per-thread scratch kept between calls (two heap allocations per call before).
    thread_local std::vector<uint8_t> t_in, t_out;
    std::vector<uint8_t> in_local, out_local;
    const bool reuse = nxmalloc::on();
    std::vector<uint8_t>& in = reuse ? t_in : in_local;
    std::vector<uint8_t>& out = reuse ? t_out : out_local;
    in.resize(avail);
    m.read_bytes(ptr, in, hook);
    out.clear();
    out.reserve(static_cast<size_t>(avail) * 4);
    uint64_t instr = 0;
    uint32_t used = 0;
    for (; used < avail; ++used) {
        const size_t before = out.size();
        uint32_t pushes = 0;
        if (!expand_byte(in[used], left.data(), right.data(), out, pushes)) {
            out.resize(before);
            break;  // the guest code expands this byte itself
        }
        instr += kPerInput + kPerPush * pushes + kPerLiteral * (out.size() - before);
    }
    // The whole buffered input is decoded per call (it used to stop at the
    // scheduler quantum, ~150 bytes per call). Guest-visible state is the same
    // at every hand-back point; only the charged instructions are capped to
    // the quantum so one call cannot overdraw a slice.
    if (instr > limit) instr = limit;
    if (used == 0) return decline("depth");
    // Apply: output bytes, output pointer, stream fields, registers.
    if (!out.empty()) {
        if (!m.write_bytes_bulk(out_ptr, out, hook)) m.write_bytes(out_ptr, out, hook);
    }
    m.write32(ctx + p.out, out_ptr + static_cast<uint32_t>(out.size()), hook);
    m.write32(stream + p.ptr, ptr + used, hook);
    m.write32(stream + p.rem, rem - used, hook);
    m.write32(stream + p.pos, pos + used, hook);
    cpu.gpr[p.count] = count - used;
    cpu.gpr[p.stack] = 0;
    cpu.instruction_count += instr;
    o.ok = true;
    o.inputs = used;
    o.outputs = static_cast<uint32_t>(out.size());
    o.count = instr;
    g_inputs.fetch_add(used, std::memory_order_relaxed);
    g_outputs.fetch_add(out.size(), std::memory_order_relaxed);
    return o;
}

Stats stats() {
    return {g_calls.load(), g_declined.load(), g_inputs.load(), g_outputs.load()};
}
void reset_stats() {
    g_calls = 0;
    g_declined = 0;
    g_inputs = 0;
    g_outputs = 0;
}

}  // namespace nwii::runtime::bpe
