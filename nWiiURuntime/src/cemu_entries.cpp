#include "runtime/cemu_entries.h"

#include "runtime/pm4_shader.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

namespace nwii::runtime::cemu {
namespace {
constexpr char kMagic[8] = {'N', 'W', 'C', 'E', '0', '0', '0', '1'};
constexpr uint32_t kMaxEntries = 4u << 20;
constexpr uint32_t kMaxRegs = 0x10000;
constexpr uint32_t kMaxPrograms = 8;
constexpr uint32_t kMaxProgram = 128u << 20;

struct Cursor {
    std::span<const uint8_t> b;
    size_t pos = 0;
    bool bad = false;
    template <typename T>
    T get() {
        T v{};
        if (pos + sizeof(T) > b.size()) {
            bad = true;
            return v;
        }
        std::memcpy(&v, b.data() + pos, sizeof(T));  // little endian host (arm64 / x86-64)
        pos += sizeof(T);
        return v;
    }
    bool take(size_t n, std::vector<uint8_t>& out) {
        if (n > b.size() - pos) {
            bad = true;
            return false;
        }
        out.assign(b.begin() + static_cast<std::ptrdiff_t>(pos), b.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
        return true;
    }
};

template <typename T>
void put(std::vector<uint8_t>& out, T v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    out.insert(out.end(), p, p + sizeof(T));
}
}  // namespace

const std::vector<uint8_t>* Entry::program(Role r) const {
    for (const auto& [role, bytes] : programs) {
        if (role == r) {
            return &bytes;
        }
    }
    return nullptr;
}

std::string parse_entries(std::span<const uint8_t> bytes, std::vector<Entry>& out) {
    if (bytes.size() < 12 || std::memcmp(bytes.data(), kMagic, 8) != 0) {
        return "not an NWCE export";
    }
    Cursor c{bytes, 8};
    const uint32_t count = c.get<uint32_t>();
    if (count > kMaxEntries) {
        return "entry count out of range";
    }
    std::vector<Entry> all;
    all.reserve(count);
    for (uint32_t k = 0; k < count && !c.bad; ++k) {
        Entry e;
        const uint8_t kind = c.get<uint8_t>();
        if (kind > 3) {
            return "unknown entry kind";
        }
        e.kind = static_cast<Kind>(kind);
        e.base = c.get<uint64_t>();
        e.aux = c.get<uint64_t>();
        const uint8_t mask = c.get<uint8_t>();
        for (int i = 0; i < 3; ++i) {
            Link l{c.get<uint64_t>(), c.get<uint64_t>()};
            if (mask & (1u << i)) {
                e.links[i] = l;
            }
        }
        const uint32_t nregs = c.get<uint32_t>();
        if (nregs > kMaxRegs) {
            return "register count out of range";
        }
        for (uint32_t i = 0; i < nregs && !c.bad; ++i) {
            const uint32_t a = c.get<uint32_t>();
            e.regs[a] = c.get<uint32_t>();
        }
        const uint32_t nprog = c.get<uint32_t>();
        if (nprog > kMaxPrograms) {
            return "program count out of range";
        }
        for (uint32_t i = 0; i < nprog && !c.bad; ++i) {
            const uint8_t role = c.get<uint8_t>();
            const uint32_t size = c.get<uint32_t>();
            if (role > 4 || size > kMaxProgram) {
                return "bad program record";
            }
            std::vector<uint8_t> data;
            if (!c.take(size, data)) {
                break;
            }
            e.programs.emplace_back(static_cast<Role>(role), std::move(data));
        }
        e.flag = c.get<uint8_t>();
        e.ring = c.get<uint16_t>();
        all.push_back(std::move(e));
    }
    if (c.bad) {
        return "truncated export";
    }
    if (c.pos != bytes.size()) {
        return "trailing bytes";
    }
    out = std::move(all);
    return {};
}

std::string read_entries(const std::filesystem::path& file, std::vector<Entry>& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return "cannot open " + file.string();
    }
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    return parse_entries(bytes, out);
}

std::vector<uint8_t> serialize_entries(const std::vector<Entry>& entries) {
    std::vector<uint8_t> out(kMagic, kMagic + 8);
    put<uint32_t>(out, static_cast<uint32_t>(entries.size()));
    for (const auto& e : entries) {
        put<uint8_t>(out, static_cast<uint8_t>(e.kind));
        put<uint64_t>(out, e.base);
        put<uint64_t>(out, e.aux);
        uint8_t mask = 0;
        for (int i = 0; i < 3; ++i) {
            mask |= e.links[i] ? static_cast<uint8_t>(1u << i) : uint8_t{0};
        }
        put<uint8_t>(out, mask);
        for (const auto& l : e.links) {
            put<uint64_t>(out, l ? l->base : 0);
            put<uint64_t>(out, l ? l->aux : 0);
        }
        put<uint32_t>(out, static_cast<uint32_t>(e.regs.size()));
        for (const auto& [a, v] : e.regs) {
            put<uint32_t>(out, a);
            put<uint32_t>(out, v);
        }
        put<uint32_t>(out, static_cast<uint32_t>(e.programs.size()));
        for (const auto& [role, data] : e.programs) {
            put<uint8_t>(out, static_cast<uint8_t>(role));
            put<uint32_t>(out, static_cast<uint32_t>(data.size()));
            out.insert(out.end(), data.begin(), data.end());
        }
        put<uint8_t>(out, e.flag);
        put<uint16_t>(out, e.ring);
    }
    return out;
}

std::optional<std::vector<uint32_t>> vertex_words(const Entry& e, std::optional<uint32_t> semantic_count) {
    pm4::DecodedList list;
    for (const auto& [a, v] : e.regs) {
        if (a >= 0xA000 && a < 0xB000) {
            list.ctx[a - 0xA000] = v;
        }
    }
    if (semantic_count) {  // registers past the shader's own table are not part of it
        for (uint32_t i = *semantic_count; i < 32; ++i) {
            list.ctx.erase(0xE0 + i);
        }
    }
    const auto o = pm4::synth_vertex(list);
    if (!o) {
        return std::nullopt;
    }
    const auto regs = pm4::vs_regs(*o);
    return std::vector<uint32_t>(regs.begin(), regs.end());
}

std::optional<std::vector<LatteVertexInput>> vertex_inputs(const Entry& e, std::span<const uint32_t> vs_words) {
    const auto* fetch = e.program(Role::fetch);
    if (fetch == nullptr || fetch->empty()) {
        return std::nullopt;
    }
    try {
        return latte_vertex_inputs(*fetch, vs_words);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::vector<plist::SigRecord> signatures(const std::vector<Entry>& entries, SigStats* stats) {
    SigStats s;
    std::vector<plist::SigRecord> all;
    for (const auto& e : entries) {
        if (e.kind != Kind::vertex) {
            continue;
        }
        ++s.vertex_entries;
        const auto* vs = e.program(Role::vertex);
        const auto words = vertex_words(e);
        if (vs == nullptr || !words || e.program(Role::fetch) == nullptr) {
            ++s.no_fetch;
            continue;
        }
        auto inputs = vertex_inputs(e, *words);
        if (!inputs) {
            ++s.fetch_failed;
            continue;
        }
        all.push_back({shcache::program_id(*vs), std::move(*inputs)});
    }
    auto out = plist::canonical_signatures(std::move(all));
    s.signatures = out.size();
    if (stats != nullptr) {
        *stats = s;
    }
    return out;
}

Missing missing_programs(const std::vector<Entry>& entries, const std::set<shcache::ShaderKey>& have_vs,
                         const std::set<shcache::ShaderKey>& have_ps) {
    std::set<shcache::ShaderKey> vs, ps;
    for (const auto& e : entries) {
        if (const auto* p = e.program(Role::vertex); p != nullptr) {
            if (const auto id = shcache::program_id(*p); have_vs.count(id) == 0) vs.insert(id);
        }
        if (const auto* p = e.program(Role::pixel); p != nullptr) {
            if (const auto id = shcache::program_id(*p); have_ps.count(id) == 0) ps.insert(id);
        }
    }
    return Missing{{vs.begin(), vs.end()}, {ps.begin(), ps.end()}};
}

}  // namespace nwii::runtime::cemu
