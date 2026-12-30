# SPDX-License-Identifier: MPL-2.0
"""(native1) The native-function library: guest functions replaced by host C, found by their code's SHAPE, for any title.

nativefn.py replaces functions of one game build by address + CRC. This file holds rows that are not tied to one game:
SDK / middleware code (NintendoWare, Cafe OS libraries, ...) is linked byte for byte into many titles, at other addresses.
A row names the code by its shape:

- `words`: the number of instruction words of the function (its whole text, entry to the next entry);
- `crc`: CRC-32 of those words after normalise(): the displacement of a relative bl (opcode 18, AA=0, LK=1) is masked,
  so the same code at another address, calling the same helpers at other addresses, has the same shape. Everything else
  (registers, offsets, constants, branches inside the function, plain b) must be identical;
- `calls`: {word index of a bl: row name}: the callee of that bl must itself have the named row's shape (a dependency
  check: the helpers are verified too, not just their call sites).

The match is checked when the generated code is written (recomp.py -> nativefn.transform): a function whose words differ in
any way keeps its translation. Nothing changes in the callers.

A body writes only registers the game's code writes too (r3 / r4 here) and no guest memory (except the gf_heap_*
rows (heapidx): exactly the game's own stores, checked byte for byte by check_heapidx.py). The game's code also writes
volatile registers (r0, r5-r12, CR0/CR1, XER CA, CTR), the LR save word in the caller's frame and its own stack frame
below r1; the bodies leave those alone (callers cannot rely on them under the ABI). tools/recomp/check_nativelib.py runs
each body against the translation of the game's code on random inputs (r3, r4, r1, r13-r31, guest data memory).
A function with a hook or an instruction site (hooks*.txt, mods) is never replaced, nor is one whose callee row has one
(recomp.py native_words gives no words for those): the hook would be skipped by the inlined callee.

Gates:
- the generic set is on for a title when builds.TITLES[title]["nativelib"] is true (profile flag), or with
  WWHD_RECOMP_NATIVELIB=1; WWHD_RECOMP_NATIVELIB=0 turns it off for any title (generated code as before);
- WWHD_RECOMP_NATIVELIB_OFF=row,row leaves rows out at recompile time;
- at run time each row has a word: YEXP_NATIVE=0 turns every row off, YEXP_NATIVE_OFF=row,row single rows
  (the body then calls the game's own code, kept as f_X_game); YEXP_NATIVE_COUNT=1 counts calls per row, reported at
  the exit ("[native] rows: ..."). runtime/src/yexp/yexp_nativelib.cpp; the row ids below are its table's order.
- per-title rows: titles/<title>/native.txt (address + row name: where the title expects a row; a row the shape scan
  does not find there is reported, so a title profile notices when its code is not the expected one).

No game code is in this file: the shapes are hashes of instruction words, the bodies are written from the behaviour.
"""
import os
import re
import zlib

# --- rows ------------------------------------------------------------------------------------------------------------
# NintendoWare for Cafe (NW4F) g3d: ResDicPatricia, the resource dictionary of every bfres / g3d file (models, textures,
# animations, shader archives are looked up by name through it). Layout: dic + 0 magic, + 4 count, + 8 node 0 (root);
# 16-byte nodes: + 0 ref bit (u32), + 4 left index, + 6 right index (u16), + 8 name (self-relative offset to a string
# whose u32 length sits 4 bytes before it), + 0xC data (self-relative offset). The walk goes down while the child's ref
# bit is smaller than its parent's; bit `ref` of the name = (name[ref >> 3] >> (ref & 7)) & 1, 0 past its length.

_FIND_HELPER = r"""
#ifndef NL_G3D_RESDIC_FIND_
#define NL_G3D_RESDIC_FIND_
/* (native1) nativelib.py g3d_resdic_find: the node of `name` (len bytes) in the dictionary at dic, or 0 */
static inline __attribute__((always_inline)) uint32_t nl_g3d_resdic_find(uint32_t dic, uint32_t name, uint32_t len) {
    const uint32_t base = dic + 8u;
    uint32_t ref = ld32(base);
    uint32_t node = base + ((uint32_t)ld16(dic + 0xCu) << 4);
    uint32_t nref = ld32(node);
    while (ref > nref) {
        const uint32_t byte = nref >> 3;
        const uint32_t bit = byte < len ? ((uint32_t)ld8(name + byte) >> (nref & 7u)) & 1u : 0u;
        ref = nref;
        node = base + ((uint32_t)ld16(node + (bit ? 6u : 4u)) << 4);
        nref = ld32(node);
    }
    const uint32_t off = ld32(node + 8u);
    if (!off) return 0;
    const uint32_t s = node + 8u + off;
    if (ld32(s - 4u) != len) return 0;
    for (uint32_t i = 0;; i++) {
        const uint8_t a = ld8(s + i), b = ld8(name + i);
        if (a != b) return 0;
        if (!a) return node;
    }
}
/* the length of a NUL-terminated guest string (the callers' own loop) */
static inline __attribute__((always_inline)) uint32_t nl_strlen(uint32_t s) {
    uint32_t n = 0;
    while (ld8(s + n)) n++;
    return n;
}
#endif
"""


_CMP_HELPER = r"""
#ifndef NL_BYTES_DIFF_
#define NL_BYTES_DIFF_
/* (native1) the difference of the first unequal bytes of a[0..n) and b[0..n) (as unsigned bytes), 0 if equal. Reads only
   bytes the game's byte loop would read too, or later ones inside [0, n) (the caller's declared lengths), 8 at a time */
static inline __attribute__((always_inline)) uint32_t nl_bytes_diff(uint32_t a, uint32_t b, uint32_t n) {
    uint32_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t x, y;
        memcpy(&x, ppc_ptr(a + i), 8);
        memcpy(&y, ppc_ptr(b + i), 8);
        if (x != y) break;
    }
    for (; i < n; i++) {
        const uint32_t d = (uint32_t)ld8(a + i) - (uint32_t)ld8(b + i);
        if (d) return d;
    }
    return 0;
}
#endif
"""


class Row:
    def __init__(self, name, words, crc, body=None, calls=None, helper="", note="", cold=(), uses=(), game_hot=False):
        self.name, self.words, self.crc, self.body = name, words, crc, body
        self.game_hot = game_hot  # (heapidx) the body runs the game's copy on its normal path: not marked cold
        self.uses = tuple(uses)  # rows whose host code this body inlines: off when any of them is off at run time
        self.calls = calls or {}
        self.cold = tuple(cold)  # word indexes of bl only on a path the body leaves to the game's code (check harness stubs)
        self.helper, self.note = helper, note


# Order = row id = the runtime table's order (yexp_nativelib.cpp kRows). Append only.
ROWS = [
    # bit test helper of ResDicPatricia::Find (10 words, a leaf). No body: called only from Find, which is replaced whole.
    Row("g3d_resdic_bit", 10, 0x51CD399F, note="NW4F g3d ResDic bit test (dependency of g3d_resdic_find)"),
    # ResDicPatricia::Find(dic, name, len) -> node or 0. Writes r3 = node, r4 = len (the game's code moves len to r4).
    Row("g3d_resdic_find", 56, 0x8E2A177F, calls={14: "g3d_resdic_bit"}, helper=_FIND_HELPER, body="""\
    const uint32_t len = c->r[5];
    c->r[3] = nl_g3d_resdic_find(c->r[3], c->r[4], len);
    c->r[4] = len;
""", note="NW4F g3d ResDicPatricia::Find"),
    # FindIndex(dic, name): -1 when dic is 0 or the name is missing, else (node - first entry) / 16.
    Row("g3d_resdic_find_index", 29, 0x2B921B3C, calls={12: "g3d_resdic_find"}, uses=("g3d_resdic_find",), helper=_FIND_HELPER, body="""\
    const uint32_t dic = c->r[3];
    if (!dic) { c->r[3] = 0xFFFFFFFFu; return; }
    const uint32_t len = nl_strlen(c->r[4]);
    const uint32_t node = nl_g3d_resdic_find(dic, c->r[4], len);
    c->r[4] = len;
    c->r[3] = node ? (uint32_t)((int32_t)(node - (dic + 0x18u)) >> 4) : 0xFFFFFFFFu;
""", note="NW4F g3d ResDic FindIndex (strlen + Find)"),
    # FindData(dic, name): the entry's data (self-relative + 0xC) or 0.
    Row("g3d_resdic_find_data", 29, 0x028FEE09, calls={10: "g3d_resdic_find"}, uses=("g3d_resdic_find",), helper=_FIND_HELPER, body="""\
    const uint32_t dic = c->r[3];
    if (!dic) { c->r[3] = 0; return; }
    const uint32_t len = nl_strlen(c->r[4]);
    const uint32_t node = nl_g3d_resdic_find(dic, c->r[4], len);
    c->r[4] = len;
    uint32_t data = 0;
    if (node) { const uint32_t d = ld32(node + 0xCu); data = d ? node + 0xCu + d : 0; }
    c->r[3] = data;
""", note="NW4F g3d ResDic FindData (strlen + Find + data pointer)"),
    # C++ runtime (GHS libstdc++-style basic_string<char>, 16-byte small buffer): compare(pos, n1, const char* s, n2).
    # Object: + 4 small buffer, + 0x14 heap pointer, + 0x18 size, + 0x1C capacity (< 16: the small buffer holds the
    # text). Result: the first differing byte difference (unsigned bytes subtracted), else -1 / 0 / 1 by the lengths.
    # pos > size throws (the bl at word 13): the body leaves that case to the game's code.
    Row("cxx_string_compare_pos", 69, 0x6D51FFB1, helper=_CMP_HELPER, cold=(13,), body="""\
    const uint32_t self = c->r[3], pos = c->r[4], n2 = c->r[7], size = ld32(self + 0x18u);
    if (__builtin_expect(size < pos, 0)) { %(game)s(c); return; }
    uint32_t n1 = c->r[5];
    if (size - pos < n1) n1 = size - pos;
    uint32_t r = 0;
    if (n1) {
        const uint32_t data = (ld32(self + 0x1Cu) < 16u ? self + 4u : ld32(self + 0x14u)) + pos;
        r = nl_bytes_diff(data, c->r[6], n1 < n2 ? n1 : n2);
    }
    if (!r) r = n1 < n2 ? 0xFFFFFFFFu : (n1 != n2);
    c->r[3] = r;
""", note="C++ runtime std::string compare(pos, n, s, n2) (seen in Yoshi level entry)"),
]

# (heapidx) Yoshi's Woolly World's engine heap (Good-Feel; not Cafe OS MEM, not in Color Splash): first-fit, an
# address-sorted free list, 16-byte headers (runtime/src/yexp/yexp_heapidx.h has the layout). Its free walks the free
# list from the head: O(free blocks) per free (HW 12-29: 30 % of the 225 ms model-build frame). gf_heap_free is the
# game's free done natively with the walk replaced by a host index (yexp_heapidx.cpp); alloc / init / clear run the
# game's own code and then update / drop the index, so every function that edits the list is a row (the helpers below
# are called only from these four in Yoshi's text: an xref of every b / bl, 12-29; the callee shapes are checked here).
# The four are placed all together or not at all (family_ok): free with the index but a re-init the index does not see
# would accept the old list's still self-consistent headers. Off unless YEXP_HEAPIDX=1 (the rows then call the game's code).
# Unlike the rows above these bodies write guest memory: exactly the game's stores (tools/recomp/check_heapidx.py
# compares the guest bytes and r3 / r4 after every operation of random alloc / free / init sequences).
_HX_DECL = r"""
#ifndef NL_HEAPIDX_DECL_
#define NL_HEAPIDX_DECL_
extern volatile unsigned char yexp_hx_state;
int yexp_hx_decide(void);
void yexp_hx_free(Cpu* c);
void yexp_hx_after_alloc(uint32_t heap, uint32_t p);
int yexp_hx_alloc(Cpu* c);
void yexp_hx_drop(uint32_t heap);
#define NL_HX_ON() (__builtin_expect(yexp_hx_state == 1, 1) || (yexp_hx_state == 0 && yexp_hx_decide()))
#endif
"""
_HX_FAMILY = ("gf_heap_free", "gf_heap_alloc", "gf_heap_init", "gf_heap_clear")
ROWS += [
    # helpers (no body): only called from the four rows; their shapes are checked as callees
    Row("gf_heap_hdr", 2, 0x41931080, note="engine heap: header of a data pointer (data - 0x10)"),
    Row("gf_heap_unlink", 19, 0xBC2CD9E1, note="engine heap: unlink a block from a list"),
    Row("gf_heap_set_hdr", 8, 0x3B1095D4, note="engine heap: write a block header"),
    Row("gf_heap_adjacent", 13, 0xDF972587, note="engine heap: merge b into a when adjacent"),
    Row("gf_heap_merge_next", 33, 0x0C5520AE, calls={4: "gf_heap_adjacent"}, note="engine heap: merge with the next free block"),
    Row("gf_heap_link_before", 15, 0xFE6BB8AD, note="engine heap: link a block in before another"),
    Row("gf_heap_merge_prev", 22, 0x51243377, calls={3: "gf_heap_adjacent"}, note="engine heap: merge into the previous free block"),
    Row("gf_heap_data", 2, 0x8D837C93, note="engine heap: data pointer of a header (+ 0x10)"),
    Row("gf_heap_push", 13, 0xBF5998A0, note="engine heap: push a block on a list"),
    Row("gf_heap_sum_free", 13, 0x1992120A, note="engine heap: recompute the free total"),
    # free(heap, data): native, the walk replaced by the index. r3 / r4 as the game's code leaves them.
    Row("gf_heap_free", 80, 0xFC44338C, helper=_HX_DECL, uses=_HX_FAMILY[1:],
        calls={10: "gf_heap_hdr", 15: "gf_heap_unlink", 26: "gf_heap_set_hdr", 36: "gf_heap_merge_next",
               43: "gf_heap_link_before", 50: "gf_heap_merge_prev", 62: "gf_heap_merge_prev"}, body="""\
    if (!NL_HX_ON()) { %(game)s(c); return; }
    yexp_hx_free(c);
""", note="engine heap free (Yoshi): native, host index instead of the free-list walk"),
    # alloc(heap, size, align): the game's first-fit code, then the index takes the block out (or puts the split rest
    # in its place). (yoshispikes2) With YEXP_HEAPIDX_ALLOC=1 yexp_hx_alloc first tries the whole alloc from the index
    # (heapidx::alloc_op: the game's stores, its zero fill through gf_heap_zero = OSBlockSet(data, 0, size)).
    Row("gf_heap_alloc", 119, 0x214046A8, helper=_HX_DECL, uses=("gf_heap_free",), game_hot=True,
        calls={21: "gf_heap_data", 41: "gf_heap_set_hdr", 66: "gf_heap_set_hdr", 69: "gf_heap_push", 71: "gf_heap_data",
               75: "gf_heap_zero", 82: "gf_heap_unlink", 91: "gf_heap_set_hdr", 94: "gf_heap_push", 96: "gf_heap_data",
               100: "gf_heap_zero"}, body="""\
    const uint32_t heap = c->r[3];
    if (NL_HX_ON() && yexp_hx_alloc(c)) return;
    %(game)s(c);
    if (NL_HX_ON()) yexp_hx_after_alloc(heap, c->r[3]);
""", note="engine heap alloc (Yoshi): the game's code + index update"),
    # init(heap, start, size) / clear(heap): the game's code, then the heap's index is rebuilt at its next free
    Row("gf_heap_init", 20, 0x383CA8D2, helper=_HX_DECL, uses=("gf_heap_free",), game_hot=True,
        calls={11: "gf_heap_set_hdr", 14: "gf_heap_push", 15: "gf_heap_sum_free"}, body="""\
    const uint32_t heap = c->r[3];
    %(game)s(c);
    if (NL_HX_ON()) yexp_hx_drop(heap);
""", note="engine heap init (Yoshi): the game's code + index drop"),
    Row("gf_heap_clear", 7, 0x93EA4865, helper=_HX_DECL, uses=("gf_heap_free",), game_hot=True, body="""\
    const uint32_t heap = c->r[3];
    %(game)s(c);
    if (NL_HX_ON()) yexp_hx_drop(heap);
""", note="engine heap clear (Yoshi): the game's code + index drop"),
    # (yoshispikes2) the alloc's zero fill: r4 &= 0xFF, then a tail call of the OSBlockSet import (Yoshi's import stub:
    # the plain b keeps its displacement in the shape). No body: heapidx::alloc_op does the same memset.
    Row("gf_heap_zero", 2, 0x10BF7A5B, note="engine heap: zero fill (OSBlockSet(data, r4 & 0xFF, size) tail call)"),
]
BY_NAME = {r.name: r for r in ROWS}
ROW_ID = {r.name: i for i, r in enumerate(ROWS)}

STATS = {"rows": {}, "shape_miss": 0}
ENABLED = None  # set by configure(); None = not configured (off)

_WORDS = re.compile(r"/\* ([0-9A-F]{8}): ([0-9A-F]{8}) \*/$", re.M)


def normalise(w):
    """the word as the shape sees it: a relative bl (opcode 18, AA = 0, LK = 1) without its displacement. A plain b keeps
    its displacement (branches inside the function, tail calls: the same code has the same ones)."""
    if w >> 26 == 18 and (w & 3) == 1:
        return w & 0xFC000003
    return w


def shape(words):
    return len(words), zlib.crc32(b"".join(normalise(w).to_bytes(4, "big") for w in words))


def branch_target(addr, w):
    """the target of a relative b / bl at addr, or None"""
    if w >> 26 != 18 or w & 2:
        return None
    li = w & 0x03FFFFFC
    if li & 0x02000000:
        li -= 0x04000000
    return (addr + li) & 0xFFFFFFFF


def configure(title_on, env=None):
    """the rows that are on for this recompile: the title's profile flag, then WWHD_RECOMP_NATIVELIB(_OFF)"""
    global ENABLED
    env = os.environ if env is None else env
    on = {"1": True, "0": False}.get(env.get("WWHD_RECOMP_NATIVELIB", ""), bool(title_on))
    off = {x.strip() for x in env.get("WWHD_RECOMP_NATIVELIB_OFF", "").split(",") if x.strip()}
    unknown = off - set(BY_NAME)
    if unknown:
        raise ValueError("WWHD_RECOMP_NATIVELIB_OFF: unknown rows %s" % ", ".join(sorted(unknown)))
    ENABLED = {r.name for r in ROWS if on and r.name not in off}
    return ENABLED


def matches(row, words_at, addr, depth=0):
    """True when the function at addr has the row's shape, and so do the callees it names. words_at(addr, n) gives n
    instruction words (or None past the text)."""
    if depth > 4:
        return False
    words = words_at(addr, row.words)
    if not words or len(words) != row.words or shape(words) != (row.words, row.crc):
        return False
    for i, callee in row.calls.items():
        t = branch_target(addr + 4 * i, words[i])
        if t is None or not words[i] & 1 or not matches(BY_NAME[callee], words_at, t, depth + 1):
            return False
    return True


HEAP_FAMILY = ("gf_heap_free", "gf_heap_alloc", "gf_heap_init", "gf_heap_clear")


def family_ok(words_at):
    """(heapidx) the gf_heap_* rows only as a whole family: all four enabled, each listed once in the title's native.txt
    (FAMILY_AT, set by recomp.py) and having its shape there, callees too, with no hook / site (recomp.py native_words
    gives no words for those). A title without the four lines gets none of them."""
    if any(n not in (ENABLED or ()) for n in HEAP_FAMILY):
        return False
    if not FAMILY_AT:
        return False
    for n in HEAP_FAMILY:
        at = [a for a, r in FAMILY_AT if r == n]
        if len(at) != 1 or not matches(BY_NAME[n], words_at, at[0]):
            return False
    return True


FAMILY_AT = []  # (heapidx) [(address, row)] from titles/<t>/native.txt, set by recomp.py


def row_for(text, words_at):
    """the row (with a body, on in this recompile) whose shape the function's C text has, or None"""
    if not ENABLED:
        return None
    if "site_" in text or "PPC_MOD_HOOK" in text:
        return None  # an instruction site or a mod hook in the function: the game's code stays
    found = _WORDS.findall(text)
    if not found:
        return None
    addr = int(found[0][0], 16)
    words = [int(w, 16) for _, w in found]
    n, crc = shape(words)
    for r in ROWS:
        if r.body is None or r.name not in ENABLED or r.words != n or r.crc != crc:
            continue
        if words_at is None or not r.calls or matches(r, words_at, addr):
            if r.calls and words_at is None:
                continue  # callees cannot be checked: keep the game's code
            if r.name in HEAP_FAMILY and (words_at is None or (addr, r.name) not in FAMILY_AT or not family_ok(words_at)):
                STATS["family_off"] = STATS.get("family_off", 0) + 1
                return None  # (heapidx) not the whole family: the game's code
            STATS["rows"].setdefault(r.name, []).append(addr)
            return r
        STATS["shape_miss"] += 1
    return None


def body_text(row, addr, head, game_text):
    """the replacement: the game's code kept as f_X_game (the run-time word's way back), the helpers, the host body"""
    name = "f_%08X_game" % addr
    game = "static __attribute__((noinline%s)) " % ("" if row.game_hot else ", cold") + game_text.replace(head, "void %s(Cpu* __restrict c) {\n" % name, 1)
    if row.game_hot:
        # (heapidx) the body goes on after the game's copy returns: a yield at the copy's entry must restart the copy,
        # not the whole replacement (which would run the body's own work twice)
        game = game.replace("PPC_ENTER_FN(0x%08Xu, f_%08X);" % (addr, addr), "PPC_ENTER_FN(0x%08Xu, %s);" % (addr, name), 1)
    rid = ROW_ID[row.name]
    check = "".join("    if (__builtin_expect(yexp_nl_state[%d] != 1, 0) && !yexp_nl_on(%d)) { %s(c); return; }\n" % (i, i, name)
                    for i in [rid] + [ROW_ID[u] for u in row.uses])
    check += "    if (__builtin_expect(yexp_nl_count, 0)) yexp_nl_hit(%d);\n" % rid
    decl = ("#ifndef NL_RUNTIME_DECL_\n#define NL_RUNTIME_DECL_\n"
            "extern volatile unsigned char yexp_nl_state[];\nextern volatile unsigned char yexp_nl_count;\n"
            "int yexp_nl_on(int row);\nvoid yexp_nl_hit(int row);\n#endif\n")
    enter = "    PPC_ENTER_FN(0x%08Xu, f_%08X);\n" % (addr, addr)
    return (decl + row.helper + game + "\n" + head + enter + check +
            "    /* (native1) nativelib row %s at %08X */\n" % (row.name, addr) + row.body.replace("%(game)s", name) + "}")


def title_rows(path):
    """titles/<t>/native.txt: [(address, row name)]; lines 'ADDR row  # comment'"""
    out = []
    if not os.path.exists(path):
        return out
    with open(path) as f:
        lines = f.read().splitlines()
    for ln in lines:
        ln = ln.split("#", 1)[0].strip()
        if not ln:
            continue
        a, name = ln.split()[:2]
        if name not in BY_NAME:
            raise ValueError("%s: unknown row %s" % (path, name))
        out.append((int(a, 16), name))
    return out


_MARK = re.compile(r"/\* \(native1\) nativelib row ([a-z0-9_]+) at ([0-9A-F]{8}) \*/")


def placed_in(outdir):
    """{row: [address]} from the written code_*.c (recomp.py may emit functions in forked workers, whose STATS are lost)"""
    out = {}
    for n in sorted(os.listdir(outdir)) if os.path.isdir(outdir) else []:
        if n.startswith("code_") and n.endswith(".c"):
            with open(os.path.join(outdir, n), errors="replace") as f:
                for ln in f:
                    if "nativelib row" in ln:
                        m = _MARK.search(ln)
                        if m:
                            out.setdefault(m.group(1), []).append(int(m.group(2), 16))
    return out


def report(expected=(), outdir=None):
    """lines for report.txt: rows placed, and title rows (titles/<t>/native.txt) the scan did not place"""
    if outdir is not None and ENABLED:
        STATS["rows"] = placed_in(outdir)
    lines = []
    if ENABLED is None:
        return "native library: not configured\n"
    lines.append("native library (nativelib.py): %s" % ("on, %d rows" % len(ENABLED) if ENABLED else "off"))
    for r in ROWS:
        if r.body is None:
            continue
        at = STATS["rows"].get(r.name, [])
        lines.append("  %-24s %s" % (r.name, " ".join("%08X" % a for a in at) if at else "-"))
    placed = {(a, n) for n, v in STATS["rows"].items() for a in v}
    for a, n in expected:
        if BY_NAME[n].body is not None and n in ENABLED and (a, n) not in placed:
            lines.append("  MISSING title row %s at %08X (its code differs from the row's shape)" % (n, a))
    return "\n".join(lines) + "\n"
