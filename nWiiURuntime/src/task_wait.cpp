#include "runtime/task_wait.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>

namespace nwii::runtime::taskwait {
namespace {

[[noreturn]] void bad(std::string_view spec, const std::string& why) {
    throw std::runtime_error("HLE hook '" + std::string(spec) + "': " + why);
}

std::string_view base_name(std::string_view spec) {
    const size_t open = spec.find('(');
    return open == std::string_view::npos ? spec : spec.substr(0, open);
}

// key=value list inside the parentheses. Commas inside brackets belong to the value.
std::map<std::string, std::string> params(std::string_view spec) {
    std::map<std::string, std::string> kv;
    const size_t open = spec.find('(');
    if (open == std::string_view::npos || spec.back() != ')') bad(spec, "needs parameters");
    std::string_view body = spec.substr(open + 1, spec.size() - open - 2);
    while (!body.empty()) {
        size_t end = 0;
        int depth = 0;
        for (; end < body.size(); ++end) {
            if (body[end] == '[') ++depth;
            else if (body[end] == ']') --depth;
            else if (body[end] == ',' && depth == 0) break;
        }
        const std::string_view item = body.substr(0, end);
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0) bad(spec, "parameter needs key=value");
        if (!kv.emplace(std::string(item.substr(0, eq)), std::string(item.substr(eq + 1))).second) {
            bad(spec, "duplicate parameter " + std::string(item.substr(0, eq)));
        }
        body = end >= body.size() ? std::string_view{} : body.substr(end + 1);
    }
    return kv;
}

uint32_t parse_hex(std::string_view text, std::string_view spec) {
    if (text.empty() || text.size() > 8) bad(spec, "bad hex value '" + std::string(text) + "'");
    uint32_t v = 0;
    for (const char c : text) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) bad(spec, "bad hex value '" + std::string(text) + "'");
        v = (v << 4) | static_cast<uint32_t>(std::isdigit(static_cast<unsigned char>(c)) ? c - '0'
                                                                                          : (std::tolower(c) - 'a' + 10));
    }
    return v;
}

// Recursive descent: sum := atom (('+'|'-') HEX)* ; atom := rN | HEX | [sum] | h[sum] | b[sum]
struct Parser {
    std::string_view s, spec;
    size_t i = 0;
    std::vector<Expr::Step> out;

    void sum() {
        atom();
        while (i < s.size() && (s[i] == '+' || s[i] == '-')) {
            const bool neg = s[i] == '-';
            ++i;
            const size_t start = i;
            while (i < s.size() && std::isxdigit(static_cast<unsigned char>(s[i]))) ++i;
            const uint32_t v = parse_hex(s.substr(start, i - start), spec);
            out.push_back({Expr::Op::add, neg ? 0u - v : v});
        }
    }
    void atom() {
        if (i >= s.size()) bad(spec, "expression ends early");
        Expr::Op load = Expr::Op::load32;
        if ((s[i] == 'b' || s[i] == 'h') && i + 1 < s.size() && s[i + 1] == '[') {
            load = s[i] == 'b' ? Expr::Op::load8 : Expr::Op::load16;
            ++i;
        }
        if (s[i] == '[') {
            ++i;
            sum();
            if (i >= s.size() || s[i] != ']') bad(spec, "missing ']'");
            ++i;
            out.push_back({load, 0});
            return;
        }
        if (s[i] == 'r' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
            ++i;
            const size_t start = i;
            while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
            const unsigned long n = std::strtoul(std::string(s.substr(start, i - start)).c_str(), nullptr, 10);
            if (n > 31) bad(spec, "register must be r0..r31");
            out.push_back({Expr::Op::reg, static_cast<uint32_t>(n)});
            return;
        }
        const size_t start = i;
        while (i < s.size() && std::isxdigit(static_cast<unsigned char>(s[i]))) ++i;
        out.push_back({Expr::Op::constant, parse_hex(s.substr(start, i - start), spec)});
    }
};

Expr parse_expr_in(std::string_view text, std::string_view spec) {
    Parser p{text, spec};
    p.sum();
    if (p.i != text.size()) bad(spec, "unexpected '" + std::string(text.substr(p.i)) + "' in expression");
    return Expr{std::move(p.out), std::string(text)};
}

std::string take(std::map<std::string, std::string>& kv, const char* key, std::string_view spec) {
    const auto it = kv.find(key);
    if (it == kv.end()) bad(spec, std::string("missing parameter ") + key);
    std::string v = it->second;
    kv.erase(it);
    return v;
}

void take_expect(std::map<std::string, std::string>& kv, std::string_view spec, bool& has, uint32_t& word) {
    if (const auto it = kv.find("expect"); it != kv.end()) {
        word = parse_hex(it->second, spec);
        has = true;
        kv.erase(it);
    }
}

void no_more(const std::map<std::string, std::string>& kv, std::string_view spec) {
    if (!kv.empty()) bad(spec, "unknown parameter " + kv.begin()->first);
}

}  // namespace

bool is_wait_hook(std::string_view spec) { return base_name(spec) == "TaskWait"; }
bool is_signal_hook(std::string_view spec) { return base_name(spec) == "TaskSignal"; }

Expr parse_expr(std::string_view text) { return parse_expr_in(text, text); }

WaitRow parse_wait(std::string_view spec) {
    if (!is_wait_hook(spec)) throw std::runtime_error("not a TaskWait hook: " + std::string(spec));
    auto kv = params(spec);
    WaitRow row;
    row.rewrite = take(kv, "rewrite", spec);
    const std::string idle = take(kv, "idle", spec);
    size_t start = 0;
    while (start <= idle.size()) {
        const size_t amp = idle.find('&', start);
        const std::string_view part =
            std::string_view(idle).substr(start, amp == std::string::npos ? std::string::npos : amp - start);
        row.idle.push_back(parse_expr_in(part, spec));
        if (amp == std::string::npos) break;
        start = amp + 1;
    }
    row.key = parse_expr_in(take(kv, "key", spec), spec);
    if (const auto it = kv.find("timeout_us"); it != kv.end()) {
        char* end = nullptr;
        row.timeout_us = std::strtoull(it->second.c_str(), &end, 10);
        if (end == it->second.c_str() || *end != '\0') bad(spec, "bad timeout_us");
        kv.erase(it);
    }
    take_expect(kv, spec, row.has_expect, row.expect);
    no_more(kv, spec);
    return row;
}

SignalRow parse_signal(std::string_view spec) {
    if (!is_signal_hook(spec)) throw std::runtime_error("not a TaskSignal hook: " + std::string(spec));
    auto kv = params(spec);
    SignalRow row;
    row.rewrite = take(kv, "rewrite", spec);
    row.key = parse_expr_in(take(kv, "key", spec), spec);
    take_expect(kv, spec, row.has_expect, row.expect);
    no_more(kv, spec);
    return row;
}

std::optional<uint32_t> eval(const Expr& e, const CPUContext& cpu, GuestMemory& memory) {
    uint32_t stack[16];
    size_t n = 0;
    try {
        for (const Expr::Step& s : e.steps) {
            switch (s.op) {
            case Expr::Op::reg: if (n == 16) return std::nullopt; stack[n++] = cpu.gpr[s.value]; break;
            case Expr::Op::constant: if (n == 16) return std::nullopt; stack[n++] = s.value; break;
            case Expr::Op::add: stack[n - 1] += s.value; break;
            case Expr::Op::load8: stack[n - 1] = memory.read8(stack[n - 1], cpu.pc); break;
            case Expr::Op::load16: stack[n - 1] = memory.read16(stack[n - 1], cpu.pc); break;
            case Expr::Op::load32: stack[n - 1] = memory.read32(stack[n - 1], cpu.pc); break;
            }
        }
    } catch (const GuestFault&) {
        return std::nullopt;
    }
    if (n != 1) return std::nullopt;
    return stack[0];
}

State check(const WaitRow& row, const CPUContext& cpu, GuestMemory& memory) {
    for (const Expr& e : row.idle) {
        const auto v = eval(e, cpu, memory);
        if (!v) return State::fault;
        if (*v != 0) return State::busy;
    }
    return State::idle;
}

bool enabled(std::string_view rewrite) {
    if (const char* off = std::getenv("NWIIU_TASK_WAIT"); off != nullptr && std::strcmp(off, "0") == 0) return false;
    const char* raw = std::getenv("NWIIU_REWRITES");
    if (raw == nullptr) return false;
    std::string_view list(raw);
    while (!list.empty()) {
        const size_t comma = list.find(',');
        std::string_view item = list.substr(0, comma);
        while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
        while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
        if (item == "all" || item == rewrite) return true;
        list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
    }
    return false;
}

}  // namespace nwii::runtime::taskwait
