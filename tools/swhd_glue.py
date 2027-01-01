#!/usr/bin/env python3
"""Write the NativeU glue for a swhd-base recomp.py output directory (macyoshi-swhdcpu 2026-12-31).

usage: swhd_glue.py GEN_DIR OUT_C
       swhd_glue.py --rewrite GEN_DIR OUT_DIR   (code files with data page constants -> slot addresses)
       swhd_glue.py --sites CONFIG_TOML          (recomp.py "@ADDR" sites for the config's code-patch rows, stdout)

GEN_DIR is the output of swhd-base `tools/recomp/recomp.py --title <t> <rpx> GEN_DIR` (funcs.h, table.c, code_*.c).
OUT_C gets, in place of the generator's weak imports.c:
  - one strong `void imp_<lib>_<name>(Cpu* c)` per function import of table.c's g_recomp_imports, calling
    nwii_swhd_import(c, <slot>) (the runtime runs the import through NativeU's HLE layer: runtime/swhd_cpu.h);
  - (asa-mac-swhdcpu) for every runtime hook the generator declared in funcs.h (`void hook_X(Cpu* c);`, a title's
    hooks.txt: Switch-side C++ that NativeU does not have), `void hook_X(Cpu* c) { f_X_orig(c); }`: the game's own code.
  - the import slot list and a constructor that registers the module (nwii_swhd_register) when the dylib loads;
  - one `void site_<ADDR>(Cpu* c)` per instruction-level site of funcs.h, calling nwii_swhd_site(c, <ADDR>) (the
    runtime honours an installed code patch there: runtime/swhd_cpu.h forced_cr).
--sites lists, as "@ADDR" lines for recomp.py (RECOMP_EXTRA_HOOKS=<file>), every word of the config's
NWIIU_CODE_PATCH_<NAME> rows that the tier can honour at a site (a bc on one CR bit -> b to the same target / nop),
and the block start of every TaskWait / TaskSignal row of [hle_hooks] (runtime/swhd_cpu.h register_task_site).
Data imports (is_func 0) need no glue: the generated code loads them from guest memory, where NativeU's loader
put them. The file holds addresses and names of the title's imports only (no code); it is generated next to the
game code and, like it, stays local.
"""
import os
import re
import sys

ROW = re.compile(r'\{0x([0-9A-Fa-f]{8})u, 0x([0-9A-Fa-f]{8})u, "([^"]*)", "([^"]*)", ([01]), ([A-Za-z0-9_]+)\}')


def parse_imports(table_text):
    start = table_text.find("const RecompImport g_recomp_imports[] = {")
    if start < 0:
        raise SystemExit("swhd_glue: table.c has no g_recomp_imports")
    end = table_text.find("};", start)
    rows = []
    for m in ROW.finditer(table_text, start, end):
        slot, addr, lib, name, is_func, fn = m.groups()
        rows.append((int(slot, 16), int(addr, 16), lib, name, is_func == "1", fn))
    count = re.search(r"const unsigned g_recomp_import_count = (\d+);", table_text)
    if count is None or int(count.group(1)) != len(rows):
        raise SystemExit("swhd_glue: g_recomp_imports has %d rows, g_recomp_import_count says %s"
                         % (len(rows), count.group(1) if count else "nothing"))
    return rows


HOOK = re.compile(r"^void hook_([0-9A-F]{8})\(Cpu\* c\);", re.M)


def parse_hooks(funcs_text):
    """addresses of the hooked functions funcs.h declares (sorted, unique)"""
    return sorted({int(a, 16) for a in HOOK.findall(funcs_text)})


SITE = re.compile(r"^void site_([0-9A-Fa-f]{8})\(Cpu\* c\);", re.M)
TASK_ROW = re.compile(r'^\s*"([0-9A-Fa-f]{8})"\s*=\s*"(TaskWait|TaskSignal)\(', re.M)
PATCH_ROW = re.compile(r'^\s*NWIIU_CODE_PATCH_([A-Za-z0-9_]+)\s*=\s*(?:"([^"]*)"|\'([^\']*)\')', re.M)


def parse_sites(funcs_h_text):
    """The instruction-level sites recomp.py declared in funcs.h ("@ADDR" hooks), as addresses."""
    return sorted({int(m.group(1), 16) for m in SITE.finditer(funcs_h_text)})


def forced_cr(address, old, new):
    """Mirror of runtime/swhd_cpu.h forced_cr: (cr bit, value) or None."""
    if old >> 26 != 16 or old & 3:
        return None
    bo, bi = (old >> 21) & 31, (old >> 16) & 31
    if not bo & 0x04 or bo & 0x10:
        return None
    if 8 <= bi < 20:  # cr2-cr4 are nonvolatile: a forced bit could be read later
        return None
    if_true = bool(bo & 0x08)
    if new == 0x60000000:
        take = False
    elif new >> 26 == 18 and not new & 3:
        bd = (old & 0xFFFC) - (0x10000 if old & 0x8000 else 0)
        li = (new & 0x03FFFFFC) - (0x04000000 if new & 0x02000000 else 0)
        if bd != li:
            return None
        take = True
    else:
        return None
    return bi, 1 if take == if_true else 0


def config_sites(toml_text):
    """[(address, patch name)] of the honourable code-patch words in a title config (any env profile)."""
    out = []
    for m in PATCH_ROW.finditer(toml_text):
        name = m.group(1).lower()
        for word in re.split(r"[;,]", m.group(2) if m.group(2) is not None else m.group(3)):
            word = word.strip()
            if not word:
                continue
            mm = re.fullmatch(r"([0-9A-Fa-f]{1,8})\s*:\s*([0-9A-Fa-f]{1,8})\s*>\s*([0-9A-Fa-f]{1,8})", word)
            if mm is None:
                raise SystemExit("swhd_glue: bad code patch word %r in NWIIU_CODE_PATCH_%s" % (word, m.group(1)))
            addr, old, new = (int(x, 16) for x in mm.groups())
            if forced_cr(addr, old, new) is not None:
                out.append((addr, name))
            else:
                sys.stderr.write("swhd_glue: %s %08X not honourable under the tier (not a one-bit bc -> b / nop)\n"
                                 % (name, addr))
    for m in TASK_ROW.finditer(toml_text):  # [hle_hooks] task rows: the runtime runs the row's trampoline there
        out.append((int(m.group(1), 16), m.group(2).lower()))
    return sorted(set(out))


def glue(rows, hooks=(), sites=()):
    out = ["/* generated by NativeU tools/swhd_glue.py: import glue + module registration (local, not committed) */",
           '#include "funcs.h"', '#include "recomp_table.h"', '#include "guest_addr.h"', "",
           "void nwii_swhd_import(Cpu* c, uint32_t slot);", ""]
    funcs = [r for r in rows if r[4]]
    seen = set()
    for slot, _addr, lib, name, _f, fn in funcs:
        if fn in seen:
            raise SystemExit("swhd_glue: two imports bind %s" % fn)
        seen.add(fn)
        out.append("void %s(Cpu* c) { nwii_swhd_import(c, 0x%08Xu); } /* %s.%s */" % (fn, slot, lib, name))
    if hooks:
        out += ["", "/* runtime hooks: NativeU has no Switch-side bodies; each runs the game's own code */"]
        out += ["void hook_%08X(Cpu* c) { f_%08X_orig(c); }" % (a, a) for a in hooks]
    if sites:
        out += ["", "void nwii_swhd_site(Cpu* c, uint32_t addr);"]
        out += ["void site_%08X(Cpu* c) { nwii_swhd_site(c, 0x%08Xu); }" % (a, a) for a in sites]
    out += ["", "static const uint32_t g_nwii_swhd_slots[%d] = {" % max(1, len(funcs))]
    out += ["    0x%08Xu," % r[0] for r in funcs] or ["    0u,"]
    data = [r for r in rows if not r[4]]
    out += ["};", "", "static const uint32_t g_nwii_swhd_sites[%d] = {" % max(1, len(sites))]
    out += ["    0x%08Xu," % a for a in sites] or ["    0u,"]
    out += ["};", "",
            "/* data imports: (NativeU slot, the address the generated code reads) pairs */",
            "static const uint32_t g_nwii_swhd_data[%d] = {" % max(2, 2 * len(data))]
    out += ["    0x%08Xu, 0x%08Xu, /* %s.%s */" % (r[0], r[1], r[2], r[3]) for r in data] or ["    0u, 0u,"]
    out += ["};", "",
            "struct NwiiSwhdModule {", "    const RecompEntry* funcs;", "    unsigned func_count;",
            "    const char* variant;", "    const char* rpx_sha256;", "    unsigned import_count;",
            "    const uint32_t* import_slots;", "    uint8_t** mem_base;",
            "    const uint32_t* data_imports;", "    unsigned data_count;",
            "    const uint32_t* sites;", "    unsigned site_count;", "};",
            "extern uint8_t* ppc_mem_base_var; /* swhd_rt.c */",
            "void nwii_swhd_register(const struct NwiiSwhdModule* module);", "",
            "static struct NwiiSwhdModule g_nwii_swhd_module;",
            "__attribute__((constructor)) static void nwii_swhd_module_init(void) {",
            "    g_nwii_swhd_module.funcs = g_recomp_funcs;",
            "    g_nwii_swhd_module.func_count = g_recomp_func_count;",
            "    g_nwii_swhd_module.variant = g_recomp_variant;",
            "    g_nwii_swhd_module.rpx_sha256 = g_guest_build_rpx_sha256;",
            "    g_nwii_swhd_module.import_count = %du;" % len(funcs),
            "    g_nwii_swhd_module.import_slots = g_nwii_swhd_slots;",
            "    g_nwii_swhd_module.mem_base = &ppc_mem_base_var;",
            "    g_nwii_swhd_module.data_imports = g_nwii_swhd_data;",
            "    g_nwii_swhd_module.data_count = %du;" % len(data),
            "    g_nwii_swhd_module.sites = g_nwii_swhd_sites;",
            "    g_nwii_swhd_module.site_count = %du;" % len(sites),
            "    nwii_swhd_register(&g_nwii_swhd_module);", "}", ""]
    return "\n".join(out)


def rewrite_data_addresses(text, rows):
    """swhd-base gives each data import its own page (0xC1000000 + 0x1000 * i) and the generated code reads that
    constant; NativeU binds a data import to its slot (the guest's own stores, e.g. a title's allocator hook, go
    there and the runtime reads them there). Returns (text with each page constant replaced by its slot, count)."""
    n = 0
    data = {addr: slot for slot, addr, _lib, _name, is_func, _fn in rows if not is_func and slot != addr}
    def target(a):
        """slot of a data page address, or of an address inside the page (asa-mac-swhdcpu: &_iob[1] = page + 0x10)"""
        if a in data:
            return data[a]
        base = a & ~0xFFF
        return data[base] + (a - base) if base in data else None

    # not a high half (`rN = 0u + 0xC1000000u;` is page 0's address and the base of the others: split pass)
    pat = re.compile(r"(?<!= 0u \+ )(?<! = r\d \+ )(?<! = r\d\d \+ )\b0x([0-9A-F]{8})u\b")
    count = [0]

    def full(m):
        t = target(int(m.group(1), 16))
        if t is None:
            return m.group(0)
        count[0] += 1
        return "0x%08Xu" % t
    text = pat.sub(full, text)
    n += count[0]
    # Split form (lis + d(rN)): `rN = 0u + 0xHHHH0000u;` then `rN + 0x0000LLLLu` until rN is assigned again. The
    # displacement becomes slot - high half (uint32 arithmetic wraps).
    # lis/addis pairs with a negative displacement (lo >= 0x8000) carry the high half rounded up
    highs = sorted({a & 0xFFFF0000 for a in data} | {(a + 0x8000) & 0xFFFF0000 for a in data})
    for hi in highs:
        edits = {}  # start -> (end, replacement): the sites are independent (two registers can be live at once)
        # lis rN, hi (`0u + hi`) or addis rN, rM, hi (an indexed address: &_iob[i])
        for m in re.finditer(r"\b(r\d+) = (?:0u|r\d+) \+ 0x%08Xu;" % hi, text):
            reg = m.group(1)
            nxt = re.compile(r"\b%s = (?!=)" % reg).search(text, m.end())
            # the reassignment's own right-hand side still reads the old value (`r12 = ld32(r12 + 0x1000u);`)
            end = (text.find(";", nxt.end()) + 1 or len(text)) if nxt else len(text)
            for mm in re.compile(r"\b%s \+ 0x([0-9A-F]{8})u" % reg).finditer(text, m.end(), end):
                slot = target((hi + int(mm.group(1), 16)) & 0xFFFFFFFF)
                if slot is not None:
                    edits[mm.start()] = (mm.end(), "%s + 0x%08Xu" % (reg, (slot - hi) & 0xFFFFFFFF))
        out, pos = [], 0
        for start in sorted(edits):
            e, rep = edits[start]
            out += [text[pos:start], rep]
            pos = e
            n += 1
        out.append(text[pos:])
        text = "".join(out)
    return text, n


FUNC_HEAD = re.compile(r"^\S[^\n]*\(Cpu\* __restrict c\) \{$")
GPR_DECL = re.compile(r"^    uint32_t (r\d+ = c->r\[\d+\](?:, r\d+ = c->r\[\d+\])*);$")


def rewrite_loop_writebacks(text):
    """(asa-mac-swhdcpu, review MUST 2) Each `PPC_LOOP();` of a function whose integer registers live in C locals
    (`    uint32_t r3 = c->r[3], r31 = c->r[31];` at its top level) becomes `PPC_LOOP_WB(c->r[3] = r3; ...);`: the
    back-edge yield writes the live values back first (swhd/ppc.h), so a thread parked there shows them (GC roots).
    Returns (text, number of back-edges rewritten)."""
    out, n, regs = [], 0, []
    for line in text.split("\n"):
        if FUNC_HEAD.match(line) or line.startswith("}"):
            regs = []
        else:
            m = GPR_DECL.match(line)
            if m:
                regs += [p.split(" = ")[0] for p in m.group(1).split(", ")]
            elif line.startswith("    uint32_t r") and " = c->r[" in line:
                # a declaration form this rewrite does not know: loud, not a silent return of the GC-root hole
                raise SystemExit("swhd_glue: unknown register local declaration: %r" % line[:120])
        if regs and "PPC_LOOP();" in line:
            wb = "PPC_LOOP_WB(%s);" % " ".join("c->r[%s] = %s;" % (r[1:], r) for r in regs)
            n += line.count("PPC_LOOP();")
            line = line.replace("PPC_LOOP();", wb)
        out.append(line)
    return "\n".join(out), n


def rewrite_dir(gen, rows, out_dir):
    """Rewritten copies of the code files that use a data page constant or a loop back-edge with register locals;
    prints `original<TAB>copy` per file."""
    os.makedirs(out_dir, exist_ok=True)
    total = loops = 0
    for name in sorted(os.listdir(gen)):
        if not (name.startswith("code_") and name.endswith(".c")):
            continue
        with open(os.path.join(gen, name)) as f:
            text = f.read()
        new, n = rewrite_data_addresses(text, rows)
        new, nl = rewrite_loop_writebacks(new)
        loops += nl
        if n == 0 and nl == 0:
            continue
        total += n
        dst = os.path.join(out_dir, name)
        old = None
        if os.path.exists(dst):
            with open(dst) as f:
                old = f.read()
        if old != new:
            with open(dst, "w") as f:
                f.write(new)
        print("%s\t%s" % (os.path.join(gen, name), dst))
    sys.stderr.write("swhd_glue: %d data page constants rewritten to slots, %d loop back-edges write locals back\n"
                     % (total, loops))


def main(argv):
    if len(argv) == 4 and argv[1] == "--rewrite":
        gen, out_dir = argv[2], argv[3]
        with open(gen + "/table.c") as f:
            rewrite_dir(gen, parse_imports(f.read()), out_dir)
        return 0
    if len(argv) == 3 and argv[1] == "--sites":
        with open(argv[2]) as f:
            for addr, name in config_sites(f.read()):
                print("@%08X  # %s (NativeU site, honoured by runtime/swhd_cpu.h nwii_swhd_site)" % (addr, name))
        return 0
    if len(argv) != 3:
        raise SystemExit(__doc__.strip().splitlines()[2])
    gen, out_c = argv[1], argv[2]
    with open(gen + "/table.c") as f:
        rows = parse_imports(f.read())
    hooks = []
    if os.path.exists(gen + "/funcs.h"):
        with open(gen + "/funcs.h") as f:
            hooks = parse_hooks(f.read())
    if hooks:
        sys.stderr.write("swhd_glue: %d runtime hooks run the game's own code (no Switch-side body): %s\n"
                         % (len(hooks), " ".join("%08X" % a for a in hooks)))
    sites = []
    if os.path.exists(gen + "/funcs.h"):
        with open(gen + "/funcs.h") as f:
            sites = parse_sites(f.read())
    text = glue(rows, hooks, sites)
    sys.stderr.write("swhd_glue: %d import glue functions, %d sites\n" % (sum(1 for r in rows if r[4]), len(sites)))
    try:
        with open(out_c) as f:
            if f.read() == text:
                return 0
    except FileNotFoundError:
        pass
    with open(out_c, "w") as f:
        f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
