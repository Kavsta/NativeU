#include "shader_preds.h"

#include <shaderc/shaderc.hpp>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <regex>
#include <set>

namespace nwii::nx {
namespace {
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}
size_t indent_of(const std::string& s) {
    size_t n = 0;
    while (n < s.size() && s[n] == ' ') ++n;
    return n;
}
std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at <= text.size()) {
        const size_t nl = text.find('\n', at);
        if (nl == std::string::npos) {
            if (at < text.size()) out.push_back(text.substr(at));
            break;
        }
        out.push_back(text.substr(at, nl - at));
        at = nl + 1;
    }
    return out;
}
bool has_word(const std::string& line, const std::string& word) {
    for (size_t at = line.find(word); at != std::string::npos; at = line.find(word, at + 1)) {
        const bool l = at == 0 || !(std::isalnum(uint8_t(line[at - 1])) || line[at - 1] == '_');
        const size_t e = at + word.size();
        const bool r = e >= line.size() || !(std::isalnum(uint8_t(line[e])) || line[e] == '_');
        if (l && r) return true;
    }
    return false;
}

// PsRegs layout: member name -> byte offset (std140, every member a vec4 / uvec4 / ivec4 or an array of them).
struct Block {
    bool ok = false;
    std::string instance;  // spirv-cross names the anonymous block instance (_215); empty = members unqualified
    std::map<std::string, std::pair<uint32_t, uint32_t>> members;  // name -> (offset, element count)
};
Block parse_block(const std::string& glsl) {
    Block b;
    static const std::regex head(R"(uniform\s+PsRegs\s*\{([^}]*)\}\s*(\w*)\s*;)");
    std::smatch m;
    if (!std::regex_search(glsl, m, head)) return b;
    b.instance = m[2].str();
    const std::string body = m[1].str();
    static const std::regex member(R"(^\s*(\w+)\s+(\w+)\s*(?:\[\s*(\d+)\s*\])?\s*;\s*$)");
    uint32_t off = 0;
    for (const auto& line : split_lines(body)) {
        if (trim(line).empty()) continue;
        std::smatch mm;
        if (!std::regex_match(line, mm, member)) return b;
        const std::string type = mm[1].str();
        if (type != "vec4" && type != "uvec4" && type != "ivec4") return b;
        const uint32_t count = mm[3].matched ? uint32_t(std::strtoul(mm[3].str().c_str(), nullptr, 10)) : 1u;
        b.members[mm[2].str()] = {off, count};
        off += 16 * count;
    }
    b.ok = !b.members.empty();
    return b;
}

// `bool predN_M = <expr>;` -> uniform-only? simple (one register vs a constant)?
struct PredInfo {
    bool uniform = false;
    bool simple = false;
    predcensus::Pred pred{};
};

bool parse_number(std::string s, predcensus::Kind kind, uint32_t& bits) {
    while (s.size() >= 2 && s.front() == '(' && s.back() == ')') s = trim(s.substr(1, s.size() - 2));
    if (s.empty()) return false;
    static const std::regex num(R"(^-?(\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?[uUfF]?$)");
    if (!std::regex_match(s, num)) return false;
    const bool is_float = s.find_first_of(".eE") != std::string::npos;
    if (kind == predcensus::Kind::f32) {
        const float f = std::strtof(s.c_str(), nullptr);
        std::memcpy(&bits, &f, 4);
        return true;
    }
    if (is_float) return false;  // an int compare against a float literal does not happen in our text
    const long long v = std::strtoll(s.c_str(), nullptr, 10);
    bits = uint32_t(int64_t(v));
    return true;
}

PredInfo classify(const std::string& expr, const Block& block) {
    PredInfo info;
    const std::string q = block.instance.empty() ? "" : block.instance + "\\.";
    // register component reference: _215.b[4].z
    const std::regex ref(q + R"((\w+)\s*\[\s*(\d+)\s*\]\s*\.\s*([xyzw]))");
    // uniform-only: nothing but register references, the bit casts, numbers and operators
    {
        std::string rest = std::regex_replace(expr, ref, "@");
        rest = std::regex_replace(rest, std::regex(R"(\b(floatBitsToInt|floatBitsToUint|int|uint|float)\b)"), "");
        rest = std::regex_replace(rest, std::regex(R"(\b\d+\.?\d*(?:[eE][-+]?\d+)?[uUfF]?\b)"), "");
        bool letters = false;
        for (char c : rest) letters |= std::isalpha(uint8_t(c)) || c == '_' || c == '[' || c == '.';
        info.uniform = !letters && rest.find('@') != std::string::npos;
    }
    if (!info.uniform) return info;
    // simple: [cast(]ref[)] OP number, or number OP [cast(]ref[)]
    static const std::regex cmp(R"(^(.*?)\s*(==|!=|<=|>=|<|>)\s*(.*)$)");
    std::smatch m;
    if (!std::regex_match(expr, m, cmp)) return info;
    std::string lhs = trim(m[1].str()), rhs = trim(m[3].str());
    predcensus::Op op;
    const std::string o = m[2].str();
    op = o == "==" ? predcensus::Op::eq : o == "!=" ? predcensus::Op::ne : o == "<" ? predcensus::Op::lt
         : o == "<=" ? predcensus::Op::le : o == ">" ? predcensus::Op::gt : predcensus::Op::ge;
    const std::regex side("^(?:(floatBitsToInt|floatBitsToUint)\\s*\\(\\s*" + q + R"((\w+)\s*\[\s*(\d+)\s*\]\s*\.\s*([xyzw])\s*\)|)" +
                          q + R"((\w+)\s*\[\s*(\d+)\s*\]\s*\.\s*([xyzw]))$)");
    std::smatch r;
    std::string number;
    if (std::regex_match(lhs, r, side)) {
        number = rhs;
    } else if (std::regex_match(rhs, r, side)) {
        number = lhs;
        op = predcensus::mirrored(op);
    } else {
        return info;
    }
    const bool cast = r[1].matched && r[1].length() > 0;
    const std::string member = cast ? r[2].str() : r[5].str();
    const uint32_t index = uint32_t(std::strtoul((cast ? r[3] : r[6]).str().c_str(), nullptr, 10));
    const char comp = (cast ? r[4] : r[7]).str()[0];
    const auto it = block.members.find(member);
    if (it == block.members.end() || index >= it->second.second) return info;
    predcensus::Pred p;
    p.kind = !cast ? predcensus::Kind::f32 : r[1].str() == "floatBitsToInt" ? predcensus::Kind::i32 : predcensus::Kind::u32;
    p.op = op;
    p.off = it->second.first + index * 16 + uint32_t(comp == 'w' ? 3 : comp - 'x') * 4;
    if (!parse_number(number, p.kind, p.k)) return info;
    info.simple = true;
    info.pred = p;
    return info;
}

const std::regex& pred_decl() {
    static const std::regex r(R"(^\s*bool\s+(pred\d+_\d+)\s*=\s*(.*);\s*$)");
    return r;
}
}  // namespace

PredScan scan_preds(const std::string& glsl) {
    PredScan s;
    const Block block = parse_block(glsl);
    s.block_ok = block.ok;
    for (const auto& line : split_lines(glsl)) {
        if (line.find("bool pred") == std::string::npos) continue;
        std::smatch m;
        if (!std::regex_match(line, m, pred_decl())) continue;
        ++s.preds;
        if (!block.ok) continue;
        const PredInfo info = classify(trim(m[2].str()), block);
        if (!info.uniform) continue;
        UniformPred u;
        u.name = m[1].str();
        u.simple = info.simple;
        u.pred = info.pred;
        s.uniform.push_back(std::move(u));
    }
    return s;
}

std::string pred_table_lines(const std::string& hash, const PredScan& scan) {
    std::string out;
    unsigned index = 0;
    for (const auto& u : scan.uniform)
        if (u.simple) out += predcensus::format_line(hash, index++, u.pred, u.name);
    return out;
}

// ------------------------------------------------------------------------------------------------ texture gate
namespace {
// Uniform-ness of the exec mask, walked line by line through main.
struct MaskWalk {
    bool cur = true;                 // execActive depends on uniform-only predicates (or is constant)
    bool trivial = true;             // ... and is still the constant `true` (no predicate yet): a gate gains nothing
    bool poisoned = false;           // after a guest loop: nothing is uniform any more
    bool depth_known = true;
    int depth = 0;                   // execStackIndex
    std::map<int, bool> stack;       // execStack[i] uniform?
    std::map<int, bool> stack_trivial;  // execStack[i] the constant true?
    std::map<std::string, int> tmp;  // `int _N = execStackIndex (+/- K)` temporaries
    std::set<std::string> upreds;    // uniform-only predicate names
    std::set<std::string> rpreds;    // all other predicates
    std::string error;               // the first statement the walk does not know

    bool uniform() const { return cur && !poisoned && depth_known; }
    bool gateable() const { return uniform() && !trivial; }
    bool slot_trivial(int i) const {
        const auto it = stack_trivial.find(i);
        return it != stack_trivial.end() && it->second && !poisoned;
    }
    void push(int i) {
        stack[i] = uniform();
        stack_trivial[i] = trivial;
    }
    void pop(int i) {
        cur = slot(i);
        trivial = slot_trivial(i);
    }
    bool slot(int i) const {
        const auto it = stack.find(i);
        return it != stack.end() && it->second && !poisoned;
    }
    bool fail(const std::string& line) {
        if (error.empty()) error = "unknown mask statement: " + trim(line).substr(0, 80);
        return false;
    }
    // One statement. `header` = the line that opened the innermost block (`if (execActive)` ...).
    bool step(const std::string& raw, const std::string& header) {
        const std::string t = trim(raw);
        const bool mentions = t.find("execActive") != std::string::npos || t.find("execStack") != std::string::npos;
        std::smatch m;
        static const std::regex decl_index(R"(^int\s+(_\w+)\s*=\s*execStackIndex\s*;$)");
        static const std::regex decl_rel(R"(^int\s+(_\w+)\s*=\s*(_\w+)\s*([-+])\s*(\d+)\s*;$)");
        static const std::regex set_rel(R"(^execStackIndex\s*=\s*(_\w+)\s*([-+])\s*(\d+)\s*;$)");
        static const std::regex set_tmp(R"(^execStackIndex\s*=\s*(_\w+)\s*;$)");
        static const std::regex set_num(R"(^(?:int\s+)?execStackIndex\s*=\s*(\d+)\s*;$)");
        static const std::regex add(R"(^execStackIndex\s*([-+])=\s*(\d+)\s*;$)");
        static const std::regex incdec(R"(^execStackIndex\s*(\+\+|--)\s*;$)");
        static const std::regex push_tmp(R"(^execStack\[\s*(_\w+)\s*\]\s*=\s*execActive\s*;$)");
        static const std::regex push_idx(R"(^execStack\[\s*execStackIndex\s*\]\s*=\s*execActive\s*;$)");
        static const std::regex pop_tmp(R"(^execActive\s*=\s*execStack\[\s*(_\w+)\s*\]\s*;$)");
        static const std::regex pop_idx(R"(^execActive\s*=\s*execStack\[\s*execStackIndex\s*\]\s*;$)");
        static const std::regex set_pred(R"(^execActive\s*=\s*(pred\d+_\d+)\s*;$)");
        static const std::regex set_true(R"(^(?:bool\s+)?execActive\s*=\s*true\s*;$)");
        static const std::regex negate(R"(^execActive\s*=\s*!execActive\s*;$)");
        static const std::regex else_head(R"(^if\s*\(\s*execStack\[\s*execStackIndex\s*-\s*(\d+)\s*\]\s*\)$)");
        static const std::regex loop_restore(R"(^execActive\s*=\s*loopActive\w*\s*;$)");
        static const std::regex stack_decl(R"(^bool\s+execStack\s*\[\s*\d+\s*\]\s*;$)");
        if (std::regex_match(t, m, decl_index)) {
            if (!depth_known) return fail(raw);
            tmp[m[1].str()] = depth;
            return true;
        }
        if (std::regex_match(t, m, decl_rel)) {
            const auto it = tmp.find(m[2].str());
            if (it != tmp.end()) {
                const int k = std::atoi(m[4].str().c_str());
                tmp[m[1].str()] = it->second + (m[3].str() == "-" ? -k : k);
            }
            return true;  // an int temporary of something else
        }
        if (std::regex_match(t, m, set_rel)) {
            const auto it = tmp.find(m[1].str());
            if (it == tmp.end()) return fail(raw);
            const int k = std::atoi(m[3].str().c_str());
            depth = it->second + (m[2].str() == "-" ? -k : k);
            depth_known = true;
            return true;
        }
        if (std::regex_match(t, m, set_tmp)) {
            const auto it = tmp.find(m[1].str());
            if (it == tmp.end()) return fail(raw);
            depth = it->second;
            depth_known = true;
            return true;
        }
        if (std::regex_match(t, m, set_num)) {
            depth = std::atoi(m[1].str().c_str());
            depth_known = true;
            return true;
        }
        if (std::regex_match(t, m, add)) {
            const int k = std::atoi(m[2].str().c_str());
            depth += m[1].str() == "-" ? -k : k;
            return true;
        }
        if (std::regex_match(t, m, incdec)) {
            depth += m[1].str() == "--" ? -1 : 1;
            return true;
        }
        if (std::regex_match(t, m, push_tmp)) {
            const auto it = tmp.find(m[1].str());
            if (it == tmp.end()) return fail(raw);
            push(it->second);
            return true;
        }
        if (std::regex_match(t, push_idx)) {
            push(depth);
            return true;
        }
        if (std::regex_match(t, m, pop_tmp)) {
            const auto it = tmp.find(m[1].str());
            if (it == tmp.end()) return fail(raw);
            pop(it->second);
            return true;
        }
        if (std::regex_match(t, pop_idx)) {
            pop(depth);
            return true;
        }
        if (std::regex_match(t, m, set_pred)) {
            // only inside `if (execActive)`: the new mask is old && pred
            if (trim(header) != "if (execActive)") return fail(raw);
            const std::string p = m[1].str();
            if (!upreds.count(p) && !rpreds.count(p)) return fail(raw);
            cur = cur && upreds.count(p) != 0;
            trivial = false;
            return true;
        }
        if (std::regex_match(t, set_true)) {
            cur = true;
            trivial = true;
            return true;
        }
        if (std::regex_match(t, negate)) {
            std::smatch h;
            const std::string hd = trim(header);
            if (!std::regex_match(hd, h, else_head)) return fail(raw);
            cur = cur && slot(depth - std::atoi(h[1].str().c_str()));
            trivial = false;  // `else` of anything: no longer the constant true
            return true;
        }
        if (std::regex_match(t, loop_restore)) {
            poisoned = true;
            return true;
        }
        if (std::regex_match(t, stack_decl)) return true;
        if (!mentions) return true;
        // reads of the mask are fine; any other write is not known
        static const std::regex write(R"((^|[^=!<>])\b(execActive|execStackIndex)\s*([-+*/&|^]?=)[^=])");
        static const std::regex write_stack(R"(execStack\s*\[[^\]]*\]\s*=[^=])");
        if (std::regex_search(t, write) || std::regex_search(t, write_stack) ||
            t.find("execStackIndex++") != std::string::npos || t.find("execStackIndex--") != std::string::npos ||
            t.find("++execStackIndex") != std::string::npos || t.find("--execStackIndex") != std::string::npos)
            return fail(raw);
        return true;
    }
};

bool is_fetch(const std::string& t, std::string& var) {
    static const std::regex f(
        R"(^vec4\s+(texel\w*)\s*=\s*(texture|textureLod|textureGrad|textureOffset|textureLodOffset|textureGather|textureGatherOffset|textureProj|texelFetch|texelFetchOffset)\s*\(.*\);$)");
    std::smatch m;
    if (!std::regex_match(t, m, f)) return false;
    var = m[1].str();
    return true;
}
// Lines of a fetch group after the fetch: the rsw swizzle in spirv-cross form.
bool is_group_line(const std::string& t, const std::set<std::string>& texels, std::set<std::string>& names) {
    std::smatch m;
    static const std::regex copy(R"(^vec4\s+(param\w*)\s*=\s*(texel\w*)\s*;$)");
    static const std::regex word(R"(^uint\s+(param\w*)\s*=\s*[\w.\[\]]+\s*;$)");
    static const std::regex rsw(R"(^(texel\w*)\s*=\s*latte_rsw\s*\(\s*(param\w*)\s*,\s*(param\w*)\s*\)\s*;$)");
    if (std::regex_match(t, m, copy) && texels.count(m[2].str())) {
        names.insert(m[1].str());
        return true;
    }
    if (std::regex_match(t, m, word) && t.find("texel") == std::string::npos && t.find("R[") == std::string::npos) {
        names.insert(m[1].str());
        return true;
    }
    if (std::regex_match(t, m, rsw) && texels.count(m[1].str()) && names.count(m[2].str()) && names.count(m[3].str()))
        return true;
    return false;
}
int brace_delta(const std::string& line) {
    int d = 0;
    for (char c : line) d += c == '{' ? 1 : c == '}' ? -1 : 0;
    return d;
}
}  // namespace

GateResult tex_gate(const std::string& glsl) {
    GateResult r;
    r.glsl = glsl;
    std::vector<std::string> lines = split_lines(glsl);
    const bool trailing_newline = !glsl.empty() && glsl.back() == '\n';
    // main body: from the `{` after `void main()` to its matching `}`
    size_t begin = 0;
    while (begin < lines.size() && trim(lines[begin]) != "void main()") ++begin;
    if (begin + 1 >= lines.size() || trim(lines[begin + 1]) != "{") return r;
    const size_t body = begin + 2;
    size_t end = body;
    for (int depth = 1; end < lines.size(); ++end) {
        depth += brace_delta(lines[end]);
        if (depth == 0) break;
    }
    if (end >= lines.size()) return r;

    MaskWalk walk;
    const Block block = parse_block(glsl);
    for (size_t i = body; i < end; ++i) {
        std::smatch m;
        if (lines[i].find("bool pred") == std::string::npos || !std::regex_match(lines[i], m, pred_decl())) continue;
        if (block.ok && classify(trim(m[2].str()), block).uniform) walk.upreds.insert(m[1].str());
        else walk.rpreds.insert(m[1].str());
    }

    struct Move {
        size_t first, last;  // fetch group lines [first, last]
        size_t open;         // the `{` of the if block (insert after it)
    };
    std::vector<Move> moves;
    std::vector<std::string> headers;  // block headers, innermost last
    static const std::regex r_init(R"(^for\s*\(\s*int\s+\w+\s*=\s*0\s*;\s*\w+\s*<\s*\d+\s*;\s*\w+\+\+\s*\)$)");
    for (size_t i = body; i < end; ++i) {
        const std::string t = trim(lines[i]);
        if (t == "{") {
            headers.push_back(i > body ? lines[i - 1] : std::string());
            // a guest loop: the mask state inside and after it is unknown
            const std::string h = trim(headers.back());
            if ((h.rfind("while", 0) == 0 || h.rfind("for", 0) == 0 || h == "do") && !std::regex_match(h, r_init))
                walk.poisoned = true;
            continue;
        }
        if (t == "}" || t.rfind("} while", 0) == 0) {
            if (!headers.empty()) headers.pop_back();
            continue;
        }
        std::string var;
        if (indent_of(lines[i]) == 4 && headers.empty() && is_fetch(t, var)) {
            // fetch group(s) then `if (execActive)` at main's top level
            std::set<std::string> texels{var}, names{var};
            size_t j = i + 1;
            for (; j < end; ++j) {
                const std::string u = trim(lines[j]);
                std::string v2;
                if (indent_of(lines[j]) == 4 && is_fetch(u, v2)) {
                    texels.insert(v2);
                    names.insert(v2);
                    continue;
                }
                if (indent_of(lines[j]) == 4 && is_group_line(u, texels, names)) continue;
                break;
            }
            if (j + 1 < end && indent_of(lines[j]) == 4 && trim(lines[j]) == "if (execActive)" &&
                trim(lines[j + 1]) == "{") {
                r.sites += unsigned(texels.size());
                // the block's extent
                size_t close = j + 2;
                for (int depth = 1; close < end; ++close) {
                    depth += brace_delta(lines[close]);
                    if (depth == 0) break;
                }
                bool used_after = false;
                for (size_t k = close + 1; k < end && !used_after; ++k)
                    for (const auto& n : names) used_after |= has_word(lines[k], n);
                // the group lines are not mask statements: the mask at the `if` is the mask now
                if (walk.error.empty() && walk.gateable() && !used_after && close < end)
                    moves.push_back({i, j - 1, j + 1});
            }
            i = j - 1;
            continue;
        }
        if (!walk.step(lines[i], headers.empty() ? std::string() : headers.back())) break;
    }
    if (!walk.error.empty()) {
        r.note = walk.error;
        return r;
    }
    if (moves.empty()) return r;
    std::vector<std::string> out;
    out.reserve(lines.size());
    size_t next = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (next < moves.size() && i == moves[next].first) {
            i = moves[next].last;  // dropped here, written after the `{`
            continue;
        }
        out.push_back(lines[i]);
        if (next < moves.size() && i == moves[next].open) {
            for (size_t k = moves[next].first; k <= moves[next].last; ++k) out.push_back("    " + lines[k]);
            for (size_t k = moves[next].first; k <= moves[next].last; ++k) {
                std::string v;
                if (is_fetch(trim(lines[k]), v)) ++r.moved;
            }
            ++next;
        }
    }
    std::string text;
    for (size_t i = 0; i < out.size(); ++i) {
        text += out[i];
        if (i + 1 < out.size() || trailing_newline) text += '\n';
    }
    r.glsl = std::move(text);
    return r;
}

std::string apply_pred_values(const std::string& glsl, const PredScan& scan, const std::string& bits,
                              std::string* error) {
    std::map<std::string, bool> value;
    size_t i = 0;
    for (const auto& u : scan.uniform) {
        if (!u.simple) continue;
        if (i >= bits.size() || (bits[i] != '0' && bits[i] != '1')) break;
        value[u.name] = bits[i] == '1';
        ++i;
    }
    if (i != scan.simple() || i != bits.size() || bits.find_first_not_of("01") != std::string::npos) {
        if (error) *error = "pred bits '" + bits + "' do not fit " + std::to_string(scan.simple()) + " predicates";
        return {};
    }
    std::vector<std::string> lines = split_lines(glsl);
    size_t done = 0;
    for (auto& line : lines) {
        if (line.find("bool pred") == std::string::npos) continue;
        std::smatch m;
        if (!std::regex_match(line, m, pred_decl())) continue;
        const auto it = value.find(m[1].str());
        if (it == value.end()) continue;
        line = line.substr(0, indent_of(line)) + "bool " + it->first + " = " + (it->second ? "true" : "false") + ";";
        ++done;
    }
    if (done != value.size()) {  // a predicate declared twice / not found: refuse
        if (error) *error = "pred declarations do not match the scan";
        return {};
    }
    std::string text;
    for (size_t k = 0; k < lines.size(); ++k) {
        text += lines[k];
        if (k + 1 < lines.size() || (!glsl.empty() && glsl.back() == '\n')) text += '\n';
    }
    return text;
}

std::vector<uint32_t> glsl_to_spirv_fragment(const std::string& glsl) {
    shaderc::Compiler compiler;
    shaderc::CompileOptions options;
    options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_0);
    options.SetTargetSpirv(shaderc_spirv_version_1_0);
    const auto r = compiler.CompileGlslToSpv(glsl, shaderc_glsl_fragment_shader, "gated", options);
    if (r.GetCompilationStatus() != shaderc_compilation_status_success) return {};
    return {r.cbegin(), r.cend()};
}

}  // namespace nwii::nx
