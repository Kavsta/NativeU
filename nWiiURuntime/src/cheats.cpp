#include "runtime/cheats.h"

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>

namespace nwii::runtime::cheats {
namespace {
std::string trim(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

[[noreturn]] void fail(std::string_view what, std::string_view spec) {
    throw std::runtime_error("cheat '" + std::string(spec) + "': " + std::string(what));
}

uint32_t parse_hex(std::string_view text, std::string_view spec) {
    std::string t = trim(text);
    if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) t = t.substr(2);
    if (t.empty() || t.size() > 8) fail("bad hex number '" + std::string(text) + "'", spec);
    uint32_t v = 0;
    for (char c : t) {
        const int d = std::isdigit(static_cast<unsigned char>(c)) ? c - '0'
                      : (c >= 'a' && c <= 'f')                    ? c - 'a' + 10
                      : (c >= 'A' && c <= 'F')                    ? c - 'A' + 10
                                                                  : -1;
        if (d < 0) fail("bad hex number '" + std::string(text) + "'", spec);
        v = (v << 4) | static_cast<uint32_t>(d);
    }
    return v;
}

uint32_t parse_reg(std::string_view text, std::string_view spec) {
    const std::string t = trim(text);
    if (t.size() < 2 || t.size() > 3 || t[0] != 'r') fail("register must be r0..r31", spec);
    for (size_t i = 1; i < t.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(t[i]))) fail("register must be r0..r31", spec);
    const unsigned long n = std::strtoul(t.c_str() + 1, nullptr, 10);
    if (n > 31) fail("register must be r0..r31", spec);
    return static_cast<uint32_t>(n);
}

// "+hex" / "-hex" -> signed offset.
int32_t parse_offset(std::string_view text, std::string_view spec) {
    const std::string t = trim(text);
    if (t.empty() || (t[0] != '+' && t[0] != '-')) fail("offset must be +hex or -hex", spec);
    const uint32_t v = parse_hex(std::string_view(t).substr(1), spec);
    if (v > 0x7FFFFFFFu) fail("offset too large", spec);
    return t[0] == '-' ? -static_cast<int32_t>(v) : static_cast<int32_t>(v);
}

std::atomic<int> g_state{0};  // 0 = not read yet, 1 = off, 2 = on
std::mutex g_mutex;
std::vector<DataCheat> g_data;
}  // namespace

bool enabled_in(const char* env, std::string_view name) {
    if (env == nullptr || name.empty()) return false;
    const std::string list = lower(env);
    const std::string want = lower(std::string(name));
    std::string item;
    for (size_t i = 0; i <= list.size(); ++i) {
        const char c = i < list.size() ? list[i] : ',';
        if (c == ',' || c == ' ' || c == ';') {
            const std::string t = trim(item);
            if (t == want || t == "all") return true;
            item.clear();
        } else {
            item.push_back(c);
        }
    }
    return false;
}

bool enabled(std::string_view name) { return enabled_in(std::getenv("NWIIU_CHEATS"), name); }

bool any_enabled() {
    const char* env = std::getenv("NWIIU_CHEATS");
    if (env == nullptr) return false;
    const std::string t = trim(env);
    return !t.empty() && t != "0";
}

RegEdit parse_reg_edit(std::string_view spec) {
    const size_t open = spec.find('(');
    if (open == std::string_view::npos || spec.back() != ')') fail("expected CheatReg(k=v,...)", spec);
    if (trim(spec.substr(0, open)) != "CheatReg") fail("not a CheatReg row", spec);
    RegEdit e;
    bool have_cheat = false, have_reg = false, have_op = false, have_src = false;
    std::string_view body = spec.substr(open + 1, spec.size() - open - 2);
    while (!body.empty()) {
        const size_t comma = body.find(',');
        const std::string_view item = body.substr(0, comma);
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos) fail("parameter needs key=value", spec);
        const std::string key = trim(item.substr(0, eq));
        const std::string val = trim(item.substr(eq + 1));
        if (key == "cheat") {
            if (val.empty()) fail("empty cheat name", spec);
            e.cheat = val;
            have_cheat = true;
        } else if (key == "reg") {
            e.reg = parse_reg(val, spec);
            have_reg = true;
        } else if (key == "op") {
            if (val == "set") e.op = RegEdit::Op::set;
            else if (val == "max") e.op = RegEdit::Op::max;
            else if (val == "min") e.op = RegEdit::Op::min;
            else if (val == "add") e.op = RegEdit::Op::add;
            else fail("op must be set, max, min or add", spec);
            have_op = true;
        } else if (key == "src") {
            if (!val.empty() && val[0] == '#') {
                e.src = RegEdit::Src::imm;
                e.imm = parse_hex(std::string_view(val).substr(1), spec);
            } else if (!val.empty() && val[0] == '[') {
                if (val.back() != ']') fail("src memory form is [rN+hex]", spec);
                const std::string inner = val.substr(1, val.size() - 2);
                const size_t sign = inner.find_first_of("+-");
                e.src = RegEdit::Src::mem;
                e.src_reg = parse_reg(inner.substr(0, sign), spec);
                e.offset = sign == std::string::npos ? 0 : parse_offset(inner.substr(sign), spec);
            } else {
                e.src = RegEdit::Src::reg;
                e.src_reg = parse_reg(val, spec);
            }
            have_src = true;
        } else if (key == "expect") {
            e.has_expect = true;
            e.expect = parse_hex(val, spec);
        } else {
            fail("unknown parameter " + key, spec);
        }
        body = comma == std::string_view::npos ? std::string_view{} : body.substr(comma + 1);
    }
    if (!have_cheat || !have_reg || !have_op || !have_src)
        fail("needs cheat, reg, op and src", spec);
    return e;
}

bool apply_reg_edit(const RegEdit& e, CPUContext& cpu, const GuestMemory& memory) {
    uint32_t src = 0;
    switch (e.src) {
    case RegEdit::Src::imm: src = e.imm; break;
    case RegEdit::Src::reg: src = cpu.gpr[e.src_reg]; break;
    case RegEdit::Src::mem:
        try {
            src = memory.read32(cpu.gpr[e.src_reg] + static_cast<uint32_t>(e.offset), cpu.pc);
        } catch (const GuestFault&) {
            return false;
        }
        break;
    }
    uint32_t& r = cpu.gpr[e.reg];
    switch (e.op) {
    case RegEdit::Op::set: r = src; break;
    case RegEdit::Op::max:
        if (static_cast<int32_t>(src) > static_cast<int32_t>(r)) r = src;
        break;
    case RegEdit::Op::min:
        if (static_cast<int32_t>(src) < static_cast<int32_t>(r)) r = src;
        break;
    case RegEdit::Op::add: r += src; break;
    }
    return true;
}

std::vector<MemOp> parse_mem_ops(std::string_view text) {
    std::vector<MemOp> ops;
    std::string_view rest = text;
    while (!rest.empty()) {
        const size_t semi = rest.find(';');
        const std::string one = trim(rest.substr(0, semi));
        rest = semi == std::string_view::npos ? std::string_view{} : rest.substr(semi + 1);
        if (one.empty()) continue;
        std::istringstream in(one);
        std::string kind, size;
        in >> kind >> size;
        MemOp op;
        if (kind == "freeze") op.freeze = true;
        else if (kind == "once") op.freeze = false;
        else fail("op must start with freeze or once", one);
        if (size == "u8") op.size = 1;
        else if (size == "u16") op.size = 2;
        else if (size == "u32") op.size = 4;
        else fail("size must be u8, u16 or u32", one);
        std::string tail;
        std::getline(in, tail);
        const size_t eq = tail.find('=');
        if (eq == std::string::npos) fail("missing '= value'", one);
        std::string addr = trim(std::string_view(tail).substr(0, eq));
        op.value = parse_hex(std::string_view(tail).substr(eq + 1), one);
        if (op.size < 4 && op.value >> (op.size * 8)) fail("value does not fit the size", one);
        if (addr.empty()) fail("missing address", one);
        size_t at = 0;
        if (addr[0] == '[') {
            const size_t close = addr.find(']');
            if (close == std::string::npos) fail("unclosed [", one);
            op.base = parse_hex(std::string_view(addr).substr(1, close - 1), one);
            op.deref_base = true;
            at = close + 1;
        } else {
            at = addr.find_first_of("+-");
            op.base = parse_hex(std::string_view(addr).substr(0, at), one);
            if (at == std::string::npos) at = addr.size();
        }
        while (at < addr.size()) {
            size_t next = addr.find_first_of("+-", at + 1);
            op.offsets.push_back(parse_offset(std::string_view(addr).substr(at, next - at), one));
            at = next == std::string::npos ? addr.size() : next;
        }
        if (!op.deref_base && !op.offsets.empty()) {
            // plain "ADDR+off": fold into the base
            for (int32_t o : op.offsets) op.base += static_cast<uint32_t>(o);
            op.offsets.clear();
        }
        ops.push_back(std::move(op));
    }
    return ops;
}

// Chain: [base] then +off; every offset but the last is a further load.
// "[B]+a+b" = *( *B + a ) + b.
bool resolve(const MemOp& op, const GuestMemory& memory, uint32_t& address) {
    try {
        uint32_t a = op.base;
        if (op.deref_base) {
            a = memory.read32(a, 0);
            if (a == 0) return false;
        }
        for (size_t i = 0; i < op.offsets.size(); ++i) {
            a += static_cast<uint32_t>(op.offsets[i]);
            if (i + 1 < op.offsets.size()) {
                a = memory.read32(a, 0);
                if (a == 0) return false;
            }
        }
        if ((a & (op.size - 1u)) != 0) return false;
        // probe: the target must be readable
        if (op.size == 1) (void)memory.read8(a, 0);
        else if (op.size == 2) (void)memory.read16(a, 0);
        else (void)memory.read32(a, 0);
        address = a;
        return true;
    } catch (const GuestFault&) {
        return false;
    }
}

size_t apply_mem_ops(std::vector<MemOp>& ops, GuestMemory& memory) {
    size_t written = 0;
    for (MemOp& op : ops) {
        if (!op.freeze && op.done) continue;
        uint32_t a = 0;
        if (!resolve(op, memory, a)) continue;
        try {
            if (op.size == 1) memory.write8(a, static_cast<uint8_t>(op.value), 0);
            else if (op.size == 2) memory.write16(a, static_cast<uint16_t>(op.value), 0);
            else memory.write32(a, op.value, 0);
        } catch (const GuestFault&) {
            continue;
        }
        op.done = true;
        ++written;
    }
    return written;
}

std::vector<DataCheat> parse_cheats_table(std::string_view text, const char* enabled_env) {
    std::vector<DataCheat> out;
    std::istringstream input{std::string(text)};
    std::string line;
    bool in = false;
    while (std::getline(input, line)) {
        const auto lastq = line.rfind('"');
        const auto hash = line.find('#', lastq == std::string::npos ? 0 : lastq);
        if (hash != std::string::npos) line.erase(hash);
        const std::string t = trim(line);
        if (t.empty()) continue;
        if (t.front() == '[') {
            in = t == "[cheats]";
            continue;
        }
        if (!in) continue;
        const auto eq = t.find('=');
        if (eq == std::string::npos) throw std::runtime_error("malformed line in [cheats]: " + t);
        std::string key = trim(std::string_view(t).substr(0, eq));
        if (key.size() >= 2 && key.front() == '"' && key.back() == '"') key = key.substr(1, key.size() - 2);
        const std::string val = trim(std::string_view(t).substr(eq + 1));
        if (val.size() < 2 || val.front() != '"' || val.back() != '"')
            throw std::runtime_error("[cheats] " + key + " must be a quoted string");
        auto ops = parse_mem_ops(std::string_view(val).substr(1, val.size() - 2));  // validate always
        if (enabled_in(enabled_env, key)) out.push_back({key, std::move(ops)});
    }
    return out;
}

void on_swap(GuestMemory& memory) {
    int state = g_state.load(std::memory_order_acquire);
    if (state == 1) return;
    if (state == 0) {
        std::lock_guard lock(g_mutex);
        state = g_state.load(std::memory_order_relaxed);
        if (state == 0) {
            const char* env = std::getenv("NWIIU_CHEATS");
            if (any_enabled()) {
                const char* file = std::getenv("NWIIU_CHEATS_FILE");
                if (file == nullptr || *file == '\0') file = std::getenv("NWIIU_TITLE_CONFIG");
                if (const char* cfg = file; cfg && *cfg) {
                    std::ifstream f(cfg);
                    std::stringstream ss;
                    ss << f.rdbuf();
                    try {
                        g_data = parse_cheats_table(ss.str(), env);
                    } catch (const std::exception& e) {
                        std::fprintf(stderr, "CHEATS [cheats] table ignored: %s\n", e.what());
                        g_data.clear();
                    }
                }
                std::string names;
                for (const auto& d : g_data) names += (names.empty() ? "" : ",") + d.name;
                std::fprintf(stderr, "CHEATS on NWIIU_CHEATS=%s data=%zu%s%s\n", env,
                             g_data.size(), names.empty() ? "" : " ", names.c_str());
            }
            state = g_data.empty() ? 1 : 2;
            g_state.store(state, std::memory_order_release);
        }
        if (state == 1) return;
    }
    std::lock_guard lock(g_mutex);
    for (auto& d : g_data) apply_mem_ops(d.ops, memory);
}

}  // namespace nwii::runtime::cheats
