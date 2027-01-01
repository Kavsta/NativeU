#!/usr/bin/env python3
"""Tests of tools/swhd_glue.py on a synthetic table.c (macyoshi-swhdcpu 2026-12-31)."""
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import swhd_glue  # noqa: E402

TABLE = '''#include "recomp_table.h"
const RecompEntry g_recomp_funcs[] = {
    {0x02000000u, f_02000000},
};
const unsigned g_recomp_func_count = 1;
const RecompImport g_recomp_imports[] = {
    {0xC0000010u, 0xC1000000u, "coreinit", "OSGetTime", 1, imp_coreinit_OSGetTime},
    {0xC0000018u, 0xC1001000u, "coreinit", "MEMAllocFromDefaultHeap", 0, 0},
    {0xC0000020u, 0xC1002000u, "gx2", "GX2DrawEx", 1, imp_gx2_GX2DrawEx},
};
const unsigned g_recomp_import_count = 3;
'''


def check(cond, what):
    if not cond:
        print("FAIL:", what)
        sys.exit(1)


def main():
    rows = swhd_glue.parse_imports(TABLE)
    check(len(rows) == 3, "three rows")
    check(rows[0] == (0xC0000010, 0xC1000000, "coreinit", "OSGetTime", True, "imp_coreinit_OSGetTime"), "row 0")
    check(rows[1][4] is False, "data import")
    text = swhd_glue.glue(rows)
    check("void imp_coreinit_OSGetTime(Cpu* c) { nwii_swhd_import(c, 0xC0000010u); }" in text, "glue OSGetTime")
    check("void imp_gx2_GX2DrawEx(Cpu* c) { nwii_swhd_import(c, 0xC0000020u); }" in text, "glue GX2DrawEx")
    check("void imp_coreinit_MEMAllocFromDefaultHeap" not in text, "no glue for a data import")
    check("0xC0000018u, 0xC1001000u, /* coreinit.MEMAllocFromDefaultHeap */" in text, "data import pair")
    check("data_count = 1u;" in text, "data import count")
    # the module struct matches runtime/swhd_cpu.h's NwiiSwhdModule field for field
    hdr = open(os.path.join(HERE, "..", "nWiiURuntime", "include", "runtime", "swhd_cpu.h")).read()
    fields = lambda t: re.findall(r"^\s+(?:const )?[\w*]+\s*\**\s*(\w+);", t[t.index("struct NwiiSwhdModule {"):].split("};")[0], re.M)
    check(fields(text) == fields(hdr) and len(fields(hdr)) == 11, "module struct fields %s vs %s" % (fields(text), fields(hdr)))
    check("import_count = 2u;" in text and "0xC0000020u," in text, "slot list")
    check("nwii_swhd_register(&g_nwii_swhd_module);" in text, "registration")
    check("g_nwii_swhd_module.mem_base = &ppc_mem_base_var;" in text, "memory base slot")
    # a count that does not match the rows is refused
    bad = TABLE.replace("g_recomp_import_count = 3", "g_recomp_import_count = 4")
    try:
        swhd_glue.parse_imports(bad)
        check(False, "count mismatch refused")
    except SystemExit:
        pass
    # two rows binding one function are refused
    dup = TABLE.replace("imp_gx2_GX2DrawEx}", "imp_coreinit_OSGetTime}")
    try:
        swhd_glue.glue(swhd_glue.parse_imports(dup))
        check(False, "duplicate binding refused")
    except SystemExit:
        pass
    # data page constants are rewritten to the slot, function imports and other constants are left alone
    src = "x = ld32(0xC1001000u); y = 0xC1001000uL; z = ld32(0xC1001004u); w = 0xC0000010u;"
    out, n = swhd_glue.rewrite_data_addresses(src, rows)
    check(n == 2 and out.startswith("x = ld32(0xC0000018u);") and "ld32(0xC000001Cu)" in out and "0xC0000010u" in out,
          "data page rewrite: %r" % out)
    # split form: lis + displacement, until the register is assigned again
    src = ("r12 = 0u + 0xC1000000u; r12 = ld32(r12 + 0x00001000u); r12 = c->r[12]; x = r12 + 0x00001000u;")
    out, n = swhd_glue.rewrite_data_addresses(src, rows)
    want = (0xC0000018 - 0xC1000000) & 0xFFFFFFFF
    check(n == 1 and out.startswith("r12 = 0u + 0xC1000000u;") and ("ld32(r12 + 0x%08Xu)" % want) in out and out.endswith("x = r12 + 0x00001000u;"),
          "split data page rewrite: %r" % out)
    # two sites live at once (a second high half inside the first one's range)
    src = "r9 = 0u + 0xC1000000u; r7 = 0u + 0xC1000000u; st32(r9 + 0x00001000u, r0); st32(r7 + 0x00001000u, r6);"
    out, n = swhd_glue.rewrite_data_addresses(src, rows)
    check(n == 2 and out.count("+ 0x%08Xu" % want) == 2, "overlapping sites: %r" % out)
    # runtime hooks declared in funcs.h run the game's code (f_X_orig); none declared = no hook lines
    funcs = "void f_02000000(Cpu* __restrict c);\nvoid f_02403E0C_orig(Cpu* __restrict c);\nvoid hook_02403E0C(Cpu* c);\n" \
            "void hook_02D48264(Cpu* c);\nvoid hook_02403E0C(Cpu* c);\n"
    hooks = swhd_glue.parse_hooks(funcs)
    check(hooks == [0x02403E0C, 0x02D48264], "hooks parsed: %r" % hooks)
    ht = swhd_glue.glue(rows, hooks)
    check("void hook_02403E0C(Cpu* c) { f_02403E0C_orig(c); }" in ht and
          "void hook_02D48264(Cpu* c) { f_02D48264_orig(c); }" in ht and ht.count("void hook_") == 2, "hook glue")
    check("hook_" not in text, "no hooks, no hook lines")
    with tempfile.TemporaryDirectory() as d:
        with open(os.path.join(d, "table.c"), "w") as f:
            f.write(TABLE)
        with open(os.path.join(d, "funcs.h"), "w") as f:
            f.write(funcs)
        out = os.path.join(d, "glue.c")
        subprocess.run([sys.executable, os.path.join(HERE, "swhd_glue.py"), d, out], check=True)
        with open(out) as f:
            check(f.read() == ht, "CLI reads funcs.h hooks")
    # negative displacement: high half rounded up (0xC1010000 - 0x8000 = page 8)
    rows8 = rows + [(0xC0000040, 0xC1008000, "coreinit", "_iob", 0, None)]
    out, n = swhd_glue.rewrite_data_addresses("r3 = 0u + 0xC1010000u; r3 = r3 + 0xFFFF8000u;", rows8)
    check(n == 1 and out.endswith("r3 = r3 + 0x%08Xu;" % ((0xC0000040 - 0xC1010000) & 0xFFFFFFFF)), "negative displacement: %r" % out)
    out, n = swhd_glue.rewrite_data_addresses("r3 = r11 + 0xC1010000u; r3 = r3 + 0xFFFF8000u;", rows8)
    check(n == 1 and out.startswith("r3 = r11 + 0xC1010000u;"), "addis form: %r" % out)
    # asa-mac-swhdcpu: an address inside a data page (&_iob[1], &_iob[2]) maps to the slot + the same offset, in the
    # split form (incl. the carrying addic form) and as a full constant; an address outside every page is left alone
    out, n = swhd_glue.rewrite_data_addresses(
        "r3 = 0u + 0xC1010000u; r3 = r3 + 0xFFFF8020u; r0 = 0u + 0xC1010000u; "
        "{ uint64_t t = (uint64_t)r0 + 0xFFFF8010u; r0 = (uint32_t)t; } x = 0xC1008030u; y = 0xC1009000u;", rows8)
    hi8 = 0xC1010000
    check(n == 3 and ("r3 = r3 + 0x%08Xu;" % ((0xC0000040 + 0x20 - hi8) & 0xFFFFFFFF)) in out
          and ("(uint64_t)r0 + 0x%08Xu;" % ((0xC0000040 + 0x10 - hi8) & 0xFFFFFFFF)) in out
          and "x = 0xC0000070u;" in out and "y = 0xC1009000u;" in out, "in-page offsets: %r" % out)
    # sites: funcs.h declarations -> glue calling nwii_swhd_site; none -> no site code
    check(swhd_glue.parse_sites("void f_02000000(Cpu* __restrict c);\nvoid site_02B38D7C(Cpu* c);\nvoid site_0200ABC0(Cpu* c);\n")
          == [0x0200ABC0, 0x02B38D7C], "sites parsed from funcs.h")
    st = swhd_glue.glue(rows, sites=[0x02B38D7C])
    check("void site_02B38D7C(Cpu* c) { nwii_swhd_site(c, 0x02B38D7Cu); }" in st, "site glue")
    check("site_count = 1u;" in st and "    0x02B38D7Cu," in st and "sites = g_nwii_swhd_sites;" in st, "site list in the module")
    check("site_count = 0u;" in text, "no sites: empty site list")
    check(swhd_glue.config_sites("NWIIU_CODE_PATCH_Q = '02000010:41820010>60000000'\n") == [(0x02000010, "q")],
          "single-quoted row")
    check("nwii_swhd_site(" not in text, "no sites: no site glue")
    # forced_cr (mirror of the runtime's): blt -> b same target = cr0.lt 1; bge (bc 4,0) -> b = lt 0; -> nop
    fc = swhd_glue.forced_cr
    check(fc(0x02B38D7C, 0x41800020, 0x48000020) == (0, 1), "blt -> b: lt=1")
    check(fc(0x1000, 0x40800020, 0x48000020) == (0, 0), "bge -> b: lt=0")
    check(fc(0x1000, 0x41820010, 0x60000000) == (2, 0), "beq -> nop: eq=0")
    check(fc(0x1000, 0x4082FFD0, 0x4BFFFFD0) == (2, 0), "bne back -> b back: eq=0")
    check(fc(0x1000, 0x41800020, 0x48000024) is None, "other target refused")
    check(fc(0x1000, 0x42000020, 0x48000020) is None, "bdnz refused (CTR)")
    check(fc(0x1000, 0x41000020, 0x48000020) is None, "bdnzt refused (CTR and a CR bit)")
    check(fc(0x1000, 0x41880020, 0x48000020) is None and fc(0x1000, 0x41930020, 0x48000020) is None,
          "cr2 / cr4 bits refused (nonvolatile)")
    check(fc(0x1000, 0x41940020, 0x48000020) == (20, 1), "cr5 bit accepted")
    check(fc(0x1000, 0x41800021, 0x48000021) is None, "bcl refused (link)")
    check(fc(0x1000, 0x41800020, 0x38600000) is None, "new word not b / nop refused")
    check(fc(0x1000, 0x48000020, 0x60000000) is None, "old word not bc refused")
    toml = ('[hle_hooks]\n"02C30E94" = "TaskWait(rewrite=taskmgr_wait,idle=[102FE850],key=102FE81C)"\n'
            '"02C30F00" = "TaskSignal(key=102FE81C)"\n"02BBFD30" = "ExpHeapFitLoop(node=r27)"\n'
            '[env_profile.yoshi]\nNWIIU_CODE_PATCH_MAP60 = "02B38D7C:41800020>48000020"\n'
            'NWIIU_CODE_PATCH_X = "02000000:38600000>38600001; 02000010:41820010>60000000"\n')
    check(swhd_glue.config_sites(toml) == [(0x02000010, "x"), (0x02B38D7C, "map60"), (0x02C30E94, "taskwait"),
                                           (0x02C30F00, "tasksignal")], "config sites: %r" % swhd_glue.config_sites(toml))
    # review MUST 2: a back-edge of a function with register locals writes them back before its yield; a function
    # without locals keeps PPC_LOOP(); the locals of one function do not leak into the next
    code = ("void f_02000000(Cpu* __restrict c) {\n    PPC_ENTER(0x02000000u);\n"
            "    uint32_t r1 = c->r[1], r31 = c->r[31];\n"
            "L_02000004: ;\n    r31 = r31 + 1u;\n    if (r31) { PPC_LOOP(); goto L_02000004; }\n"
            "    { if (c->cr[0]) { PPC_LOOP(); goto L_02000004; } }\n}\n"
            "void f_02000100(Cpu* __restrict c) {\n    PPC_ENTER(0x02000100u);\n"
            "L_02000104: ;\n    c->r[3] = c->r[3] + 1u;\n    if (c->r[3]) { PPC_LOOP(); goto L_02000104; }\n}\n")
    out, n = swhd_glue.rewrite_loop_writebacks(code)
    wb = "PPC_LOOP_WB(c->r[1] = r1; c->r[31] = r31;); goto L_02000004;"
    check(n == 2 and out.count(wb) == 2, "loop write-backs: %d %r" % (n, out))
    check(out.split("void f_02000100")[1].count("PPC_LOOP();") == 1 and "r31" not in out.split("void f_02000100")[1],
          "no locals: PPC_LOOP() kept")
    check(swhd_glue.rewrite_loop_writebacks("void f_0(Cpu* __restrict c) {\n    uint32_t r3 = c->r[3];\n}\n"
                                            "void f_1(Cpu* c) { PPC_LOOP(); }\n")[1] == 0,
          "a function's locals end at its closing brace")
    refused = False
    try:
        swhd_glue.rewrite_loop_writebacks("    uint32_t r3 = c->r[3],\n        r4 = c->r[4];\n")
    except SystemExit:
        refused = True
    check(refused, "unknown declaration form refused")
    two = swhd_glue.rewrite_loop_writebacks("void f_0(Cpu* __restrict c) {\n    uint32_t r3 = c->r[3];\n"
                                            "    if (a) { PPC_LOOP(); goto L_1; } else { PPC_LOOP(); goto L_2; }\n}\n")
    check(two[1] == 2 and two[0].count("PPC_LOOP_WB(c->r[3] = r3;);") == 2, "two back-edges on one line")
    # the --rewrite CLI writes a copy of a code file that only needs loop write-backs
    with tempfile.TemporaryDirectory() as d:
        with open(os.path.join(d, "table.c"), "w") as f:
            f.write(TABLE)
        with open(os.path.join(d, "code_000.c"), "w") as f:
            f.write(code)
        r = subprocess.run([sys.executable, os.path.join(HERE, "swhd_glue.py"), "--rewrite", d, os.path.join(d, "rw")],
                           check=True, capture_output=True, text=True)
        rw = os.path.join(d, "rw", "code_000.c")
        check(os.path.exists(rw) and rw in r.stdout, "--rewrite copies a loop-only file: %r" % r.stdout)
        with open(rw) as f:
            check(f.read().count("PPC_LOOP_WB(") == 2, "--rewrite copy has the write-backs")
    # both glue features at once (hooks + sites)
    both = swhd_glue.glue(rows, [0x02000010], [0x02B38D7C])
    check("void hook_02000010(Cpu* c) { f_02000010_orig(c); }" in both and "site_02B38D7C" in both, "hooks + sites")
    check(swhd_glue.rewrite_loop_writebacks("        uint32_t r3 = c->r[3];\n    PPC_LOOP();\n")[1] == 0,
          "nested declarations (inlined leaves) are not the function's locals")
    # the CLI writes the file and leaves an identical one untouched
    with tempfile.TemporaryDirectory() as d:
        with open(os.path.join(d, "table.c"), "w") as f:
            f.write(TABLE)
        cfg = os.path.join(d, "t.toml")
        with open(cfg, "w") as f:
            f.write(toml)
        r = subprocess.run([sys.executable, os.path.join(HERE, "swhd_glue.py"), "--sites", cfg], check=True,
                           capture_output=True, text=True)
        check(r.stdout.splitlines()[0].startswith("@02000010") and r.stdout.splitlines()[1].startswith("@02B38D7C")
              and r.stdout.splitlines()[2].startswith("@02C30E94") and len(r.stdout.splitlines()) == 4,
              "--sites CLI: %r" % r.stdout)
        out = os.path.join(d, "glue.c")
        subprocess.run([sys.executable, os.path.join(HERE, "swhd_glue.py"), d, out], check=True)
        with open(out) as f:
            check(f.read() == text, "CLI output")
        t0 = os.stat(out).st_mtime_ns
        os.utime(out, ns=(t0 - 10**9, t0 - 10**9))
        subprocess.run([sys.executable, os.path.join(HERE, "swhd_glue.py"), d, out], check=True)
        check(os.stat(out).st_mtime_ns == t0 - 10**9, "unchanged output not rewritten")
    print("swhd_glue_test: ok")


if __name__ == "__main__":
    main()
