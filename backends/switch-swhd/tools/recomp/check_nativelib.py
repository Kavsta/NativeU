#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""(native1) Runs the native rows of nativelib.py against the translation of the game's code, on this machine.

  check_nativelib.py GEN_DIR [--title yoshi | --at row=ADDR ...] [--rounds N] [--mutants] [--scan]

GEN_DIR: generated code made WITHOUT the library (WWHD_RECOMP_NATIVELIB=0, or a tree from before it): it must hold the
game's own bodies. The functions come from titles/<title>/native.txt (or --at); each must have its row's shape in
GEN_DIR (callees too), else the check stops. Both versions get the same registers and guest memory:

- the dictionary rows (g3d_resdic_*): well-formed Patricia dictionaries built here from random keys (lookups of keys,
  near misses, prefixes, the empty name, random names), and malformed ones (random refs, child indices, name and data
  offsets of 0, wrong length words), dic = 0, names in and out of the dictionary;

Compared per call: r3, r4; r1 and r13-r31 unchanged as in the game; r0, r2, r5-r12 either untouched by the host body or
equal to the game's; the guest memory outside the stack (the dictionary area, the names). Then the run-time word's way
back: with the row's state set off, the body must call the game's copy (same results by construction, checked anyway).

--mutants: small changes to each body (a swapped child, an off-by-one length test, a wrong shift, ...) must each be
caught; prints "mutants: K of K caught". --scan: list every function in GEN_DIR with a row's shape (no run): which
rows a title has (the callee check uses GEN_DIR's text as the game's words).

Nothing is stored but the compiled test, in a temporary folder.
"""
import argparse
import glob
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import nativelib  # noqa: E402

_FN = re.compile(r"^void (f_[0-9A-F]{8})\(Cpu\* __restrict c\) \{\n.*?^\}", re.S | re.M)
_WORDS = re.compile(r"/\* ([0-9A-F]{8}): ([0-9A-F]{8}) \*/$", re.M)

MAIN = r"""
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#define STACK 0x0F000000u
#define DATA 0x20000000u
#define DSIZE 0x4000u  /* NAME texts may run to DATA + 0x3000 + 650 */
#define NAME (DATA + 0x3000u)
#define DIC (DATA + 0x1000u)
volatile unsigned char yexp_nl_state[64];
volatile unsigned char yexp_nl_count;
int yexp_nl_on(int row) { return yexp_nl_state[row] == 1; }
void yexp_nl_hit(int row) { (void)row; }
static uint64_t s_ = 88172645463325252ull;
static uint64_t rnd(void) { s_ ^= s_ << 13; s_ ^= s_ >> 7; s_ ^= s_ << 17; return s_; }
static void sw32(uint32_t a, uint32_t v) { st32(a, v); }
static void sw16(uint32_t a, uint32_t v) { st16(a, (uint16_t)v); }
/* keys: short strings over a small alphabet, so lookups often share prefixes and bits */
static int key(char* k) {
    static const char al[] = "abAB_0\x7f\x80\xff";
    int n = rnd() % 4 == 0 ? (int)(rnd() % 13) : (int)(rnd() % 7);
    for (int i = 0; i < n; i++) k[i] = al[rnd() % 9];
    k[n] = 0;
    return n;
}
static uint32_t bitof(const char* s, uint32_t len, uint32_t i) {
    return (i >> 3) < len ? ((uint8_t)s[i >> 3] >> (i & 7)) & 1 : 0;
}
static char keys[16][16];
static uint32_t klen[16], nk;
static uint32_t ref_[17], left_[17], right_[17];
static int name_of[17];
/* insert keys[k] as node idx into the Patricia tree (root 0, ref 0xFFFFFFFF), the reader's rule: down while ref falls */
static uint32_t walk(const char* s, uint32_t len) {
    uint32_t parent = 0, cur = left_[0];
    while (ref_[parent] > ref_[cur]) { parent = cur; cur = bitof(s, len, ref_[cur]) ? right_[cur] : left_[cur]; }
    return cur;
}
static int insert(uint32_t idx, int k) {
    const char* s = keys[k]; uint32_t len = klen[k];
    uint32_t x = walk(s, len);
    int xn = name_of[x];
    const char* xs = xn >= 0 ? keys[xn] : ""; uint32_t xl = xn >= 0 ? klen[xn] : 0;
    if (xn >= 0 && xl == len && !memcmp(xs, s, len)) return 0;
    uint32_t top = (len > xl ? len : xl) * 8, b = 0xFFFFFFFFu;
    for (uint32_t i = top; i-- > 0;) if (bitof(s, len, i) != bitof(xs, xl, i)) { b = i; break; }
    if (b == 0xFFFFFFFFu) return 0;
    uint32_t parent = 0, cur = left_[0], from_right = 0;
    while (ref_[parent] > ref_[cur] && ref_[cur] > b) {
        parent = cur; from_right = bitof(s, len, ref_[cur]); cur = from_right ? right_[cur] : left_[cur];
    }
    ref_[idx] = b; name_of[idx] = k;
    if (bitof(s, len, b)) { right_[idx] = idx; left_[idx] = cur; } else { left_[idx] = idx; right_[idx] = cur; }
    if (parent == 0) left_[0] = idx; else if (from_right) right_[parent] = idx; else left_[parent] = idx;
    return 1;
}
/* writes a dictionary at DATA; strings and data blobs after the nodes */
static uint32_t make_dic(int bad, char* q, uint32_t* qlen) {
    memset(ppc_ptr(DATA), 0, DSIZE);
    nk = rnd() % 13;
    for (uint32_t i = 0; i < nk; i++) klen[i] = key(keys[i]);
    uint32_t n = 0;
    ref_[0] = 0xFFFFFFFFu; left_[0] = 0; right_[0] = 0; name_of[0] = -1;
    if (!bad) {
        for (uint32_t k = 0; k < nk && n < 16; k++) if (insert(n + 1, k)) n++;
    } else {
        n = rnd() % 7;
        for (uint32_t i = 0; i <= n; i++) {
            ref_[i] = rnd() % 4 == 0 ? (uint32_t)rnd() : (uint32_t)(rnd() % 48);
            left_[i] = rnd() % (n + 1); right_[i] = rnd() % (n + 1);
            name_of[i] = nk ? (int)(rnd() % (nk + 1)) - 1 : -1;
        }
        if (rnd() & 1) ref_[0] = 0xFFFFFFFFu;
    }
    sw32(DIC, 0x44494300u); sw32(DIC + 4, n);
    uint32_t after = DIC + 8 + 16 * 17, before = DATA + 0x40;  /* strings and data after the nodes, or before the dic */
    for (uint32_t i = 0; i <= n; i++) {
        uint32_t node = DIC + 8 + 16 * i;
        int back = rnd() % 4 == 0;
        uint32_t pool = back ? before : after;
        sw32(node, ref_[i]); sw16(node + 4, left_[i]); sw16(node + 6, right_[i]);
        if (name_of[i] >= 0) {
            int k = name_of[i];
            uint32_t lw = klen[k];
            if (bad && rnd() % 5 == 0) lw += (uint32_t)(rnd() % 3) - 1;
            pool = (pool + 3) & ~3u;
            sw32(pool, lw); memcpy(ppc_ptr(pool + 4), keys[k], klen[k] + 1);
            sw32(node + 8, pool + 4 - (node + 8));
            pool += 4 + klen[k] + 1;
            if (back) before = pool; else after = pool;
        } else if (bad && rnd() % 3 == 0) {
            pool = (pool + 3) & ~3u; sw32(pool, 0); st8(pool + 4, 0); sw32(node + 8, pool + 4 - (node + 8)); pool += 8;
            if (back) before = pool; else after = pool;
        }
        if (rnd() % 4) {
            pool = (pool + 3) & ~3u; sw32(node + 12, pool - (node + 12)); sw32(pool, (uint32_t)rnd()); pool += 4;
            if (back) before = pool; else after = pool;
        }
    }
    /* the query: a key of the dictionary, a changed one, a prefix, or a new one */
    uint32_t m = rnd() % 4, ql;
    if (nk && m < 2) {
        int k = rnd() % nk; memcpy(q, keys[k], klen[k] + 1); ql = klen[k];
        if (m == 1 && ql) { uint32_t i = rnd() % ql; q[i] ^= (char)(1u << (rnd() % 8)); if (!q[i]) q[i] = 'z'; }
    } else if (nk && m == 2) {
        int k = rnd() % nk; ql = klen[k] ? (uint32_t)(rnd() % klen[k]) : 0; memcpy(q, keys[k], ql); q[ql] = 0;
    } else ql = key(q);
    *qlen = ql;
    return rnd() % 16 == 0 ? 0 : DIC;
}
/* kind 3: a string object at DATA (small buffer or heap text at DATA + 0x800), the other text at NAME */
static void prep_string(Cpu* c) {
    memset(ppc_ptr(DATA), 0, DSIZE);
    static const char al[] = "aab\x80\xff";
    uint32_t size = rnd() % 4 == 0 ? (uint32_t)(rnd() % 600) : (uint32_t)(rnd() % 20);
    uint32_t cap = size < 16 && rnd() % 3 ? 15 : size <= 16 && rnd() % 2 ? 16 : size + (uint32_t)(rnd() % 8) + 16;
    uint32_t text = cap < 16 ? DATA + 4 : DATA + 0x800;
    char buf[700];
    for (uint32_t i = 0; i < size; i++) buf[i] = al[rnd() % 5];
    memcpy(ppc_ptr(text), buf, size);
    sw32(DATA + 0x14, cap < 16 ? (uint32_t)rnd() : text); sw32(DATA + 0x18, size); sw32(DATA + 0x1C, cap);
    uint32_t pos = size ? (uint32_t)(rnd() % (size + 1)) : 0;
    uint32_t n2 = rnd() % 4 == 0 ? (uint32_t)(rnd() % 650) : (uint32_t)(rnd() % 24);
    char o[700];
    for (uint32_t i = 0; i < n2; i++) o[i] = i + pos < size && rnd() % 12 ? buf[i + pos] : al[rnd() % 5];
    memcpy(ppc_ptr(NAME), o, n2);
    c->r[3] = DATA; c->r[4] = pos; c->r[6] = NAME; c->r[7] = n2;
    uint32_t m = rnd() % 4;
    c->r[5] = m == 0 ? 0xFFFFFFFFu : m == 1 ? size - pos : (uint32_t)(rnd() % (size + 3));
}
static void prep(Cpu* c, int kind, uint64_t round) {
    for (int i = 0; i < 32; i++) c->r[i] = (uint32_t)rnd();
    c->r[1] = STACK; c->preempt = 0;
    if (kind == 3) { prep_string(c); return; }
    char q[24]; uint32_t ql;
    uint32_t dic = make_dic(round % 3 == 2, q, &ql);
    uint32_t name = NAME + (uint32_t)(rnd() % 4);  /* any alignment */
    memcpy(ppc_ptr(name), q, ql + 1);
    c->r[3] = dic; c->r[4] = name;
    /* Find takes the length as given: often not the string's own (bits past it read the text) */
    if (kind == 0) { c->r[5] = rnd() % 2 ? ql : (uint32_t)(rnd() % 14); if (!dic) c->r[3] = DIC; }
}
int main(int argc, char** argv) {
    const uint64_t rounds = strtoull(argv[1], 0, 0);
    if (mmap(PPC_MEM_BASE, 0x40000000ull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == MAP_FAILED) return 2;
    int bad = 0;
    static uint8_t after[DSIZE];
    for (unsigned k = 0; k < sizeof T / sizeof T[0]; k++) {
        for (int pass = 0; pass < 2; pass++) {
            uint64_t differ = 0, found = 0;
            const uint64_t n = pass ? rounds / 10 + 1 : rounds;
            for (int i = 0; i < 64; i++) yexp_nl_state[i] = pass ? 2 : 1;
            for (uint64_t i = 0; i < n; i++) {
                Cpu a, b; memset(&a, 0, sizeof a);
                prep(&a, T[k].kind, i); b = a; const Cpu in = a;
                T[k].game(&a);
                memcpy(after, ppc_ptr(DATA), DSIZE);
                T[k].host(&b);
                int ok = a.r[3] == b.r[3] && a.r[4] == b.r[4] && !memcmp(after, ppc_ptr(DATA), DSIZE);
                for (int r = 0; r < 32; r++) if (r != 3 && r != 4) {
                    if (r == 1 || r >= 13) ok &= a.r[r] == b.r[r]; else ok &= b.r[r] == in.r[r] || a.r[r] == b.r[r];
                }
                found += a.r[3] != 0 && a.r[3] != 0xFFFFFFFFu;
                if (!ok && differ++ < 3)
                    printf("  %08X in r3 %08X r4 %08X r5 %08X game %08X %08X host %08X %08X\n", T[k].addr, in.r[3], in.r[4], in.r[5], a.r[3], a.r[4], b.r[3], b.r[4]);
            }
            printf("%s %08X %s: %llu rounds, %llu found, %llu differ\n", T[k].row, T[k].addr, pass ? "word off" : "native",
                   (unsigned long long)n, (unsigned long long)found, (unsigned long long)differ);
            bad |= differ != 0;
        }
    }
    return bad;
}
"""

# (row, old text, new text): each must make the check fail. Left out as equivalent (review 12-29): "!a" -> "!b" after
# a == b; "byte < len" -> "<=" (differs only when the node's length word disagrees with its own string AND the query
# continues past len with that bit set: the final compare rejects every other case)
MUTANTS = [
    ("g3d_resdic_find", "bit ? 6u : 4u", "bit ? 4u : 6u"),
    ("g3d_resdic_find", "(nref & 7u)", "(nref & 3u)"),
    ("g3d_resdic_find", "while (ref > nref)", "while (ref >= nref)"),
    ("g3d_resdic_find", "if (ld32(s - 4u) != len) return 0;", ""),
    ("g3d_resdic_find", "if (!a) return node;", "if (!a || i == 2) return node;"),
    ("g3d_resdic_find", "if (!off) return 0;", ""),
    ("g3d_resdic_find", "ld16(dic + 0xCu)", "ld16(dic + 0xEu)"),
    ("g3d_resdic_find", "c->r[4] = len;\n", ""),
    ("g3d_resdic_find_index", ">> 4)", ">> 3)"),
    ("g3d_resdic_find_index", "(dic + 0x18u)", "(dic + 0x8u)"),
    ("g3d_resdic_find_index", ": 0xFFFFFFFFu;\n", ": 0u;\n"),
    ("g3d_resdic_find_data", "data = d ? node + 0xCu + d : 0;", "data = node + 0xCu + d;"),
    ("g3d_resdic_find_data", "ld32(node + 0xCu)", "ld32(node + 0x8u)"),
    ("g3d_resdic_find_data", "if (!dic) { c->r[3] = 0; return; }", "if (!dic) { c->r[3] = 0; c->r[4] = 0; return; }"),
    ("cxx_string_compare_pos", "ld32(self + 0x1Cu) < 16u", "ld32(self + 0x1Cu) <= 16u"),
    ("cxx_string_compare_pos", "if (size - pos < n1) n1 = size - pos;", ""),
    ("cxx_string_compare_pos", "n1 < n2 ? 0xFFFFFFFFu : (n1 != n2)", "n1 < n2 ? 0xFFFFFFFFu : 0"),
    ("cxx_string_compare_pos", "n1 < n2 ? n1 : n2", "n1 < n2 ? n2 : n1"),
    ("cxx_string_compare_pos", "(uint32_t)ld8(a + i) - (uint32_t)ld8(b + i)", "(uint32_t)ld8(b + i) - (uint32_t)ld8(a + i)"),
    ("cxx_string_compare_pos", "for (; i < n; i++)", "for (; i + 1 < n; i++)"),
    ("cxx_string_compare_pos", "+ pos;\n", ";\n"),
]
KIND = {"g3d_resdic_find": 0, "g3d_resdic_find_index": 1, "g3d_resdic_find_data": 2, "cxx_string_compare_pos": 3}


def load_gen(gen):
    texts = {}
    for p in sorted(glob.glob(os.path.join(gen, "code_*.c"))):
        with open(p) as f:
            for m in _FN.finditer(f.read()):
                texts[m.group(1)] = m.group(0)
    return texts


def words_of(t):
    return [int(w, 16) for _, w in _WORDS.findall(t)]


def gen_reader(texts):
    by_addr = {int(n[2:], 16): t for n, t in texts.items()}

    def words_at(addr, n):
        t = by_addr.get(addr)
        if t is None:
            return None
        w = words_of(t)
        return w[:n] if len(w) >= n else None
    return words_at


def scan(texts):
    words_at = gen_reader(texts)
    hits = []
    for name, t in texts.items():
        w = words_of(t)
        for r in nativelib.ROWS:
            if len(w) == r.words and nativelib.shape(w) == (r.words, r.crc) and nativelib.matches(r, words_at, int(name[2:], 16)):
                hits.append((name, r.name))
    return hits


def build_and_run(texts, rows, rounds, mutate=None, timeout=900):
    """rows: [(row name, f_X)]. Returns the test's exit code and output."""
    src = {}
    stubs = set()
    for row, n in rows:  # callees on paths the body leaves to the game's code: stubs that abort (prep never goes there)
        w = words_of(texts[n])
        for i in nativelib.BY_NAME[row].cold:
            stubs.add("f_%08X" % nativelib.branch_target(int(n[2:], 16) + 4 * i, w[i]))
    todo = [n for _, n in rows]
    while todo:
        n = todo.pop()
        if n in src or n in stubs:
            continue
        if n not in texts:
            sys.exit("%s is not in GEN_DIR" % n)
        src[n] = texts[n]
        todo += re.findall(r"\b(f_[0-9A-F]{8})\(c\)", src[n])
    out = ['#include "ppc.h"\n#include <string.h>\n#include <stdlib.h>\nint g_ppc_trace; void ppc_trace_enter(uint32_t a) {} void ppc_preempt(Cpu* c) {}\n'
           'void ppc_keep_failed(Cpu* c, int n, uint32_t fn) { (void)c; (void)n; (void)fn; }\n'
           'extern volatile unsigned char yexp_nl_state[64]; extern volatile unsigned char yexp_nl_count;\n'
           'int yexp_nl_on(int row); void yexp_nl_hit(int row);\n']
    out += ["void %s(Cpu* __restrict c);\n" % n for n in src]
    out += ["void %s(Cpu* __restrict c) { (void)c; abort(); }\n" % n for n in sorted(stubs)]
    out += [t + "\n" for t in src.values()]
    table = []
    saved = {r.name: (r.body, r.helper) for r in nativelib.ROWS}
    try:
        if mutate:
            row, old, new = mutate
            r = nativelib.BY_NAME[row]
            if old in r.body:
                r.body = r.body.replace(old, new, 1)
            elif old in r.helper:
                for x in nativelib.ROWS:
                    x.helper = x.helper.replace(old, new, 1)
            else:
                sys.exit("mutant text not found: %r" % (old,))
        for row, n in rows:
            r = nativelib.BY_NAME[row]
            h = "void %s(Cpu* __restrict c) {\n" % n
            body = nativelib.body_text(r, int(n[2:], 16), h, src[n])
            body = body.replace("void %s_game(" % n, "void g%s_game(" % n).replace(" %s_game(c)" % n, " g%s_game(c)" % n)
            body = body.replace(h, "void h%s(Cpu* __restrict c) {\n" % n, 1)
            out.append(body + "\n")
            table.append('{"%s", 0x%08Xu, %s, h%s, %d}' % (row, int(n[2:], 16), n, n, KIND[row]))
    finally:
        for r in nativelib.ROWS:
            r.body, r.helper = saved[r.name]
    out.append("static const struct { const char* row; uint32_t addr; void (*game)(Cpu* __restrict); "
               "void (*host)(Cpu* __restrict); int kind; } T[] = {%s};\n" % ", ".join(table))
    with tempfile.TemporaryDirectory() as d:
        c = os.path.join(d, "t.c")
        with open(c, "w") as f:
            f.write("".join(out) + MAIN)
        inc = os.path.join(HERE, "..", "..", "runtime", "include")
        subprocess.check_call([os.environ.get("CC", "cc"), "-O2", "-w", "-I", inc, "-o", d + "/t", c, "-lm"])
        try:
            p = subprocess.run([d + "/t", str(rounds)], capture_output=True, text=True, timeout=timeout)
        except subprocess.TimeoutExpired:
            return 124, "timed out after %d s (a body that does not end: counts as a difference)\n" % timeout
        return p.returncode, p.stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("gen")
    ap.add_argument("--title", default="yoshi")
    ap.add_argument("--at", action="append", default=[], help="row=ADDR (instead of titles/<title>/native.txt)")
    ap.add_argument("--rounds", type=int, default=1000000)
    ap.add_argument("--mutants", action="store_true")
    ap.add_argument("--scan", action="store_true")
    a = ap.parse_args()
    texts = load_gen(a.gen)
    if a.scan:
        for n, r in sorted(scan(texts)):
            print("%s %s" % (n[2:], r))
        return 0
    if a.at:
        want = [(x.split("=")[0], int(x.split("=")[1], 16)) for x in a.at]
    else:
        want = [(r, addr) for addr, r in nativelib.title_rows(os.path.join(HERE, "..", "..", "titles", a.title, "native.txt"))]
    words_at = gen_reader(texts)
    rows = []
    for row, addr in want:
        r = nativelib.BY_NAME[row]
        if not nativelib.matches(r, words_at, addr):
            sys.exit("%s at %08X: the code in GEN_DIR does not have the row's shape" % (row, addr))
        if r.body is not None:
            rows.append((row, "f_%08X" % addr))
    rc, out = build_and_run(texts, rows, a.rounds)
    print(out, end="")
    if rc:
        return rc
    if a.mutants:
        caught = 0
        for m in MUTANTS:
            if not any(r == m[0] for r, _ in rows):
                continue
            mrc, mout = build_and_run(texts, rows, max(a.rounds // 10, 20000), m, timeout=120)
            caught += mrc != 0
            print("mutant %-22s %-40r %s" % (m[0], m[1][:40], "caught" if mrc else "NOT CAUGHT"))
        n = sum(1 for m in MUTANTS if any(r == m[0] for r, _ in rows))
        print("mutants: %d of %d caught" % (caught, n))
        return 0 if caught == n else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
