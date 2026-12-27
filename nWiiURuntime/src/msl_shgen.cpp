// macshgen: generic MSL text passes (see runtime/msl_shgen.h).
#include "runtime/msl_shgen.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <regex>

namespace nwii::runtime::msl::shgen {
namespace {
constexpr std::string_view kOptnone = "[[clang::optnone]] ";
constexpr std::string_view kHelperNames[] = {"spvFMul(", "spvFAdd(", "spvFSub(", "spvFMulVectorMatrix(",
                                             "spvFMulMatrixVector(", "spvFMulMatrixMatrix("};

// Removes "[[clang::optnone]] " where it starts a helper definition line.
std::string drop_optnone(std::string s) {
    size_t p = 0;
    while ((p = s.find(kOptnone, p)) != std::string::npos) {
        const size_t eol = s.find('\n', p);
        const std::string_view rest(s.data() + p, (eol == std::string::npos ? s.size() : eol) - p);
        bool helper = false;
        for (auto n : kHelperNames) helper = helper || rest.find(n) != std::string_view::npos;
        if (helper) s.erase(p, kOptnone.size());
        else p += kOptnone.size();
    }
    return s;
}
void replace_once(std::string& s, std::string_view from, std::string_view to) {
    const size_t p = s.find(from);
    if (p != std::string::npos) s.replace(p, from.size(), to);
}
// Index of the brace matching the '{' at `open`, npos if unbalanced.
size_t match_brace(std::string_view s, size_t open) {
    int depth = 0;
    for (size_t i = open; i < s.size(); ++i) {
        if (s[i] == '{') ++depth;
        else if (s[i] == '}' && --depth == 0) return i;
    }
    return std::string_view::npos;
}
}  // namespace

bool has_invariant_helpers(std::string_view msl) {
    return msl.find("[[clang::optnone]] T spvF") != std::string_view::npos;
}

std::string inline_invariant_helpers(std::string msl) {
    if (!has_invariant_helpers(msl)) return msl;
    return drop_optnone(std::move(msl));
}

std::string plain_invariant_helpers(std::string msl) {
    if (!has_invariant_helpers(msl)) return msl;
    replace_once(msl, "return fma(l, r, T(0));", "return l * r;");
    replace_once(msl, "return fma(T(1), l, r);", "return l + r;");
    replace_once(msl, "return fma(T(-1), r, l);", "return l - r;");
    return drop_optnone(std::move(msl));
}

std::optional<std::string> remove_alpha_test_block(std::string_view msl) {
    static const std::regex cond(R"(\n([ \t]*)if \((_[0-9]+)\.at\.x > 0\.5\)\s*\n\s*\{)");
    std::cmatch m;
    if (!std::regex_search(msl.data(), msl.data() + msl.size(), m, cond)) return std::nullopt;
    const size_t start = static_cast<size_t>(m.position(0)) + 1;  // keep the newline before
    const size_t open = static_cast<size_t>(m.position(0) + m.length(0)) - 1;
    const size_t close = match_brace(msl, open);
    if (close == std::string_view::npos) return std::nullopt;
    const std::string_view block = msl.substr(open, close - open);
    if (block.find("discard_fragment()") == std::string_view::npos) return std::nullopt;
    // only the alpha compare may live in the block: no stores to outputs
    if (block.find("out.") != std::string_view::npos &&
        std::regex_search(std::string(block), std::regex(R"(out\.[A-Za-z0-9_\.]+\s*=[^=])")))
        return std::nullopt;
    size_t end = close + 1;
    if (end < msl.size() && msl[end] == '\n') ++end;
    std::string out(msl.substr(0, start));
    out.append(msl.substr(end));
    return out;
}

std::optional<size_t> alpha_test_uniform_offset(std::string_view msl) {
    static const std::regex cond(R"(if \((_[0-9]+)\.at\.x > 0\.5\))");
    std::cmatch m;
    if (!std::regex_search(msl.data(), msl.data() + msl.size(), m, cond)) return std::nullopt;
    // the struct type of the register variable: "constant <Type>& _N [[buffer("
    const std::string var = m[1].str();
    const std::regex decl("constant ([A-Za-z0-9_]+)& " + var + R"( \[\[buffer)");
    std::cmatch d;
    if (!std::regex_search(msl.data(), msl.data() + msl.size(), d, decl)) return std::nullopt;
    const std::string head = "struct " + d[1].str() + "\n{";
    const size_t sp = msl.find(head);
    if (sp == std::string_view::npos) return std::nullopt;
    const size_t se = msl.find("};", sp);
    if (se == std::string_view::npos) return std::nullopt;
    size_t off = 0;
    std::string body(msl.substr(sp + head.size(), se - sp - head.size()));
    static const std::regex field(R"(^\s*(float4|uint4|int4)\s+([A-Za-z0-9_]+)(\[([0-9]+)\])?;\s*$)");
    size_t pos = 0;
    while (pos < body.size()) {
        size_t eol = body.find('\n', pos);
        if (eol == std::string::npos) eol = body.size();
        const std::string line = body.substr(pos, eol - pos);
        pos = eol + 1;
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        std::smatch f;
        if (!std::regex_match(line, f, field)) return std::nullopt;  // unknown member type: layout not understood
        if (f[2].str() == "at") return off;
        off += 16 * (f[4].matched ? std::strtoul(f[4].str().c_str(), nullptr, 10) : 1);
    }
    return std::nullopt;
}

bool alpha_test_inactive(std::string_view msl, const void* uniform, size_t size) {
    const auto off = alpha_test_uniform_offset(msl);
    if (!off || uniform == nullptr || *off + 4 > size) return false;
    float x;
    std::memcpy(&x, static_cast<const char*>(uniform) + *off, 4);
    return !(x > 0.5f);
}

int parse_mode(const char* value) {
    if (value == nullptr || value[0] == '\0' || value[0] == '0') return 0;
    if (std::strcmp(value, "all") == 0 || value[0] == '2') return 2;
    return 1;
}

std::unordered_set<uint64_t> load_hash_list(const char* path) {
    std::unordered_set<uint64_t> out;
    if (path == nullptr || path[0] == '\0') return out;
    if (std::strchr(path, '/') == nullptr && std::strchr(path, '.') == nullptr) {  // the value is the list itself
        const char* s = path;
        while (*s) {
            while (*s == ',' || *s == ' ' || *s == ':' || *s == '\t') ++s;
            if (!*s) break;
            char* end = nullptr;
            const unsigned long long v = std::strtoull(s, &end, 16);
            if (end == s) { ++s; continue; }
            out.insert(v);
            s = end;
        }
        return out;
    }
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        const size_t a = line.find_first_not_of(" \t\r");
        if (a == std::string::npos || line[a] == '#') continue;
        const char* s = line.c_str() + a;
        char* end = nullptr;
        const unsigned long long v = std::strtoull(s, &end, 16);
        if (end == s) continue;
        out.insert(v);
    }
    return out;
}

std::string fragment_passes(std::string msl, uint64_t hash, int plain_mode,
                            const std::unordered_set<uint64_t>& plain_list, int inline_mode,
                            const std::unordered_set<uint64_t>& inline_list, const char** applied) {
    if (applied) *applied = "none";
    auto on = [&](int mode, const std::unordered_set<uint64_t>& list) {
        return mode == 2 || (mode == 1 && list.count(hash) != 0);
    };
    if (!has_invariant_helpers(msl)) return msl;
    if (on(plain_mode, plain_list)) {
        if (applied) *applied = "plain";
        return plain_invariant_helpers(std::move(msl));
    }
    if (on(inline_mode, inline_list)) {
        if (applied) *applied = "inline";
        return inline_invariant_helpers(std::move(msl));
    }
    return msl;
}

int vertex_mode(const char* value) { return parse_mode(value) == 0 ? 0 : 1; }

std::string vertex_passes(std::string msl, uint64_t hash, int mode, const std::unordered_set<uint64_t>& list,
                          const char** applied) {
    if (applied) *applied = "none";
    if (mode == 0 || list.count(hash) == 0 || !has_invariant_helpers(msl)) return msl;
    if (applied) *applied = "inline";
    return inline_invariant_helpers(std::move(msl));
}

std::string vertex_passes_env(std::string msl, uint64_t hash) {
    static const int mode = vertex_mode(std::getenv("NWIIU_MSL_VERT_INLINE"));
    static const auto list = load_hash_list(std::getenv("NWIIU_MSL_VERT_INLINE_LIST"));
    if (mode == 0) return msl;
    static const bool announced = [&] {
        std::fprintf(stderr, "MSL-SHGEN-VERT: on list=%zu%s\n", list.size(),
                     parse_mode(std::getenv("NWIIU_MSL_VERT_INLINE")) == 2 ? " (all refused: list only)" : "");
        return true;
    }();
    (void)announced;
    static std::atomic<unsigned> applied_count{0};
    const char* tag = nullptr;
    std::string out = vertex_passes(std::move(msl), hash, mode, list, &tag);
    if (tag != nullptr && std::strcmp(tag, "none") != 0)
        std::fprintf(stderr, "MSL-SHGEN-VERT: applied=%s hash=%016llx n=%u\n", tag,
                     static_cast<unsigned long long>(hash), ++applied_count);
    return out;
}

std::string fragment_passes_env(std::string msl, uint64_t hash) {
    static const int plain_mode = parse_mode(std::getenv("NWIIU_MSL_FRAG_PLAIN"));
    static const int inline_mode = parse_mode(std::getenv("NWIIU_MSL_FRAG_INLINE"));
    static const auto plain_list = load_hash_list(std::getenv("NWIIU_MSL_FRAG_PLAIN_LIST"));
    static const auto inline_list = load_hash_list(std::getenv("NWIIU_MSL_FRAG_INLINE_LIST"));
    if (plain_mode == 0 && inline_mode == 0) return msl;
    static const bool announced = [&] {  // feature-presence line (review: the word is really on)
        std::fprintf(stderr, "MSL-SHGEN: on plain=%d inline=%d plain_list=%zu inline_list=%zu\n", plain_mode,
                     inline_mode, plain_list.size(), inline_list.size());
        return true;
    }();
    (void)announced;
    static std::atomic<unsigned> applied_count{0};
    const char* tag = nullptr;
    std::string out = fragment_passes(std::move(msl), hash, plain_mode, plain_list, inline_mode, inline_list, &tag);
    if (tag != nullptr && std::strcmp(tag, "none") != 0)
        std::fprintf(stderr, "MSL-SHGEN: applied=%s hash=%016llx n=%u\n", tag, static_cast<unsigned long long>(hash),
                     ++applied_count);
    return out;
}

}  // namespace nwii::runtime::msl::shgen
