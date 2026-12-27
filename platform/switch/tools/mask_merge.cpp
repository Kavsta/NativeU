#include "mask_merge.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <set>
#include <string_view>
#include <vector>

namespace nwii::nx {
namespace {

// ------------------------------------------------------------------ parse spirv-cross text of main() into items
struct Item {
    enum Kind { stmt, label, sel, block } kind = stmt;
    std::vector<std::string> pre;  // SPIRV_CROSS_* attribute lines in front of a compound
    std::string line;              // stmt / label: the line; block: header line; sel: indent
    // sel
    bool neg = false;
    std::string cond;      // simple condition identifier ("" = some other expression, never merged)
    std::string cond_raw;  // text between "if (" and ")"
    std::vector<Item> then_items, else_items;
    bool has_else = false;
    // block (loops, switch, plain { }): header line, "{", body, closing line
    std::string open, close;
    std::vector<Item> body;
    // dependency sets, filled on demand
    bool scanned = false;
    bool barrier = false;  // discard / break / continue / return / case label inside
    std::set<std::string> reads, writes;
};

bool is_ident_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool is_ident(char c) { return is_ident_start(c) || (c >= '0' && c <= '9'); }
std::string_view trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}
std::string indent_of(const std::string& s) { return s.substr(0, s.find_first_not_of(" \t")); }
bool starts_with(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }

// every "/*" on the line has its "*/" on the same line (spirv-cross: `uintBitsToFloat(0xffffffffu /* nan */)`)
bool inline_comments_closed(std::string_view t) {
    for (size_t at = t.find("/*"); at != std::string_view::npos; at = t.find("/*", at)) {
        const size_t end = t.find("*/", at + 2);
        if (end == std::string_view::npos) return false;
        at = end + 2;
    }
    return true;
}

struct Parser {
    const std::vector<std::string>& lines;
    std::string error;

    // index of the line that closes the '{' at `open` (lines that are exactly "{" open, lines starting with '}'
    // close); npos when unbalanced
    size_t close_of(size_t open) const {
        int depth = 0;
        for (size_t k = open; k < lines.size(); ++k) {
            const auto t = trim(lines[k]);
            if (t == "{") ++depth;
            else if (!t.empty() && t[0] == '}') {
                if (--depth == 0) return k;
            }
        }
        return std::string::npos;
    }

    bool parse(size_t i, size_t end, std::vector<Item>& out) {
        std::vector<std::string> pre;
        while (i < end) {
            const std::string& l = lines[i];
            const auto t = trim(l);
            if (t.empty()) { ++i; continue; }
            if (t[0] == '#' || t.find("//") != std::string_view::npos || !inline_comments_closed(t))
                return fail("comment or preprocessor line in main");
            if (starts_with(t, "else")) return fail("else-if chain");
            if (starts_with(t, "SPIRV_CROSS_") && t.find_first_of(" ;(") == std::string_view::npos) {
                pre.push_back(l);
                ++i;
                continue;
            }
            if ((starts_with(t, "case ") || t == "default:") && t.back() == ':') {
                Item it;
                it.kind = Item::label;
                it.line = l;
                out.push_back(std::move(it));
                ++i;
                continue;
            }
            const bool opens = i + 1 < end && trim(lines[i + 1]) == "{";
            if (!opens) {
                if (t.back() != ';' || t.find('{') != std::string_view::npos || t.find('}') != std::string_view::npos)
                    return fail("unknown line shape");
                if (!pre.empty()) return fail("attribute before a statement");
                Item it;
                it.line = l;
                out.push_back(std::move(it));
                ++i;
                continue;
            }
            const size_t close = close_of(i + 1);
            if (close == std::string::npos || close >= end) return fail("unbalanced braces");
            Item it;
            it.pre = std::move(pre);
            pre.clear();
            if (starts_with(t, "if (") && t.back() == ')') {
                it.kind = Item::sel;
                it.line = indent_of(l);
                it.cond_raw = std::string(t.substr(4, t.size() - 5));
                std::string_view c = it.cond_raw;
                if (!c.empty() && c[0] == '!') {
                    it.neg = true;
                    c.remove_prefix(1);
                }
                bool simple = !c.empty() && is_ident_start(c[0]);
                for (char ch : c) simple = simple && is_ident(ch);
                if (simple) it.cond = std::string(c);
                else it.neg = false;
                if (trim(lines[close]) != "}") return fail("unknown if close");
                if (!parse(i + 2, close, it.then_items)) return false;
                size_t next = close + 1;
                if (next < end && starts_with(trim(lines[next]), "else")) {
                    if (trim(lines[next]) != "else" || next + 1 >= end || trim(lines[next + 1]) != "{")
                        return fail("else-if chain");
                    const size_t close2 = close_of(next + 1);
                    if (close2 == std::string::npos || close2 >= end || trim(lines[close2]) != "}")
                        return fail("unbalanced else");
                    it.has_else = true;
                    if (!parse(next + 2, close2, it.else_items)) return false;
                    next = close2 + 1;
                }
                out.push_back(std::move(it));
                i = next;
                continue;
            }
            it.kind = Item::block;
            it.line = l;
            it.open = lines[i + 1];
            it.close = lines[close];
            if (!parse(i + 2, close, it.body)) return false;
            out.push_back(std::move(it));
            i = close + 1;
        }
        if (!pre.empty()) return fail("attribute at the end of a block");
        return true;
    }
    bool fail(const char* why) {
        if (error.empty()) error = why;
        return false;
    }
};

void emit(const Item& it, std::string& out) {
    for (const auto& p : it.pre) out += p + '\n';
    switch (it.kind) {
    case Item::stmt:
    case Item::label: out += it.line + '\n'; return;
    case Item::block:
        out += it.line + '\n' + it.open + '\n';
        for (const auto& c : it.body) emit(c, out);
        out += it.close + '\n';
        return;
    case Item::sel:
        out += it.line + "if (" + it.cond_raw + ")\n" + it.line + "{\n";
        for (const auto& c : it.then_items) emit(c, out);
        out += it.line + "}\n";
        if (it.has_else) {
            out += it.line + "else\n" + it.line + "{\n";
            for (const auto& c : it.else_items) emit(c, out);
            out += it.line + "}\n";
        }
        return;
    }
}

// ------------------------------------------------------------------ reads / writes of one line
void scan_line(std::string_view line, Item& into) {
    static const char* const kBarrier[] = {"discard", "break", "continue", "return"};
    std::string text(line);
    for (size_t at = text.find("/*"); at != std::string::npos; at = text.find("/*", at)) {
        const size_t end = text.find("*/", at + 2);
        if (end == std::string::npos) break;
        text.replace(at, end + 2 - at, " ");
    }
    const std::string_view s = text;
    for (size_t i = 0; i < s.size();) {
        if (!is_ident_start(s[i]) || (i > 0 && (is_ident(s[i - 1]) || s[i - 1] == '.'))) {
            // skip numbers glued to letters (1.0e5, 0u) and members / swizzles after '.'
            if (is_ident_start(s[i]) || is_ident(s[i])) {
                while (i < s.size() && is_ident(s[i])) ++i;
            } else {
                ++i;
            }
            continue;
        }
        const size_t a = i;
        while (i < s.size() && is_ident(s[i])) ++i;
        const std::string id(s.substr(a, i - a));
        for (const char* b : kBarrier)
            if (id == b) into.barrier = true;
        into.reads.insert(id);
        // prefix ++ / --
        if (a >= 2 && ((s[a - 1] == '+' && s[a - 2] == '+') || (s[a - 1] == '-' && s[a - 2] == '-'))) into.writes.insert(id);
        // look past member / index chains for an assignment
        size_t k = i;
        for (;;) {
            while (k < s.size() && s[k] == ' ') ++k;
            if (k < s.size() && s[k] == '.') {
                ++k;
                while (k < s.size() && is_ident(s[k])) ++k;
                continue;
            }
            if (k < s.size() && s[k] == '[') {
                int depth = 0;
                for (; k < s.size(); ++k) {
                    if (s[k] == '[') ++depth;
                    else if (s[k] == ']' && --depth == 0) { ++k; break; }
                }
                continue;
            }
            break;
        }
        auto at = [&](size_t n) { return k + n < s.size() ? s[k + n] : '\0'; };
        const char c0 = at(0), c1 = at(1), c2 = at(2);
        bool write = false;
        if (c0 == '=' && c1 != '=') write = true;
        else if (std::strchr("+-*/%&|^", c0) && c0 != '\0' && c1 == '=') write = true;
        else if ((c0 == '+' && c1 == '+') || (c0 == '-' && c1 == '-')) write = true;
        else if ((c0 == '<' && c1 == '<' && c2 == '=') || (c0 == '>' && c1 == '>' && c2 == '=')) write = true;
        if (write) into.writes.insert(id);
    }
}

void scan(Item& it);
void scan_children(std::vector<Item>& items, Item& into) {
    for (auto& c : items) {
        scan(c);
        into.barrier |= c.barrier;
        into.reads.insert(c.reads.begin(), c.reads.end());
        into.writes.insert(c.writes.begin(), c.writes.end());
    }
}
void scan(Item& it) {
    if (it.scanned) return;
    it.scanned = true;
    for (const auto& p : it.pre) scan_line(p, it);
    switch (it.kind) {
    case Item::label: it.barrier = true; break;
    case Item::stmt: scan_line(it.line, it); break;
    case Item::block:
        scan_line(it.line, it);
        scan_children(it.body, it);
        break;
    case Item::sel:
        scan_line(it.cond_raw, it);
        scan_children(it.then_items, it);
        scan_children(it.else_items, it);
        break;
    }
}
bool meets(const std::set<std::string>& a, const std::set<std::string>& b) {
    const auto& small = a.size() < b.size() ? a : b;
    const auto& large = a.size() < b.size() ? b : a;
    for (const auto& x : small)
        if (large.count(x)) return true;
    return false;
}
// X may change places with Y: neither writes what the other reads or writes (reads include writes here, since
// every identifier on a line is counted as read).
bool independent(Item& x, Item& y) {
    scan(x);
    scan(y);
    return !meets(x.writes, y.reads) && !meets(x.reads, y.writes);
}
// a declaration without initialiser: "<type> _N;"
bool is_plain_decl(const Item& it) {
    if (it.kind != Item::stmt) return false;
    const auto t = trim(it.line);
    const size_t sp = t.find(' ');
    if (sp == std::string_view::npos || t.back() != ';') return false;
    const auto type = t.substr(0, sp), name = t.substr(sp + 1, t.size() - sp - 2);
    if (type.empty() || name.empty() || !is_ident_start(type[0]) || !is_ident_start(name[0])) return false;
    for (char c : type) if (!is_ident(c)) return false;
    for (char c : name) if (!is_ident(c)) return false;
    return type != "return";
}
bool branch_ok(Item& s) {
    // the condition stays the same through both branches and nothing leaves the block early
    scan(s);
    return !s.barrier && !s.writes.count(s.cond);
}

constexpr size_t kMaxBetween = 64;

struct Merger {
    const std::set<std::string>& locals;
    unsigned merged = 0, moved = 0;

    void run(std::vector<Item>& items) {
        for (auto& it : items) {
            if (it.kind == Item::block) run(it.body);
            else if (it.kind == Item::sel) {
                run(it.then_items);
                run(it.else_items);
            }
        }
        std::vector<Item> out;
        std::vector<Item> work = std::move(items);
        size_t i = 0;
        while (i < work.size()) {
            Item& a = work[i];
            if (a.kind == Item::sel && !a.cond.empty() && locals.count(a.cond) && branch_ok(a)) {
                size_t j = i + 1;
                while (j < work.size() && j - i - 1 <= kMaxBetween &&
                       !(work[j].kind == Item::sel && work[j].cond == a.cond))
                    ++j;
                if (j < work.size() && j - i - 1 <= kMaxBetween && branch_ok(work[j]) && try_merge(work, i, j, out))
                    continue;  // work[i] is the merged selection now: look for the next partner
            }
            out.push_back(std::move(work[i]));
            ++i;
        }
        items = std::move(out);
    }

    // A = work[i], B = work[j], same condition. Moves what is between out of the way and merges B into A.
    bool try_merge(std::vector<Item>& work, size_t i, size_t j, std::vector<Item>& out) {
        Item& a = work[i];
        Item& b = work[j];
        // the condition counts as read by A: nothing may move above A that writes it
        scan(a);
        a.reads.insert(a.cond);
        std::vector<size_t> up, down;
        for (size_t k = i + 1; k < j; ++k) {
            Item& x = work[k];
            if (is_plain_decl(x)) {
                up.push_back(k);
                continue;
            }
            scan(x);
            if (x.barrier) return false;
            bool can_up = independent(x, a);
            for (size_t d : down) can_up = can_up && independent(x, work[d]);
            (can_up ? up : down).push_back(k);
        }
        scan(b);
        for (size_t d : down)
            if (!independent(work[d], b) || work[d].writes.count(a.cond)) return false;
        unsigned moved_here = 0;
        for (size_t k : up) {
            if (!is_plain_decl(work[k])) ++moved_here;
            out.push_back(std::move(work[k]));
        }
        moved_here += unsigned(down.size());
        Item m = std::move(a);
        const bool same = m.neg == b.neg;
        auto& b_then = same ? b.then_items : b.else_items;
        auto& b_else = same ? b.else_items : b.then_items;
        for (auto& x : b_then) m.then_items.push_back(std::move(x));
        for (auto& x : b_else) m.else_items.push_back(std::move(x));
        m.has_else = !m.else_items.empty();
        // sets of the merged selection = union (B's sets were computed on its own children)
        m.reads.insert(b.reads.begin(), b.reads.end());
        m.writes.insert(b.writes.begin(), b.writes.end());
        m.barrier |= b.barrier;
        std::vector<Item> rest;
        rest.reserve(work.size());
        for (size_t k = 0; k < i; ++k) rest.push_back(std::move(work[k]));  // already moved to out: empty slots
        rest.push_back(std::move(m));
        for (size_t d : down) rest.push_back(std::move(work[d]));
        for (size_t k = j + 1; k < work.size(); ++k) rest.push_back(std::move(work[k]));
        work = std::move(rest);
        ++merged;
        moved += moved_here;
        return true;
    }
};

// file-wide shapes that make the dependency scan unsound
const char* unsafe_reason(const std::string& g) {
    static const char* const kTokens[] = {"inout ", "(out ", ", out ", "imageStore", "imageAtomic", "atomic",
                                          " buffer ", "demote"};
    for (const char* t : kTokens)
        if (g.find(t) != std::string::npos) return "out parameter, store or atomic in the shader";
    return nullptr;
}
}  // namespace

MaskMergeResult mask_merge(const std::string& glsl) {
    MaskMergeResult r;
    r.glsl = glsl;
    if (const char* why = unsafe_reason(glsl)) {
        r.note = why;
        return r;
    }
    std::vector<std::string> lines;
    for (size_t at = 0; at <= glsl.size();) {
        size_t nl = glsl.find('\n', at);
        if (nl == std::string::npos) nl = glsl.size();
        lines.emplace_back(glsl.substr(at, nl - at));
        at = nl + 1;
    }
    size_t main_at = std::string::npos;
    for (size_t k = 0; k < lines.size(); ++k)
        if (trim(lines[k]) == "void main()") { main_at = k; break; }
    if (main_at == std::string::npos || main_at + 1 >= lines.size() || trim(lines[main_at + 1]) != "{") {
        r.note = "no main";
        return r;
    }
    Parser p{lines, {}};
    const size_t close = p.close_of(main_at + 1);
    if (close == std::string::npos) {
        r.note = "unbalanced braces";
        return r;
    }
    std::vector<Item> body;
    if (!p.parse(main_at + 2, close, body)) {
        r.note = p.error;
        return r;
    }
    // local bools of main: "bool <id>;" / "bool <id> = ..."
    std::set<std::string> locals;
    for (size_t k = main_at + 2; k < close; ++k) {
        const auto t = trim(lines[k]);
        if (!starts_with(t, "bool ")) continue;
        size_t e = 5;
        while (e < t.size() && is_ident(t[e])) ++e;
        if (e > 5 && e < t.size() && (t[e] == ';' || t[e] == ' ')) locals.insert(std::string(t.substr(5, e - 5)));
    }
    Merger m{locals};
    m.run(body);
    if (m.merged == 0) return r;
    std::string out;
    for (size_t k = 0; k <= main_at + 1; ++k) out += lines[k] + '\n';
    for (const auto& it : body) emit(it, out);
    for (size_t k = close; k < lines.size(); ++k) {
        out += lines[k];
        if (k + 1 < lines.size()) out += '\n';
    }
    r.glsl = std::move(out);
    r.merged = m.merged;
    r.moved = m.moved;
    return r;
}

// ------------------------------------------------------------------ --class-report
namespace {
struct Op {
    uint32_t code;
    uint8_t low;
    uint8_t cls;
};
const Op kOps[] = {
#include "maxwell_opclass.inc"
};
}  // namespace

int maxwell_class(uint64_t insn) {
    const uint32_t hi = uint32_t(insn >> 32);
    int best = -1, best_len = -1;
    for (size_t k = 0; k < sizeof kOps / sizeof kOps[0]; ++k) {
        const unsigned low = kOps[k].low;
        if ((hi >> low) == (kOps[k].code >> low) && int(32 - low) > best_len) {
            best = int(k);
            best_len = int(32 - low);
        }
    }
    return best < 0 ? 0 : kOps[best].cls;
}

ClassCount class_count(const uint8_t* d, size_t size) {
    ClassCount c;
    uint32_t h[6];
    if (!d || size < sizeof h) return c;
    std::memcpy(h, d, sizeof h);
    if (h[0] != 0x48534B44u || h[5] == 0 || uint64_t(h[4]) + 24 > size) return c;
    uint32_t type = 0, cb_off = 0, cb_size = 0;
    std::memcpy(&type, d + h[4], 4);
    std::memcpy(&cb_off, d + h[4] + 12, 4);
    std::memcpy(&cb_size, d + h[4] + 16, 4);
    const uint64_t code_at = uint64_t(h[2]) + (type == 5 ? 0 : 0x80);  // graphics stages: 0x80-byte shader header
    uint64_t code_end = uint64_t(h[2]) + h[3];
    if (cb_size && cb_off) code_end = std::min<uint64_t>(code_end, uint64_t(h[2]) + cb_off);
    if (code_end > size) code_end = size;
    for (uint64_t at = code_at, n = 0; at + 8 <= code_end; at += 8, ++n) {
        if (n % 4 == 0) continue;  // schedule word
        uint64_t w;
        std::memcpy(&w, d + at, 8);
        if (w == 0) continue;      // alignment padding
        ++c.insns;
        const int k = maxwell_class(w);
        if (k == 1) ++c.moves;
        else if (k == 2) ++c.flow;
    }
    return c;
}

}  // namespace nwii::nx
