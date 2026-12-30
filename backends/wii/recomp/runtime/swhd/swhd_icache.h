// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (WII_SWHD_ICACHE=N, swhd_ppc.h; kirbyicache) the out-of-line side of an N-entry indirect call / jump site.
// The includer defines first: swhd_find(address) -> SWHD's function or 0, swhd_runtime_jump (an indirect jump's way
// into the runtime), dispatch(address) and the condition-register crossings (swhd_glue.h). Included once per title by
// swhd_glue_title.h (and by test/c/swhd_differential.c with its own lookup).
#pragma once
#ifndef WII_SWHD_ICACHE
#error "swhd_icache.h is for WII_SWHD_ICACHE builds"
#endif
// (WII_SWHD_ICACHE=N, swhd_ppc.h) entry 0 missed: entries 1..N-1, a hit moved to entry 0 (the others one down);
// else the table, the function pushed in at entry 0 (the last entry dropped). 0 = not one of SWHD's functions.
static PpcFunc swhd_site_ways(SwhdSite* s, uint32_t t) {
  PpcFunc f;
  int k;
  for (k = 1; k < WII_SWHD_ICACHE; k++)
    if (s->w[k].a == t && s->w[k].f != 0) break;
  if (k < WII_SWHD_ICACHE) {
    f = s->w[k].f;
  } else {
    SWHD_COUNT(SWHD_N_WAYS_MISS);
    f = swhd_find(t);
    if (!f) return 0;
    k = WII_SWHD_ICACHE - 1;
  }
  for (; k > 0; k--) s->w[k] = s->w[k - 1];
  s->w[0].a = t;
  s->w[0].f = f;
  return f;
}
void swhd_icall_ways(Cpu* c, uint32_t t, SwhdSite* site) {
  SWHD_COUNT(SWHD_N_ICALL_MISS);
  PpcFunc f = swhd_site_ways(site, t);
  if (f) {
    f(c);
    return;
  }
  SWHD_COUNT(SWHD_N_RUNTIME);
  swhd_cr_out(c);
  dispatch(t);
  swhd_cr_in(c);
}
PpcFunc swhd_ijump_ways(Cpu* c, SwhdSite* site) {
  SWHD_COUNT(SWHD_N_IJUMP_MISS);
  PpcFunc f = swhd_site_ways(site, c->pc);
  return f ? f : swhd_runtime_jump;
}
