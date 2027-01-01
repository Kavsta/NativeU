// socpu NWIIU_SO_CPU (so_cpu.h): compile + run stream-out kernel text on the CPU.
// Built with -ffp-contract=off and without fast-math (CMakeLists): every float
// op below rounds once, as the GLSL text says, on every host.
#include "runtime/so_cpu.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <unordered_map>

namespace nwii::runtime::socpu {
namespace {

inline float f32(uint32_t v) { return std::bit_cast<float>(v); }
inline uint32_t u32(float v) { return std::bit_cast<uint32_t>(v); }

// The arithmetic, shared by constant folding, scalar code and the column loops.
inline uint32_t op_add(uint32_t a, uint32_t b) { return u32(f32(a) + f32(b)); }
inline uint32_t op_mul(uint32_t a, uint32_t b) { return u32(f32(a) * f32(b)); }
inline uint32_t op_mul0(uint32_t a, uint32_t b) {
    const float x = f32(a), y = f32(b);
    return u32((x == 0.0f || y == 0.0f) ? 0.0f : x * y);
}
inline uint32_t op_neg(uint32_t a) { return a ^ 0x80000000u; }
inline uint32_t op_abs(uint32_t a) { return a & 0x7FFFFFFFu; }

inline uint32_t op_cnd(Op op, uint32_t a, uint32_t b, uint32_t c) {
    const float x = f32(a);
    const int32_t i = static_cast<int32_t>(a);
    switch (op) {
    case Op::CndE: return x == 0.0f ? b : c;
    case Op::CndGt: return x > 0.0f ? b : c;
    case Op::CndGe: return x >= 0.0f ? b : c;
    case Op::CndEi: return i == 0 ? b : c;
    case Op::CndGti: return i > 0 ? b : c;
    default: return i >= 0 ? b : c;
    }
}
inline bool is_cnd(Op op) { return op >= Op::CndE && op <= Op::CndGei; }

uint32_t eval(Op op, uint32_t a, uint32_t b, uint32_t c = 0) {
    if (is_cnd(op)) return op_cnd(op, a, b, c);
    switch (op) {
    case Op::IMul: return a * b;
    case Op::IAdd: return a + b;
    case Op::Shl: return a << (b & 31u);
    case Op::Shr: return a >> (b & 31u);
    case Op::Sar: return static_cast<uint32_t>(static_cast<int32_t>(a) >> (b & 31u));
    case Op::Add: return op_add(a, b);
    case Op::Mul: return op_mul(a, b);
    case Op::Mul0: return op_mul0(a, b);
    case Op::Neg: return op_neg(a);
    case Op::Abs: return op_abs(a);
    default: return 0;
    }
}

// A value while compiling: a scalar slot or a virtual column.
struct Val {
    bool scalar{true};
    uint32_t id{};
};

struct Cursor {
    std::string_view s;
    size_t p{};
    bool eat(std::string_view lit) {
        if (s.substr(p, lit.size()) != lit) return false;
        p += lit.size();
        return true;
    }
    bool end() const { return p >= s.size(); }
    char peek() const { return p < s.size() ? s[p] : '\0'; }
    static bool ident_char(char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    }
    bool number(uint32_t& out) {
        const size_t start = p;
        uint64_t v = 0;
        while (p < s.size() && s[p] >= '0' && s[p] <= '9') {
            v = v * 10 + static_cast<uint64_t>(s[p] - '0');
            if (v > 0xFFFFFFFFull) return false;
            ++p;
        }
        out = static_cast<uint32_t>(v);
        return p != start;
    }
    bool hex(uint32_t& out) {
        const size_t start = p;
        uint64_t v = 0;
        while (p < s.size()) {
            const char c = s[p];
            int d = -1;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            if (d < 0) break;
            v = v * 16 + static_cast<uint64_t>(d);
            if (v > 0xFFFFFFFFull) return false;
            ++p;
        }
        out = static_cast<uint32_t>(v);
        return p != start;
    }
    bool ident(std::string_view& out) {
        const size_t start = p;
        if (p >= s.size() || !((s[p] >= 'a' && s[p] <= 'z') || (s[p] >= 'A' && s[p] <= 'Z') || s[p] == '_'))
            return false;
        while (p < s.size() && ident_char(s[p])) ++p;
        out = s.substr(start, p - start);
        return true;
    }
    // .x/.y/.z/.w, exactly one component (a swizzle is rejected)
    bool comp(uint32_t& c) {
        if (!eat(".")) return false;
        const char ch = peek();
        if (ch == 'x') c = 0;
        else if (ch == 'y') c = 1;
        else if (ch == 'z') c = 2;
        else if (ch == 'w') c = 3;
        else return false;
        ++p;
        return !ident_char(peek());
    }
};

// Virtual-column code (SSA: every dst id written once) -> Program::code:
// dead-code removal backwards from the stores, physical columns by liveness
// (an operand dying at an instruction may share with its dst: elementwise),
// store sources remapped, live input slots and spec slots recorded.
// `scalar_const[i]`: scalar slot i is a compile-time constant.
void lower(Program& prog, const std::vector<Instr>& vcode, uint32_t vcols, std::vector<Store> stores,
           const std::vector<bool>& scalar_const) {
    const size_t n = vcode.size();
    std::vector<int64_t> last(vcols, -1);
    const int64_t end = static_cast<int64_t>(n);
    for (const auto& st : stores)
        if (!st.src.scalar) last[st.src.index] = end;
    // backward: keep an instruction only when its value is used later
    std::vector<bool> keep(n, false);
    for (size_t i = n; i-- > 0;) {
        const auto& ins = vcode[i];
        if (last[ins.dst] < 0) continue;
        keep[i] = true;
        const bool loadlike = ins.op == Op::Load || ins.op == Op::Vid;
        for (const Operand* o : {&ins.a, &ins.b, &ins.c}) {
            if (loadlike || o->scalar) continue;
            if (last[o->index] < static_cast<int64_t>(i)) last[o->index] = static_cast<int64_t>(i);
        }
    }
    // forward: assign physical columns; an operand dying here may share with dst (elementwise)
    std::vector<uint16_t> phys(vcols, 0);
    std::vector<uint16_t> free_cols;
    uint32_t columns = 0;
    prog.code.clear();
    prog.live_slots = 0;
    prog.spec_slots.clear();
    for (size_t i = 0; i < n; ++i) {
        if (!keep[i]) continue;
        Instr ins = vcode[i];
        const bool loadlike = ins.op == Op::Load || ins.op == Op::Vid;
        if (ins.op == Op::Load) prog.live_slots |= uint64_t{1} << (ins.a.index < 63 ? ins.a.index : 63);
        if (ins.op == Op::Mul0) {
            for (const Operand* o : {&ins.a, &ins.b}) {
                if (!o->scalar || (o->index < scalar_const.size() && scalar_const[o->index])) continue;
                if (std::find(prog.spec_slots.begin(), prog.spec_slots.end(), o->index) == prog.spec_slots.end())
                    prog.spec_slots.push_back(o->index);
            }
        }
        uint16_t dying[3]{};
        int ndying = 0;
        for (Operand* o : {&ins.a, &ins.b, &ins.c}) {
            if (loadlike || o->scalar) continue;
            const uint32_t id = o->index;
            o->index = phys[id];
            bool seen = false;
            for (int k = 0; k < ndying; ++k) seen = seen || dying[k] == phys[id];
            if (last[id] == static_cast<int64_t>(i) && !seen) dying[ndying++] = phys[id];
        }
        for (int k = 0; k < ndying; ++k) free_cols.push_back(dying[k]);
        uint16_t col;
        if (!free_cols.empty()) {
            col = free_cols.back();
            free_cols.pop_back();
        } else {
            col = static_cast<uint16_t>(columns++);
        }
        phys[ins.dst] = col;
        ins.dst = col;
        prog.code.push_back(ins);
    }
    for (auto& st : stores)
        if (!st.src.scalar) st.src.index = phys[st.src.index];
    prog.stores = std::move(stores);
    prog.columns = columns;
    prog.values = vcols;
}

class Compiler {
public:
    explicit Compiler(bool poison = false, bool gather = false) : poison_mode_(poison), gather_mode_(gather) {}
    Program run(std::string_view glsl);

private:
    // nxcull CompileOptions::poison_dead: a value whose statement the front end cannot read is
    // "poison" (unknown); any operation on it is poison; a store of poison rejects the program.
    static constexpr uint32_t kPoisonId = 0xFFFFFFFFu;
    static Val poison() { return {true, kPoisonId}; }
    static bool is_poison(Val v) { return v.scalar && v.id == kPoisonId; }
    bool poison_line(std::string_view line, int& depth);
    bool poison_lvalue(std::string_view lv);
    bool poison_mode_{};
    bool gather_mode_{};
    bool poisoned_store_{};
    // nusoport: the `f` of the open `{ vec4 f = fbK[...]` statement
    std::array<Val, 4> fvec_{};
    bool fvec_valid_{};
    int fvec_depth_{-1};  // brace depth inside the open gather block (f goes out of scope when it closes)
    Program prog_;
    std::vector<bool> scalar_const_;
    std::unordered_map<uint32_t, uint32_t> const_slot_;
    std::unordered_map<uint32_t, uint32_t> uniform_slot_;
    std::vector<Instr> vcode_;  // virtual dst ids
    uint32_t vcols_{};
    std::array<std::array<Val, 4>, 128> r_{};
    std::array<Val, 4> pv_{}, ar_{};
    Val ps_{};
    std::unordered_map<std::string, Val> temps_;
    std::unordered_map<std::string, uint32_t> inputs_;  // aK -> slot
    std::map<std::pair<uint32_t, uint32_t>, Val> stores_;
    bool mul0_helper_{};
    uint32_t b_count_{}, fb_vectors_{};
    std::vector<uint32_t> fb_base_;
    bool vs_regs_{};

    Val konst(uint32_t bits) {
        auto it = const_slot_.find(bits);
        if (it != const_slot_.end()) return {true, it->second};
        const uint32_t slot = static_cast<uint32_t>(prog_.scalar_init.size());
        prog_.scalar_init.push_back(bits);
        scalar_const_.push_back(true);
        const_slot_.emplace(bits, slot);
        return {true, slot};
    }
    Val uniform(uint32_t word) {
        auto it = uniform_slot_.find(word);
        if (it != uniform_slot_.end()) return {true, it->second};
        const uint32_t slot = static_cast<uint32_t>(prog_.scalar_init.size());
        prog_.scalar_init.push_back(0);
        scalar_const_.push_back(false);
        prog_.uniform_loads.push_back({static_cast<uint16_t>(slot), word});
        prog_.uniform_words = std::max(prog_.uniform_words, word + 1);
        uniform_slot_.emplace(word, slot);
        return {true, slot};
    }
    bool is_const(Val v, uint32_t& bits) const {
        if (!v.scalar || v.id >= scalar_const_.size() || !scalar_const_[v.id]) return false;
        bits = prog_.scalar_init[v.id];
        return true;
    }
    Val column_op(Op op, Operand a, Operand b, Operand c = {0, true}) {
        vcode_.push_back({op, static_cast<uint16_t>(vcols_), a, b, c});
        return {false, vcols_++};
    }
    static Operand opnd(Val v) { return {static_cast<uint16_t>(v.id), v.scalar}; }
    // CND select: a constant condition picks b or c at compile time (exact)
    Val select(Op op, Val a, Val b, Val c) {
        if (is_poison(a) || is_poison(b) || is_poison(c)) return poison();
        uint32_t ka = 0;
        if (is_const(a, ka)) return eval(op, ka, 1, 0) ? b : c;
        if (a.scalar && b.scalar && c.scalar) {
            const uint32_t slot = static_cast<uint32_t>(prog_.scalar_init.size());
            prog_.scalar_init.push_back(0);
            scalar_const_.push_back(false);
            prog_.scalar_code.push_back({op, static_cast<uint16_t>(slot), opnd(a), opnd(b), opnd(c)});
            return {true, slot};
        }
        return column_op(op, opnd(a), opnd(b), opnd(c));
    }
    Val apply(Op op, Val a, Val b = {}) {
        const bool unary = op == Op::Neg || op == Op::Abs;
        if (is_poison(a) || (!unary && is_poison(b))) return poison();
        uint32_t ka = 0, kb = 0;
        const bool ca = is_const(a, ka), cb = !unary && is_const(b, kb);
        if (ca && (unary || cb)) return konst(eval(op, ka, kb));
        if (op == Op::Mul0 && ((ca && (ka & 0x7FFFFFFFu) == 0) || (cb && (kb & 0x7FFFFFFFu) == 0)))
            return konst(0);  // latte_mul0: either side +-0 -> +0 (inf / NaN too)
        if (a.scalar && (unary || b.scalar)) {
            const uint32_t slot = static_cast<uint32_t>(prog_.scalar_init.size());
            prog_.scalar_init.push_back(0);
            scalar_const_.push_back(false);
            prog_.scalar_code.push_back({op, static_cast<uint16_t>(slot),
                                         {static_cast<uint16_t>(a.id), true},
                                         {static_cast<uint16_t>(unary ? 0 : b.id), true}});
            return {true, slot};
        }
        return column_op(op, {static_cast<uint16_t>(a.id), a.scalar},
                         {static_cast<uint16_t>(unary ? 0 : b.id), unary ? true : b.scalar});
    }

    std::optional<Val> atom(Cursor& c);
    std::optional<Val> term(Cursor& c);
    std::optional<Val> expr(Cursor& c);
    bool statement(std::string_view line);
    bool header(std::string_view line);
    bool vs_regs(std::string_view line);
    bool input_load(std::string_view line);
    bool gather_open(std::string_view line);
    void finish();
};

std::optional<Val> Compiler::atom(Cursor& c) {
    if (c.eat("-(")) {
        auto v = atom(c);
        if (!v || !c.eat(")")) return std::nullopt;
        return apply(Op::Neg, *v);
    }
    if (c.eat("abs(")) {
        auto v = atom(c);
        if (!v || !c.eat(")")) return std::nullopt;
        return apply(Op::Abs, *v);
    }
    if (c.eat("uintBitsToFloat(floatBitsToUint(")) {
        auto a = atom(c);
        if (!a || !c.eat(")")) return std::nullopt;
        Op op;
        if (c.eat(" * floatBitsToUint(")) op = Op::IMul;
        else if (c.eat(" + floatBitsToUint(")) op = Op::IAdd;
        else if (c.eat(" >> (floatBitsToUint(")) op = Op::Shr;
        else if (c.eat(" << (floatBitsToUint(")) op = Op::Shl;
        else return std::nullopt;
        auto b = atom(c);
        if (!b) return std::nullopt;
        if (op == Op::IMul || op == Op::IAdd ? !c.eat("))") : !c.eat(") & 31u))")) return std::nullopt;
        return apply(op, *a, *b);
    }
    if (c.eat("intBitsToFloat(floatBitsToInt(")) {
        auto a = atom(c);
        if (!a || !c.eat(") >> (floatBitsToUint(")) return std::nullopt;
        auto b = atom(c);
        if (!b || !c.eat(") & 31u))")) return std::nullopt;
        return apply(Op::Sar, *a, *b);
    }
    if (c.eat("uintBitsToFloat(")) {
        uint32_t bits = 0;
        if (c.eat("0x")) {
            if (!c.hex(bits)) return std::nullopt;
        } else if (!c.number(bits)) {
            return std::nullopt;
        }
        if (!c.eat("u)")) return std::nullopt;
        return konst(bits);
    }
    if (c.peek() >= '0' && c.peek() <= '9') {
        // decimal literal d+.d+ ; must be exactly representable (no double rounding question)
        const size_t start = c.p;
        uint32_t ignore = 0;
        if (!c.number(ignore) || !c.eat(".") || !c.number(ignore)) return std::nullopt;
        if (Cursor::ident_char(c.peek())) return std::nullopt;  // 1.0e5, 1.0f ...
        const std::string text(c.s.substr(start, c.p - start));
        const double d = std::strtod(text.c_str(), nullptr);
        const float f = static_cast<float>(d);
        if (static_cast<double>(f) != d) return std::nullopt;
        return konst(u32(f));
    }
    std::string_view name;
    if (!c.ident(name)) return std::nullopt;
    uint32_t comp = 0, index = 0;
    if (c.eat("[")) {
        if (!c.number(index) || !c.eat("]") || !c.comp(comp)) return std::nullopt;
        if (name == "R") {
            if (index >= 128) return std::nullopt;
            return r_[index][comp];
        }
        if (name == "c") {
            if (index >= 256 || !vs_regs_) return std::nullopt;
            return uniform(index * 4 + comp);
        }
        if (name == "b") {
            if (index >= b_count_ || !vs_regs_) return std::nullopt;
            return uniform(1024 + index * 4 + comp);
        }
        if (name.size() > 2 && name.substr(0, 2) == "fb") {
            Cursor k{name, 2};
            uint32_t block = 0;
            if (!k.number(block) || !k.end() || block >= fb_base_.size() || index >= fb_vectors_)
                return std::nullopt;
            return uniform(fb_base_[block] + index * 4 + comp);
        }
        return std::nullopt;
    }
    if (c.peek() == '.') {
        if (!c.comp(comp)) return std::nullopt;
        if (name == "PV") return pv_[comp];
        if (name == "AR") return ar_[comp];
        if (name == "f") {
            if (!fvec_valid_) return std::nullopt;
            return fvec_[comp];
        }
        auto in = inputs_.find(std::string(name));
        if (in == inputs_.end()) return std::nullopt;
        // one column load per (slot, component), shared
        for (const auto& i : vcode_)
            if (i.op == Op::Load && i.a.index == in->second && i.b.index == comp)
                return Val{false, i.dst};
        prog_.input_slots = std::max(prog_.input_slots, in->second + 1);
        return column_op(Op::Load, {static_cast<uint16_t>(in->second), true}, {static_cast<uint16_t>(comp), true});
    }
    if (name == "PS") return ps_;
    auto t = temps_.find(std::string(name));
    if (t == temps_.end()) return std::nullopt;
    return t->second;
}

std::optional<Val> Compiler::term(Cursor& c) {
    if (c.eat("latte_mul0(")) {
        if (!mul0_helper_) return std::nullopt;
        auto a = atom(c);
        if (!a || !c.eat(", ")) return std::nullopt;
        auto b = atom(c);
        if (!b || !c.eat(")")) return std::nullopt;
        return apply(Op::Mul0, *a, *b);
    }
    if (c.eat("(")) {  // DOT4 IEEE lane (a * b), or a CND select (a <cmp> 0 ? b : c)
        Op op;
        std::optional<Val> a;
        if (c.eat("floatBitsToInt(")) {
            a = atom(c);
            if (!a || !c.eat(")")) return std::nullopt;
            if (c.eat(" == 0 ? ")) op = Op::CndEi;
            else if (c.eat(" > 0 ? ")) op = Op::CndGti;
            else if (c.eat(" >= 0 ? ")) op = Op::CndGei;
            else return std::nullopt;
        } else {
            a = atom(c);
            if (!a) return std::nullopt;
            if (c.eat(" * ")) {
                auto b = atom(c);
                if (!b || !c.eat(")")) return std::nullopt;
                return apply(Op::Mul, *a, *b);
            }
            if (c.eat(" == 0.0 ? ")) op = Op::CndE;
            else if (c.eat(" > 0.0 ? ")) op = Op::CndGt;
            else if (c.eat(" >= 0.0 ? ")) op = Op::CndGe;
            else return std::nullopt;
        }
        auto b = atom(c);
        if (!b || !c.eat(" : ")) return std::nullopt;
        auto d = atom(c);
        if (!d || !c.eat(")")) return std::nullopt;
        return select(op, *a, *b, *d);
    }
    auto a = atom(c);
    if (!a) return std::nullopt;
    if (c.eat(" * ")) {
        auto b = atom(c);
        if (!b) return std::nullopt;
        return apply(Op::Mul, *a, *b);
    }
    return a;
}

std::optional<Val> Compiler::expr(Cursor& c) {
    auto v = term(c);
    if (!v) return std::nullopt;
    while (c.eat(" + ")) {  // GLSL: left to right, one rounding per add
        auto t = term(c);
        if (!t) return std::nullopt;
        v = apply(Op::Add, *v, *t);
    }
    return v;
}

bool Compiler::vs_regs(std::string_view line) {
    Cursor c{line};
    uint32_t n = 0;
    if (!c.eat("layout(std140, set=2, binding=0) uniform VsRegs { vec4 c[256]; vec4 b[") || !c.number(n) ||
        !c.eat("]; ") || n == 0)
        return false;
    b_count_ = n;
    uint32_t next = 1024 + 4 * n;
    while (c.eat("vec4 fb")) {
        uint32_t k = 0, m = 0;
        if (!c.number(k) || k != fb_base_.size() || !c.eat("[") || !c.number(m) || !c.eat("]; ") || m == 0)
            return false;
        if (!fb_base_.empty() && m != fb_vectors_) return false;
        fb_vectors_ = m;
        fb_base_.push_back(next);
        next += 4 * m;
    }
    if (!c.eat("};") || !c.end()) return false;
    vs_regs_ = true;
    return true;
}

bool Compiler::header(std::string_view line) {
    static constexpr std::string_view kExact[] = {
        "#version 450",
        "layout(local_size_x=64) in;",
        "layout(std430, set=0, binding=0) readonly buffer SoIn { vec4 soIn[]; };",
        "layout(std430, set=1, binding=0) buffer SoOut { uint soOut[]; };",
        "layout(std140, set=2, binding=1) uniform SoParams { uvec4 so; uvec4 soBaseIn; uvec4 soStride; };",
        "uint mulhi_u(uint a, uint b) { uint hi, lo; umulExtended(a, b, hi, lo); return hi; }",
        "int mulhi_i(int a, int b) { int hi, lo; imulExtended(a, b, hi, lo); return hi; }",
    };
    for (auto e : kExact)
        if (line == e) return true;
    if (line == "float latte_mul0(float a, float b) { return (a == 0.0 || b == 0.0) ? 0.0 : a * b; }") {
        mul0_helper_ = true;
        return true;
    }
    return vs_regs(line);
}

bool Compiler::input_load(std::string_view line) {
    Cursor c{line};
    std::string_view name;
    uint32_t slot = 0;
    if (!c.eat("vec4 ") || !c.ident(name) || !c.eat(" = soIn[gid * so.y + ") || !c.number(slot) ||
        !c.eat("u];") || !c.end() || name.empty() || name[0] != 'a')
        return false;
    inputs_[std::string(name)] = slot;
    return true;
}

bool Compiler::statement(std::string_view line) {
    if (input_load(line)) return true;
    Cursor c{line};
    if (c.eat("uint soBase")) {
        uint32_t b = 0, b2 = 0, b3 = 0;
        if (!c.number(b) || b >= 4 || !c.eat(" = soBaseIn[") || !c.number(b2) || b2 != b ||
            !c.eat("] + gid * soStride[") || !c.number(b3) || b3 != b || !c.eat("];") || !c.end())
            return false;
        prog_.write_mask |= 1u << b;
        return true;
    }
    if (c.eat("soOut[soBase")) {
        uint32_t b = 0, off = 0;
        if (!c.number(b) || b >= 4 || (prog_.write_mask & (1u << b)) == 0 || !c.eat(" + ") ||
            !c.number(off) || off >= 0xFFFF || !c.eat("u] = floatBitsToUint("))
            return false;
        auto v = atom(c);
        if (!v || !c.eat(");") || !c.end()) return false;
        if (is_poison(*v)) poisoned_store_ = true;
        stores_[{b, off}] = *v;
        return true;
    }
    if (c.eat("float ")) {
        std::string_view name;
        if (!c.ident(name) || !c.eat(" = ")) return false;
        if (name == "R" || name == "PV" || name == "PS" || name == "AR" || name == "c" || name == "b" ||
            (gather_mode_ && name == "f") || inputs_.count(std::string(name)) != 0)
            return false;
        auto v = expr(c);
        if (!v || !c.eat(";") || !c.end()) return false;
        temps_[std::string(name)] = *v;
        return true;
    }
    if (c.eat("PV = vec4(")) {  // DOT4 without modifiers: all four lanes
        auto v = atom(c);
        if (!v || !c.eat(");") || !c.end()) return false;
        pv_ = {*v, *v, *v, *v};
        return true;
    }
    // R[n] = vec4(x, y, z, w);  (input lines)  or  <R[n].c | PV.c | PS> = expr;
    Val* dst = nullptr;
    std::array<Val, 4>* vec = nullptr;
    uint32_t index = 0, comp = 0;
    if (c.eat("R[")) {
        if (!c.number(index) || index >= 128 || !c.eat("]")) return false;
        if (c.eat(" = vec4(")) vec = &r_[index];
        else if (c.comp(comp)) dst = &r_[index][comp];
        else return false;
    } else if (c.eat("PV")) {
        if (!c.comp(comp)) return false;
        dst = &pv_[comp];
    } else if (c.eat("PS")) {
        dst = &ps_;
    } else {
        return false;
    }
    if (vec != nullptr) {
        std::array<Val, 4> parts{};
        for (uint32_t i = 0; i < 4; ++i) {
            if (i != 0 && !c.eat(", ")) return false;
            auto v = atom(c);
            if (!v) return false;
            parts[i] = *v;
        }
        if (!c.eat(");") || !c.end()) return false;
        *vec = parts;
        return true;
    }
    if (!c.eat(" = ")) return false;
    auto v = expr(c);
    if (!v || !c.eat(";") || !c.end()) return false;
    *dst = *v;
    return true;
}

// nusoport NWIIU_SO_GATHER: `{ vec4 f = fbK[clamp(floatBitsToInt(<atom>) + <n>, 0, fbK.length() - 1)];`
// (latte_shader VTX_INST_FETCH from a uniform block). Each component of f is one Gather column
// (dead ones vanish in lower()); a constant index folds to a plain uniform word, exactly.
bool Compiler::gather_open(std::string_view line) {
    fvec_valid_ = false;  // a failed (poisoned) gather must not leave an older f readable
    Cursor c{line};
    uint32_t k = 0, k2 = 0, off = 0;
    if (!c.eat("{ vec4 f = fb") || !c.number(k) || k >= fb_base_.size() || !c.eat("[clamp(floatBitsToInt("))
        return false;
    auto idx = atom(c);
    if (!idx || !c.eat(") + ") || !c.number(off) || !c.eat(", 0, fb") || !c.number(k2) || k2 != k ||
        !c.eat(".length() - 1)];") || !c.end() || fb_vectors_ == 0)
        return false;
    if (is_poison(*idx)) {
        fvec_.fill(poison());
        fvec_valid_ = true;
        return true;
    }
    const uint32_t base = fb_base_[k];
    prog_.uniform_words = std::max(prog_.uniform_words, base + 4 * fb_vectors_);
    uint32_t bits = 0;
    if (is_const(*idx, bits)) {
        const int64_t i = static_cast<int32_t>(bits + off);
        const uint32_t v = static_cast<uint32_t>(std::clamp<int64_t>(i, 0, int64_t{fb_vectors_} - 1));
        for (uint32_t comp = 0; comp < 4; ++comp) fvec_[comp] = uniform(base + v * 4 + comp);
    } else {
        for (uint32_t comp = 0; comp < 4; ++comp) {
            if (prog_.gathers.size() >= 0xFFFF) return false;
            const auto id = static_cast<uint16_t>(prog_.gathers.size());
            prog_.gathers.push_back({base, fb_vectors_, off, comp, k});
            fvec_[comp] = column_op(Op::Gather, opnd(*idx), {id, true});
        }
    }
    fvec_valid_ = true;
    return true;
}

// Dead-code removal, liveness, physical column assignment, store list.
void Compiler::finish() {
    std::vector<Store> vstores;
    for (const auto& [key, v] : stores_) {
        Store s;
        s.buffer = static_cast<uint8_t>(key.first);
        s.offset = static_cast<uint16_t>(key.second);
        s.src = {static_cast<uint16_t>(v.id), v.scalar};
        vstores.push_back(s);
        prog_.record_words[key.first] = std::max(prog_.record_words[key.first], key.second + 1);
        ++prog_.written[key.first];
    }
    lower(prog_, vcode_, vcols_, vstores, scalar_const_);
}

Program Compiler::run(std::string_view glsl) {
    for (auto& reg : r_) reg.fill(konst(0));
    pv_.fill(konst(0));
    ar_.fill(konst(0));
    ps_ = konst(0);
    enum { Header, Main, Done } phase = Header;
    int depth = 0;
    bool saw_r0 = false;
    size_t pos = 0;
    uint32_t line_no = 0;
    const auto fail = [&](std::string_view line, const char* why) {
        prog_.error = std::string(why) + " line " + std::to_string(line_no) + ": " + std::string(line.substr(0, 160));
        return prog_;
    };
    while (pos <= glsl.size()) {
        size_t nl = glsl.find('\n', pos);
        if (nl == std::string_view::npos) nl = glsl.size();
        std::string_view line = glsl.substr(pos, nl - pos);
        pos = nl + 1;
        ++line_no;
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) line.remove_suffix(1);
        if (line.empty()) continue;
        if (phase == Done) return fail(line, "text after main");
        if (phase == Header) {
            if (line == "void main() {") {
                if (!vs_regs_) return fail(line, "no VsRegs block");
                phase = Main;
                continue;
            }
            if (!header(line)) return fail(line, "header");
            continue;
        }
        static constexpr std::string_view kMain[] = {
            "uint gid = gl_GlobalInvocationID.x;",
            "if (gid >= so.x) return;",
            "vec4 R[128]; vec4 PV=vec4(0.0); float PS=0.0;",
            "vec4 AR=vec4(0.0);",
            "for (int i = 0; i < 128; ++i) R[i] = vec4(0.0);",
        };
        bool fixed = false;
        for (auto e : kMain) fixed = fixed || line == e;
        if (fixed) continue;
        static constexpr std::string_view kExecDecl = "bool execActive=true, predicateState=false; bool execStack[";
        if (line.substr(0, kExecDecl.size()) == kExecDecl) {
            Cursor c{line, kExecDecl.size()};
            uint32_t n = 0;
            if (!c.number(n) || !c.eat("]; int execStackIndex=0;") || !c.end()) return fail(line, "exec decl");
            continue;
        }
        if (line == "R[0] = vec4(intBitsToFloat(int(so.z + gid)), 0.0, 0.0, intBitsToFloat(0));") {
            if (saw_r0) return fail(line, "R0 twice");
            saw_r0 = true;
            const Val vid = column_op(Op::Vid, {}, {});
            r_[0] = {vid, konst(0), konst(0), konst(0)};
            continue;
        }
        if (line == "if (execActive) {") {  // execActive is never assigned (any assignment rejects)
            ++depth;
            continue;
        }
        if (line == "}") {
            if (depth == fvec_depth_) {  // the gather block closes: f is out of scope
                fvec_valid_ = false;
                fvec_depth_ = -1;
            }
            if (depth == 0) phase = Done;
            else --depth;
            continue;
        }
        if (gather_mode_ && line.substr(0, 13) == "{ vec4 f = fb") {
            if (!gather_open(line)) {
                if (!poison_mode_) return fail(line, "gather");
                if (!poison_line(line, depth)) return fail(line, "gather (poison)");
                continue;
            }
            ++depth;
            fvec_depth_ = depth;
            continue;
        }
        if (!statement(line)) {
            if (!poison_mode_) return fail(line, "statement");
            if (!poison_line(line, depth)) return fail(line, "statement (poison)");
        }
    }
    if (phase != Done) return fail("", "main not closed");
    if (poisoned_store_) return fail("", "store of an unread value (poison)");
    if (!saw_r0) return fail("", "no vertex-id line");
    if (stores_.empty()) return fail("", "no stream writes");
    if (prog_.scalar_init.size() > 0xFFFF || vcols_ > 0xFFFF) return fail("", "too large");
    finish();
    return prog_;
}

constexpr uint32_t kChunk = 64;

template <Op op, bool AS, bool BS>
void column_loop(uint32_t* __restrict d, const uint32_t* a, const uint32_t* b, uint32_t sa, uint32_t sb,
                 uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t x = AS ? sa : a[i];
        const uint32_t y = BS ? sb : b[i];
        if constexpr (op == Op::Add) d[i] = op_add(x, y);
        else if constexpr (op == Op::Mul) d[i] = op_mul(x, y);
        else d[i] = op_mul0(x, y);
    }
}

template <Op op>
void binary(uint32_t* d, const Instr& ins, uint32_t* cols, const uint32_t* scalars, uint32_t n) {
    const uint32_t* a = ins.a.scalar ? nullptr : cols + size_t{ins.a.index} * kChunk;
    const uint32_t* b = ins.b.scalar ? nullptr : cols + size_t{ins.b.index} * kChunk;
    const uint32_t sa = ins.a.scalar ? scalars[ins.a.index] : 0;
    const uint32_t sb = ins.b.scalar ? scalars[ins.b.index] : 0;
    // d may alias a or b (elementwise, same index) -> copy through a temp when it does
    alignas(16) uint32_t tmp[kChunk];
    uint32_t* out = (d == a || d == b) ? tmp : d;
    if (ins.a.scalar) column_loop<op, true, false>(out, a, b, sa, sb, n);
    else if (ins.b.scalar) column_loop<op, false, true>(out, a, b, sa, sb, n);
    else column_loop<op, false, false>(out, a, b, sa, sb, n);
    if (out == tmp) std::memcpy(d, tmp, n * 4u);
}

// Integer ops and CND selects (rare): operands read through broadcast temps.
void generic(uint32_t* d, const Instr& ins, const uint32_t* cols, const uint32_t* scalars, uint32_t n) {
    alignas(16) uint32_t t[3][kChunk];
    const uint32_t* src[3];
    const Operand* ops[3] = {&ins.a, &ins.b, &ins.c};
    for (int k = 0; k < 3; ++k) {
        if (ops[k]->scalar) {
            for (uint32_t i = 0; i < n; ++i) t[k][i] = scalars[ops[k]->index];
            src[k] = t[k];
        } else {
            src[k] = cols + size_t{ops[k]->index} * kChunk;
        }
    }
    alignas(16) uint32_t out[kChunk];
    for (uint32_t i = 0; i < n; ++i) out[i] = eval(ins.op, src[0][i], src[1][i], src[2][i]);
    std::memcpy(d, out, n * 4u);
}

}  // namespace

namespace {
std::atomic<int> g_gather_override{-1};
}
void set_gather_for_test(int value) { g_gather_override = value; }
bool gather_enabled() {
    const int o = g_gather_override.load();
    if (o >= 0) return o != 0;
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_SO_GATHER");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}

Program compile(std::string_view glsl) {
    CompileOptions o;
    o.gather = gather_enabled();
    return compile(glsl, o);
}
Program compile(std::string_view glsl, const CompileOptions& options) {
    return Compiler{options.poison_dead, options.gather}.run(glsl);
}

// nxcull: a line the front end cannot read. Accepted only when every location it can write is
// found syntactically (each `lvalue = ` of the line); those become poison. Control flow that
// could make later code conditional (exec mask writes, loops, breaks, returns) rejects.
bool Compiler::poison_lvalue(std::string_view lv) {
    const auto swz = [](std::string_view s, std::array<bool, 4>& m) {
        if (s.empty() || s.size() > 4) return false;
        for (char ch : s) {
            const int k = ch == 'x' ? 0 : ch == 'y' ? 1 : ch == 'z' ? 2 : ch == 'w' ? 3 : -1;
            if (k < 0) return false;
            m[k] = true;
        }
        return true;
    };
    std::array<bool, 4> m{};
    if (lv.substr(0, 2) == "R[") {
        Cursor c{lv, 2};
        uint32_t n = 0;
        if (!c.number(n) || n >= 128 || !c.eat("]")) return false;
        if (c.end()) m.fill(true);
        else if (!c.eat(".") || !swz(lv.substr(c.p), m)) return false;
        for (int k = 0; k < 4; ++k)
            if (m[k]) r_[n][k] = poison();
        return true;
    }
    const size_t dot = lv.find('.');
    const std::string_view base = lv.substr(0, std::min(dot, lv.find('[')));
    if (base == "PV" || base == "AR") {
        if (lv.find('[') != std::string_view::npos) return false;
        if (dot == std::string_view::npos) m.fill(true);
        else if (!swz(lv.substr(dot + 1), m)) return false;
        auto& v = base == "PV" ? pv_ : ar_;
        for (int k = 0; k < 4; ++k)
            if (m[k]) v[k] = poison();
        return true;
    }
    if (base == "PS") {
        if (lv != "PS") return false;
        ps_ = poison();
        return true;
    }
    Cursor c{base};
    std::string_view name;
    if (!c.ident(name) || !c.end()) return false;
    if (name == "R" || name == "c" || name == "b" || name == "soOut" || name == "soIn" || name == "gid" ||
        name.substr(0, 6) == "soBase" || inputs_.count(std::string(name)) != 0)
        return false;
    temps_[std::string(name)] = poison();
    return true;
}

bool Compiler::poison_line(std::string_view line, int& depth) {
    static constexpr std::string_view kNever[] = {
        "execActive =", "execActive=", "execStack", "execStackIndex", "loopActive", "while", "break",
        "continue", "for (", "for(", "return", "discard", "++", "--", "+=", "-=", "*=", "/=", "|=", "&=",
        "^=", "%=", "<<=", ">>=", "soOut", "gl_",
    };
    for (auto k : kNever)
        if (line.find(k) != std::string_view::npos) return false;
    int opens = 0, closes = 0;
    for (char ch : line) {
        opens += ch == '{';
        closes += ch == '}';
    }
    bool wrote = false;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] != '=') continue;
        const char prev = i > 0 ? line[i - 1] : ' ';
        const char next = i + 1 < line.size() ? line[i + 1] : ' ';
        if (next == '=' || prev == '=' || prev == '!' || prev == '<' || prev == '>') continue;
        size_t j = i;
        while (j > 0 && line[j - 1] == ' ') --j;
        size_t k = j;
        while (k > 0 && (Cursor::ident_char(line[k - 1]) || line[k - 1] == '.' || line[k - 1] == '[' ||
                         line[k - 1] == ']'))
            --k;
        if (k == j || !poison_lvalue(line.substr(k, j - k))) return false;
        wrote = true;
    }
    if (!wrote && opens == 0 && closes == 0) return false;  // an effect we cannot name
    depth += opens - closes;
    return depth >= 0;
}

bool run(const Program& p, const Job& job, std::string* why) {
    const auto reject = [&](const char* text) {
        if (why) *why = text;
        return false;
    };
    if (!p.ok()) return reject("no program");
    if (p.input_slots > job.slots || (p.input_slots != 0 && job.input == nullptr && job.planes == nullptr))
        return reject("input slots");
    if (p.uniform_words > job.uniform_words) return reject("uniform words");
    for (const auto& s : p.stores) {
        const uint32_t b = s.buffer;
        if (job.stride[b] == 0 || p.record_words[b] > job.stride[b]) return reject("record past stride");
        if (job.vertices != 0 &&
            uint64_t{job.base[b]} + uint64_t{job.vertices - 1} * job.stride[b] + p.record_words[b] > job.out_words)
            return reject("record past out");
    }
    thread_local std::vector<uint32_t> scalars;
    thread_local std::vector<uint32_t> cols;
    scalars.assign(p.scalar_init.begin(), p.scalar_init.end());
    for (const auto& u : p.uniform_loads) scalars[u.scalar] = job.uniforms[u.word];
    for (const auto& ins : p.scalar_code)
        scalars[ins.dst] = eval(ins.op, scalars[ins.a.index], scalars[ins.b.index], scalars[ins.c.index]);
    cols.resize(std::max<size_t>(1, size_t{p.columns} * kChunk));
    uint32_t* const c = cols.data();
    const uint32_t* const s = scalars.data();
    const size_t row = size_t{job.slots} * 4u;
    for (uint32_t v0 = 0; v0 < job.vertices; v0 += kChunk) {
        const uint32_t n = std::min(kChunk, job.vertices - v0);
        for (const auto& ins : p.code) {
            uint32_t* d = c + size_t{ins.dst} * kChunk;
            switch (ins.op) {
            case Op::Load: {
                if (job.planes != nullptr) {  // yarn2 SO_FAST planar input
                    const uint32_t* plane = job.planes[ins.a.index];
                    const uint32_t pw = job.plane_words[ins.a.index];
                    if (plane == nullptr || ins.b.index >= pw) {
                        std::memset(d, 0, n * 4u);
                    } else {
                        const uint32_t* src = plane + size_t{v0} * pw + ins.b.index;
                        for (uint32_t i = 0; i < n; ++i) d[i] = src[size_t{i} * pw];
                    }
                    break;
                }
                const uint32_t* src = job.input + size_t{v0} * row + size_t{ins.a.index} * 4u + ins.b.index;
                for (uint32_t i = 0; i < n; ++i) d[i] = src[size_t{i} * row];
                break;
            }
            case Op::Vid:
                for (uint32_t i = 0; i < n; ++i) d[i] = job.first + v0 + i;
                break;
            case Op::Add: binary<Op::Add>(d, ins, c, s, n); break;
            case Op::Mul: binary<Op::Mul>(d, ins, c, s, n); break;
            case Op::Mul0: binary<Op::Mul0>(d, ins, c, s, n); break;
            case Op::Neg: {
                const uint32_t* a = c + size_t{ins.a.index} * kChunk;
                for (uint32_t i = 0; i < n; ++i) d[i] = op_neg(a[i]);
                break;
            }
            case Op::Abs: {
                const uint32_t* a = c + size_t{ins.a.index} * kChunk;
                for (uint32_t i = 0; i < n; ++i) d[i] = op_abs(a[i]);
                break;
            }
            case Op::Gather: {  // nusoport: elementwise, so d may alias a
                const GatherSpec& g = p.gathers[ins.b.index];
                const uint32_t* a = ins.a.scalar ? nullptr : c + size_t{ins.a.index} * kChunk;
                const uint32_t sa = ins.a.scalar ? s[ins.a.index] : 0;
                const uint32_t* u = job.uniforms + g.base + g.comp;
                const int32_t hi = static_cast<int32_t>(g.vectors) - 1;
                for (uint32_t i = 0; i < n; ++i) {
                    const int32_t k = static_cast<int32_t>((a ? a[i] : sa) + g.offset);
                    const int32_t v = k < 0 ? 0 : k > hi ? hi : k;
                    d[i] = u[size_t(v) * 4u];
                }
                break;
            }
            default: generic(d, ins, c, s, n); break;
            }
        }
        for (const auto& st : p.stores) {
            uint32_t* o = job.out + job.base[st.buffer] + size_t{v0} * job.stride[st.buffer] + st.offset;
            const size_t stride = job.stride[st.buffer];
            if (st.src.scalar) {
                const uint32_t v = s[st.src.index];
                for (uint32_t i = 0; i < n; ++i) o[i * stride] = v;
            } else {
                const uint32_t* a = c + size_t{st.src.index} * kChunk;
                for (uint32_t i = 0; i < n; ++i) o[i * stride] = a[i];
            }
        }
    }
    return true;
}

// ---- yarn2 NWIIU_SO_SPEC -------------------------------------------------------

bool eval_scalars(const Program& p, const uint32_t* uniforms, size_t uniform_words, std::vector<uint32_t>& s) {
    if (p.uniform_words > uniform_words) return false;
    s.assign(p.scalar_init.begin(), p.scalar_init.end());
    for (const auto& u : p.uniform_loads) s[u.scalar] = uniforms[u.word];
    for (const auto& ins : p.scalar_code) s[ins.dst] = eval(ins.op, s[ins.a.index], s[ins.b.index], s[ins.c.index]);
    return true;
}

uint64_t spec_key(const Program& p, const uint32_t* s) {
    uint64_t k = 0;
    for (size_t i = 0; i < p.spec_slots.size() && i < 32; ++i) {
        const uint32_t v = s[p.spec_slots[i]];
        const uint64_t c = (v & 0x7FFFFFFFu) == 0 ? 1u : v == 0x3F800000u ? 2u : 0u;
        k |= c << (2 * i);
    }
    return k;
}

namespace {
constexpr uint8_t kQuiet = 1;    // never a signalling NaN (an arithmetic result)
constexpr uint8_t kNotNeg0 = 2;  // never the bits of -0
uint8_t const_flags(uint32_t bits) {
    const bool snan = (bits & 0x7F800000u) == 0x7F800000u && (bits & 0x007FFFFFu) != 0 && (bits & 0x00400000u) == 0;
    return static_cast<uint8_t>((snan ? 0 : kQuiet) | (bits == 0x80000000u ? 0 : kNotNeg0));
}
}  // namespace

Program specialise(const Program& p, uint64_t key) {
    Program v = p;
    if (!p.ok()) return v;
    const size_t ns = p.scalar_init.size();
    std::vector<bool> sconst(ns, true);
    for (const auto& u : p.uniform_loads) sconst[u.scalar] = false;
    for (const auto& i : p.scalar_code) sconst[i.dst] = false;
    std::vector<uint8_t> sclass(ns, 0);  // per-job class from the key: 1 zero, 2 one
    for (size_t i = 0; i < p.spec_slots.size() && i < 32; ++i)
        sclass[p.spec_slots[i]] = static_cast<uint8_t>((key >> (2 * i)) & 3u);
    std::unordered_map<uint32_t, uint16_t> kslot;
    for (size_t i = 0; i < ns; ++i)
        if (sconst[i]) kslot.emplace(p.scalar_init[i], static_cast<uint16_t>(i));
    const auto konst = [&](uint32_t bits) -> Operand {
        auto it = kslot.find(bits);
        if (it != kslot.end()) return {it->second, true};
        const auto slot = static_cast<uint16_t>(v.scalar_init.size());
        v.scalar_init.push_back(bits);
        sconst.push_back(true);
        sclass.push_back(0);
        kslot.emplace(bits, slot);
        return {slot, true};
    };
    const auto is_const = [&](Operand o, uint32_t& bits) {
        if (!o.scalar || !sconst[o.index]) return false;
        bits = v.scalar_init[o.index];
        return true;
    };
    const auto cls = [&](Operand o) -> uint8_t {  // 1 zero, 2 one, 0 other / column
        if (!o.scalar) return 0;
        uint32_t bits = 0;
        if (is_const(o, bits)) return (bits & 0x7FFFFFFFu) == 0 ? 1 : bits == 0x3F800000u ? 2 : 0;
        return sclass[o.index];
    };
    std::vector<Instr> vcode;
    std::vector<uint8_t> vflags;
    uint32_t vcols = 0;
    const auto flags = [&](Operand o) -> uint8_t {
        uint32_t bits = 0;
        if (o.scalar) return is_const(o, bits) ? const_flags(bits) : 0;
        return vflags[o.index];
    };
    const auto emit = [&](Op op, Operand a, Operand b, Operand c, uint8_t f) -> Operand {
        vcode.push_back({op, static_cast<uint16_t>(vcols), a, b, c});
        vflags.push_back(f);
        return {static_cast<uint16_t>(vcols++), false};
    };
    const auto scalar_op = [&](Op op, Operand a, Operand b, Operand c) -> Operand {
        uint32_t ka = 0, kb = 0, kc = 0;
        const bool unary = op == Op::Neg || op == Op::Abs;
        const bool cnd = is_cnd(op);
        if (is_const(a, ka) && (unary || is_const(b, kb)) && (!cnd || is_const(c, kc)))
            return konst(eval(op, ka, kb, kc));
        const auto slot = static_cast<uint16_t>(v.scalar_init.size());
        v.scalar_init.push_back(0);
        sconst.push_back(false);
        sclass.push_back(0);
        v.scalar_code.push_back({op, slot, a, unary ? Operand{0, true} : b, cnd ? c : Operand{0, true}});
        return {slot, true};
    };
    const auto add_zero = [&](Operand x) -> Operand {  // exactly x + 0.0
        if (x.scalar) return scalar_op(Op::Add, x, konst(0), {0, true});
        if ((flags(x) & (kQuiet | kNotNeg0)) == (kQuiet | kNotNeg0)) return x;
        return emit(Op::Add, x, konst(0), {0, true}, kQuiet | kNotNeg0);
    };
    std::vector<Operand> cur(std::max<uint32_t>(1, p.columns), Operand{0, true});
    const auto map = [&](Operand o) { return o.scalar ? o : cur[o.index]; };
    for (const auto& ins : p.code) {
        Operand r{};
        if (ins.op == Op::Load || ins.op == Op::Vid) {
            r = emit(ins.op, ins.a, ins.b, ins.c, 0);
            cur[ins.dst] = r;
            continue;
        }
        const Operand a = map(ins.a), b = map(ins.b), c = map(ins.c);
        const bool unary = ins.op == Op::Neg || ins.op == Op::Abs;
        const bool cnd = is_cnd(ins.op);
        const bool all_scalar = a.scalar && (unary || b.scalar) && (!cnd || c.scalar);
        uint32_t ka = 0, kb = 0;
        switch (ins.op) {
        case Op::Mul0: {
            const uint8_t ca = cls(a), cb = cls(b);
            if (ca == 1 || cb == 1) r = konst(0);
            else if (ca == 2) r = add_zero(b);
            else if (cb == 2) r = add_zero(a);
            else if (all_scalar) r = scalar_op(ins.op, a, b, c);
            else r = emit(ins.op, a, b, c, kQuiet);
            break;
        }
        case Op::Add:
            if (all_scalar) r = scalar_op(ins.op, a, b, c);
            else if (is_const(a, ka) && ka == 0) r = add_zero(b);
            else if (is_const(b, kb) && kb == 0) r = add_zero(a);
            else r = emit(ins.op, a, b, c,
                          static_cast<uint8_t>(kQuiet | ((flags(a) | flags(b)) & kNotNeg0)));
            break;
        case Op::Mul:
            r = all_scalar ? scalar_op(ins.op, a, b, c) : emit(ins.op, a, b, c, kQuiet);
            break;
        case Op::Neg:
            r = all_scalar ? scalar_op(ins.op, a, b, c) : emit(ins.op, a, b, c, flags(a) & kQuiet);
            break;
        case Op::Abs:
            r = all_scalar ? scalar_op(ins.op, a, b, c)
                           : emit(ins.op, a, b, c, static_cast<uint8_t>((flags(a) & kQuiet) | kNotNeg0));
            break;
        case Op::Gather:  // nusoport: reads the uniform image per vertex; never a scalar op
            r = emit(ins.op, a, b, c, 0);
            break;
        default:
            if (cnd && is_const(a, ka)) r = eval(ins.op, ka, 1, 0) ? b : c;
            else if (all_scalar) r = scalar_op(ins.op, a, b, c);
            else r = emit(ins.op, a, b, c, cnd ? static_cast<uint8_t>(flags(b) & flags(c)) : 0);
            break;
        }
        cur[ins.dst] = r;
    }
    std::vector<Store> stores = p.stores;
    for (auto& st : stores) st.src = map(st.src);
    lower(v, vcode, vcols, std::move(stores), sconst);
    return v;
}

const Program* SpecCache::get(const Program& generic, uint64_t key, bool* built) {
    if (built) *built = false;
    for (const auto& [k, prog] : variants_)
        if (k == key) return &prog;
    if (variants_.size() >= cap_) return &generic;
    variants_.emplace_back(key, specialise(generic, key));
    if (built) *built = true;
    return &variants_.back().second;
}

}  // namespace nwii::runtime::socpu
