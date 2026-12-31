#ifdef TRANSLATOR_PC
#include "object.h"

#include <cstdio>
#include <cstring>

#include "a64.h"

namespace translator {
namespace {

// the parts of the ELF format an object needs (64 bits, little endian, as this PC is)
struct Head {
    u8 ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct Section {
    u32 name, type;
    u64 flags, addr, offset, size;
    u32 link, info;
    u64 align, entsize;
};
struct Symbol {
    u32 name;
    u8 info, other;
    u16 section;
    u64 value, size;
};
struct Rela {
    u64 offset, info;
    s64 addend;
};
static_assert(sizeof(Head) == 64 && sizeof(Section) == 64 && sizeof(Symbol) == 24 && sizeof(Rela) == 24);
enum : u32 { PROGBITS = 1, SYMTAB = 2, STRTAB = 3, RELA = 4 };
enum : u64 { WRITE = 1, ALLOC = 2, EXEC = 4, INFO_LINK = 0x40 };
enum : u8 { LOCAL = 0 << 4, GLOBAL = 1 << 4, OBJECT = 1, FUNC = 2, SECTION = 3 };
enum : u32 { ABS64 = 257, PAGE = 275, ADD_LOW = 277, JUMP26 = 282, CALL26 = 283 };

struct Names {
    std::vector<char> text = {0};
    u32 add(const std::string &s) {
        const u32 at = text.size();
        text.insert(text.end(), s.c_str(), s.c_str() + s.size() + 1);
        return at;
    }
};

}  // namespace

bool write_object(const Program &p, std::vector<Piece> &pieces, const std::vector<Code::Entry> &entries, const std::map<std::string, u32> &classes,
                  const std::string &out, u64 &bytes, std::string &why) {
    // sections: none, the pieces (each its own, so that the linker can put its jumps to far code between them), the read-only data, the
    // tables, then the relocations, the symbols and the names
    const u32 n = pieces.size(), ro_section = n + 1, table_section = n + 2;
    std::vector<u32> piece_of(p.keys.size());
    for (u32 k = 0; k < n; k++)
        for (u32 f = 0; f < pieces[k].count; f++) piece_of[pieces[k].first + f] = k;
    const auto start = [&](u32 f) { return 4ull * pieces[piece_of[f]].code.start[f - pieces[piece_of[f]].first]; };

    Names names, section_names;
    std::vector<Symbol> symbols = {{}};
    for (u32 k = 1; k <= table_section; k++) symbols.push_back({0, LOCAL | SECTION, 0, (u16)k, 0, 0});  // (symbol k: section k)
    const u32 code_mark = names.add("$x");
    for (const Piece &c : pieces) {
        const u16 section = &c - pieces.data() + 1;
        symbols.push_back({code_mark, LOCAL, 0, section, 0, 0});
        for (u32 f = 0; f < c.count; f++) {  // (the functions' names: for tools/switch/prof_symbols.py and who debugs)
            const u32 key = p.keys[c.first + f];
            char b[16];
            snprintf(b, sizeof b, "%c_%08x", key & 1 ? 't' : 'f', key & ~1u);
            const u64 at = 4ull * c.code.start[f], end = f + 1 < c.count ? 4ull * c.code.start[f + 1] : 4ull * c.code.text.size();
            symbols.push_back({names.add(b), LOCAL | FUNC, 0, section, at, end - at});
        }
    }
    const u32 locals = symbols.size();
    const auto outside = [&](const char *name) {
        symbols.push_back({names.add(name), GLOBAL, 0, 0, 0, 0});
        return (u32)symbols.size() - 1;
    };
    static const char *const imports[IMPORTS] = {"rt_dispatch", "rt_svc", "rt_preempt", "rt_undefined", "rt_jmp_tail"};
    u32 import[IMPORTS];
    for (u32 k = 0; k < IMPORTS; k++) import[k] = outside(imports[k]);
    const u32 g_mem = outside("g_mem"), flag = outside("rt_preempt_flag");

    std::vector<std::vector<Rela>> relas(n);
    const auto to = [](u32 symbol, u32 type) { return (u64)symbol << 32 | type; };
    for (u32 k = 0; k < n; k++) {
        Code &c = pieces[k].code;
        for (const Ref &r : c.refs) {
            u32 &w = c.text[r.at];
            const u64 at = 4ull * r.at;
            if (r.kind == Ref::RUNTIME) {
                relas[k].push_back({at, to(import[r.to], w >> 31 ? CALL26 : JUMP26), 0});
                continue;
            }
            u32 symbol = r.to == G_MEM ? g_mem : flag;
            s64 add = 0;
            if (r.kind == Ref::FUNC || (r.to != G_MEM && r.to != PREEMPT_FLAG)) {
                const int f = p.index(r.to);
                if (f < 0) return why = "a jump to a function that isn't there", false;
                symbol = piece_of[f] + 1, add = start(f);
            }
            if (r.kind == Ref::FUNC) {
                if (symbol == k + 1) w |= (u32)((add - (s64)at) >> 2) & 0x3FFFFFF;
                else relas[k].push_back({at, to(symbol, w >> 31 ? CALL26 : JUMP26), add});
            } else if (r.kind == Ref::GOT_PAGE) {
                relas[k].push_back({at, to(symbol, PAGE), add});
            } else {  // (everything is in one program here: the address itself, not the word that holds it)
                w = a64::X | a64::add_imm(a64::ADD, w & 31, w >> 5 & 31, 0);
                relas[k].push_back({at, to(symbol, ADD_LOW), add});
            }
        }
    }

    std::vector<u8> ro, table;
    std::vector<Rela> table_rela;
    const auto global = [&](const char *name, u32 section, u64 at, u64 size) {
        symbols.push_back({names.add(name), GLOBAL | OBJECT, 0, (u16)section, at, size});
    };
    const auto count = [&](const char *name, u32 v) {
        ro.resize((ro.size() + 3) & ~3u);
        global(name, ro_section, ro.size(), 4);
        ro.insert(ro.end(), (const u8 *)&v, (const u8 *)&v + 4);
    };
    const auto text = [&](const std::string &s) {
        const u64 at = ro.size();
        ro.insert(ro.end(), s.c_str(), s.c_str() + s.size() + 1);
        return at;
    };
    const auto put = [&](const void *v, size_t size) { table.insert(table.end(), (const u8 *)v, (const u8 *)v + size); };
    const auto pointer = [&](u32 section, u64 at) {
        const u64 none = 0;
        table_rela.push_back({table.size(), to(section, ABS64), (s64)at}), put(&none, 8);
    };
    // GuestEntry, GuestClass and GuestCro (cpu.h)
    global("guest_entries", table_section, 0, 24 * entries.size());
    for (const Code::Entry &e : entries) {
        const u32 head[2] = {e.addr, 0}, tail[2] = {e.number, 0};
        put(head, 8), pointer(piece_of[e.function] + 1, start(e.function)), put(tail, 8);
    }
    count("guest_entry_count", entries.size());
    if (!classes.empty()) {
        global("guest_classes", table_section, table.size(), 16 * classes.size());
        for (const auto &[name, vptr] : classes) {
            const u32 tail[2] = {vptr, 0};
            pointer(ro_section, text(name)), put(tail, 8);
        }
        count("guest_class_count", classes.size());
    }
    if (p.cros.has_static) count("guest_has_static_module", 1);
    if (!p.cros.mods.empty()) {
        global("guest_cros", table_section, table.size(), 16 * p.cros.mods.size());
        for (const Cro &c : p.cros.mods) {
            const u32 tail[2] = {c.base, c.slot_size()};
            pointer(ro_section, text(c.name)), put(tail, 8);
        }
        count("guest_cro_count", p.cros.mods.size());
    }

    std::vector<std::pair<Section, const void *>> sections(1);
    const auto section = [&](const char *name, u32 type, u64 flags, const void *data, u64 size, u64 align, u64 entsize = 0, u32 link = 0, u32 info = 0) {
        sections.push_back({{section_names.add(name), type, flags, 0, 0, size, link, info, align, entsize}, data});
    };
    u32 with_rela = 1;  // (the tables')
    for (const auto &r : relas) with_rela += !r.empty();
    const u32 symtab = table_section + with_rela + 1;
    if (symtab + 4 >= 0xFF00) return why = "too many functions for one object", false;
    for (const Piece &c : pieces) section(".text.game", PROGBITS, ALLOC | EXEC, c.code.text.data(), 4 * c.code.text.size(), 16);
    section(".rodata.game", PROGBITS, ALLOC, ro.data(), ro.size(), 4);
    section(".data.rel.ro.game", PROGBITS, ALLOC | WRITE, table.data(), table.size(), 8);
    for (u32 k = 0; k < n; k++)
        if (!relas[k].empty()) section(".rela.text.game", RELA, INFO_LINK, relas[k].data(), sizeof(Rela) * relas[k].size(), 8, sizeof(Rela), symtab, k + 1);
    section(".rela.data.rel.ro.game", RELA, INFO_LINK, table_rela.data(), sizeof(Rela) * table_rela.size(), 8, sizeof(Rela), symtab, table_section);
    section(".symtab", SYMTAB, 0, symbols.data(), sizeof(Symbol) * symbols.size(), 8, sizeof(Symbol), symtab + 1, locals);
    section(".strtab", STRTAB, 0, names.text.data(), names.text.size(), 1);
    section(".note.GNU-stack", PROGBITS, 0, nullptr, 0, 1);
    section(".shstrtab", STRTAB, 0, nullptr, 0, 1);
    sections.back().first.size = section_names.text.size(), sections.back().second = section_names.text.data();

    u64 at = sizeof(Head);
    const auto align = [](u64 v, u64 to) { return (v + to - 1) / to * to; };
    for (size_t k = 1; k < sections.size(); k++) {
        Section &s = sections[k].first;
        s.offset = at = align(at, s.align), at += s.size;
    }
    Head h = {{0x7F, 'E', 'L', 'F', 2, 1, 1}, 1, 183, 1, 0, 0, align(at, 8), 0, sizeof(Head), 0, 0, sizeof(Section), (u16)sections.size(), (u16)(sections.size() - 1)};

    const std::string tmp = out + ".tmp";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return why = "can't write " + tmp, false;
    setvbuf(f, nullptr, _IOFBF, 1 << 20);
    bool ok = true;
    u64 written = 0;
    const auto write = [&](const void *d, u64 size) { ok = ok && (!size || fwrite(d, 1, size, f) == size), written += size; };
    const auto fill = [&](u64 to) {
        static const u8 zeros[16] = {};
        while (ok && written < to) write(zeros, std::min<u64>(sizeof zeros, to - written));
    };
    write(&h, sizeof h);
    for (size_t k = 1; k < sections.size(); k++) fill(sections[k].first.offset), write(sections[k].second, sections[k].first.size);
    fill(h.shoff);
    for (const auto &s : sections) write(&s.first, sizeof(Section));
    ok = !fclose(f) && ok;
    if (ok) remove(out.c_str()), ok = !rename(tmp.c_str(), out.c_str());
    if (!ok) return remove(tmp.c_str()), why = "can't write " + out + " (is the disk full?)", false;
    return bytes = written, true;
}

}  // namespace translator
#endif
