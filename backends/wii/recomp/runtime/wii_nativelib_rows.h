// SPDX-License-Identifier: MPL-2.0
// The Wii native-function library's rows, in translate/wii_nativelib.py's ROWS order (the row id in the generated
// code). Append only; test_recomp_wii_nativelib.py checks both lists agree.
#pragma once
#include <stddef.h>

#define WII_NL_MAX_ROWS 64
static const char *const wii_nl_rows[] = {
    "axfx_reverb_kernel",
    "ps_mtx_concat",
    "ps_mtx_copy",
    "gx_set_dirty_state",
    "gx_begin",
    "gx_load_tex_obj",
    "gx_load_tex_obj_preloaded",
    "gx_load_pos_mtx_imm",
    "gx_load_tex_mtx_imm",
    "gx_init_tex_obj",
    "gx_init_tex_obj_lod",
    "gx_set_vtx_desc",
    "gx_set_tev_order",
    "gx_set_tev_color_s10",
    "gx_set_tev_indirect",
    "gx_set_tev_swap_mode_table",
    "gx_set_tev_kcolor",
    "gx_set_tev_direct",
    "gx_set_tev_color_in",
    "gx_set_tev_color_op",
    "gx_set_alpha_compare",
    "gx_set_tev_alpha_in",
    "gx_set_tev_alpha_op",
    "gx_set_tev_kcolor_sel",
    "gx_set_vtx_attr_fmt",
    "gx_set_tex_coord_gen",
    "gx_set_chan_ctrl",
    "gx_set_blend_mode",
    "gx_set_array",
    "gx_set_tev_swap_mode",
    "gx_set_tev_kalpha_sel",
    "gx_set_tev_color",
    "gx_clear_vtx_desc",
    "c_memmove",
    "c_memset",
    "c_strcmp",
    "c_strncmp",
    "c_strlen",
    "axfx_delay_kernel",
    "ps_mtx_identity",
    "ps_vec_mag",
    "ps_vec_normalize",
    "ps_mtx_mult_vec",
    "ps_vec_cross",
    "ps_mtx_inverse",
    "ps_mtx_trans_apply",
    "ps_mtx_scale_apply",
    "ps_mtx_concat_v",
    "gx_set_dirty_state_v",
    "bspline2_eval",
    "yarn_subdiv",
};
#define WII_NL_NUM_ROWS ((int)(sizeof wii_nl_rows / sizeof wii_nl_rows[0]))

// The batches (Row.batch): a name in WII_NATIVE_OFF for all their rows at once. {name, first row, how many}
static const struct { const char *name; int first, count; } wii_nl_batches[] = {
    {"gx1", 3, 6},
    {"gx2", 9, 6},
    {"gx3", 15, 6},
    {"gx4", 21, 6},
    {"gx5", 27, 6},
    {"mem1", 33, 6},
    {"nw4r1", 47, 2},
    {"sdk1", 39, 6},
    {"sdk2", 45, 2},
    {"spline1", 49, 1},
    {"yarn2", 50, 1},
};
#define WII_NL_NUM_BATCHES ((int)(sizeof wii_nl_batches / sizeof wii_nl_batches[0]))

// Rows over others (Row.over): {row, base}. The base off at run time (WII_NATIVE_OFF, its batch, WII_NATIVE_<BASE>=0)
// turns the row over it off too (its off path is the base row's, which then hands to the game's code).
static const struct { int row, base; } wii_nl_over[] = {
    {47, 1},
    {48, 3},
};
#define WII_NL_NUM_OVER ((int)(sizeof wii_nl_over / sizeof wii_nl_over[0]))

int wii_nl_row_id(const char *name, size_t n);
int wii_nl_decide(unsigned char *state, const char *all_word, const char *off_word, const char *(*row_word)(int row));
// WII_NATIVE_COUNT=1: the calls / fallbacks line (atexit, and console_power_off, which ends with _exit).
void wii_nl_report(void);
void wii_nl_bs_report(void);
void wii_nl_fx_report(void);  // The WII_RECOMP_AX_FX_FAST=2 check's totals (power-off and exit).
