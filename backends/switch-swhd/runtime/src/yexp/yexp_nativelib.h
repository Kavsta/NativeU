// SPDX-License-Identifier: MPL-2.0
// (native1) The run-time side of the native-function library (tools/recomp/nativelib.py): which rows are on, and the
// per-row call counters. Pure logic (no libnx), so the host test (tools/swhdbase/test_nativelib.cpp) includes it.
//
// Each replaced guest function starts with
//     if (yexp_nl_state[row] != 1 && !yexp_nl_on(row)) { f_X_game(c); return; }
// state 0 = not decided yet, 1 = on, 2 = off. The first call of any row reads the words once:
//   YEXP_NATIVE=0           every row off (the game's own code, kept in the build as f_X_game)
//   YEXP_NATIVE_OFF=a,b     these rows off (names as in nativelib.py; an unknown name is logged and ignored)
//   YEXP_NATIVE_COUNT=1     count calls per row; "[native] rows: ..." at the exit
// The words are read at the first call, i.e. after the env file: a guest function runs only after the boot read it.
#pragma once

#include <cstddef>
#include <cstring>

namespace nativelib {

// Order = tools/recomp/nativelib.py ROWS (the row id in the generated code). Append only; test_nativelib checks both.
inline constexpr const char* kRows[] = {
    "g3d_resdic_bit",
    "g3d_resdic_find",
    "g3d_resdic_find_index",
    "g3d_resdic_find_data",
    "cxx_string_compare_pos",
    // (heapidx) engine heap (Yoshi); the four with bodies use the index only with YEXP_HEAPIDX=1
    "gf_heap_hdr",
    "gf_heap_unlink",
    "gf_heap_set_hdr",
    "gf_heap_adjacent",
    "gf_heap_merge_next",
    "gf_heap_link_before",
    "gf_heap_merge_prev",
    "gf_heap_data",
    "gf_heap_push",
    "gf_heap_sum_free",
    "gf_heap_free",
    "gf_heap_alloc",
    "gf_heap_init",
    "gf_heap_clear",
    "gf_heap_zero",  // (yoshispikes2) dependency of gf_heap_alloc
};
inline constexpr int kNumRows = int(sizeof kRows / sizeof kRows[0]);
inline constexpr int kMaxRows = 64;
static_assert(kNumRows <= kMaxRows, "row table");

inline int row_id(const char* name, size_t n) {
    for (int i = 0; i < kNumRows; i++)
        if (strlen(kRows[i]) == n && !memcmp(kRows[i], name, n)) return i;
    return -1;
}

struct Decision {
    unsigned char state[kMaxRows];  // 1 on, 2 off
    int unknown;                    // names in YEXP_NATIVE_OFF that are not rows
    bool count;
};

// all_word = YEXP_NATIVE, off_word = YEXP_NATIVE_OFF, count_word = YEXP_NATIVE_COUNT (each may be null)
inline Decision decide(const char* all_word, const char* off_word, const char* count_word) {
    Decision d{};
    const bool all_off = all_word && all_word[0] == '0' && all_word[1] == 0;
    for (int i = 0; i < kMaxRows; i++) d.state[i] = (all_off || i >= kNumRows) ? 2 : 1;
    if (off_word) {
        const char* p = off_word;
        while (*p) {
            const char* e = p;
            while (*e && *e != ',') e++;
            const char* a = p;
            const char* b = e;
            while (a < b && *a == ' ') a++;
            while (b > a && b[-1] == ' ') b--;
            if (b > a) {
                const int id = row_id(a, size_t(b - a));
                if (id >= 0) d.state[id] = 2;
                else d.unknown++;
            }
            p = *e ? e + 1 : e;
        }
    }
    d.count = count_word && count_word[0] == '1' && count_word[1] == 0;
    return d;
}

}  // namespace nativelib
