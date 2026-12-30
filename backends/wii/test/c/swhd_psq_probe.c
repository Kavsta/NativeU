// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// Compiled to assembly only by test_recomp_swhd_cg2.py: paired singles as SWHD's translation writes them in a function
// with its registers in locals (a made-up 2x2 product over eight pairs), with a second body behind GQR0's test as
// translate/swhd_gqr.py makes it (PROBE_PLAIN). Synthetic: no game code.
#include <stddef.h>
#include "swhd/swhd_glue.h"

_Static_assert(offsetof(Cpu, spr[912]) == 4320, "the test looks for this offset");

#define LOAD(n, r, at) { uint32_t ea = r + at; LOAD_(n, ea); }
#define STORE(n, r, at) { uint32_t ea = r + at; STORE_(n, ea); }
#define MUL(d, a, b) { double v0 = to_single(f##a##_0 * f##b##_0), v1 = to_single(f##a##_1 * f##b##_0); f##d##_0 = v0; f##d##_1 = v1; }
#define MADD(d, a, b, e) { double v0 = to_single(f##a##_0 * f##b##_1 + f##e##_0), v1 = to_single(f##a##_1 * f##b##_1 + f##e##_1); f##d##_0 = v0; f##d##_1 = v1; }
#define BODY \
  LOAD(0, r3, 0u) LOAD(1, r3, 8u) LOAD(2, r3, 16u) LOAD(3, r3, 24u) LOAD(4, r4, 0u) LOAD(5, r4, 8u) LOAD(6, r4, 16u) LOAD(7, r4, 24u) \
  MUL(8, 4, 0) MUL(9, 5, 0) MUL(10, 4, 2) MUL(11, 5, 2) MADD(8, 6, 0, 8) MADD(9, 7, 0, 9) MADD(10, 6, 2, 10) MADD(11, 7, 2, 11) \
  MADD(8, 1, 3, 8) MADD(9, 3, 1, 9) STORE(8, r5, 0u) STORE(9, r5, 8u) STORE(10, r5, 16u) STORE(11, r5, 24u)

#define F(n) f##n##_0 = c->f[n], f##n##_1 = c->p[n]
void s_probe(Cpu* __restrict c) {
  uint32_t r3 = c->r[3], r4 = c->r[4], r5 = c->r[5];
  double F(0), F(1), F(2), F(3), F(4), F(5), F(6), F(7), F(8), F(9), F(10), F(11);
#ifdef PROBE_PLAIN
#define LOAD_(n, ea) psq_load_plain(&f##n##_0, &f##n##_1, ea, 0)
#define STORE_(n, ea) psq_store_plain(f##n##_0, f##n##_1, ea, 0)
  PPC_CHECK_GQR0(G_ENTRY);
  BODY
  c->f[1] = f1_0, c->p[1] = f1_1;
  return;
G_ENTRY: PPC_COLD_LABEL;
#undef LOAD_
#undef STORE_
#endif
#define LOAD_(n, ea) psq_load_l(c, &f##n##_0, &f##n##_1, ea, 0, 0)
#define STORE_(n, ea) psq_store_l(c, f##n##_0, f##n##_1, ea, 0, 0)
  BODY
  c->f[1] = f1_0, c->p[1] = f1_1;
}
