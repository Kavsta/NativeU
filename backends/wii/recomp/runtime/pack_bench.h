// Disc pack read bench (pack_bench.c): reads every file of each pack and reports card time and
// decode time, for choosing a codec per title on the machine that will read it.
#pragma once
#include <stddef.h>

// One pack: fills `line` with a "cpakbench: ..." line; 0 if it didn't open or a read failed.
int pack_bench_one(const char *index, char *line, size_t line_bytes);
// Comma-separated indexes, on a worker on `core` (the Switch's; a host ignores it), one say()
// per pack. Returns how many failed.
int pack_bench_run(const char *list, int core, void (*say)(const char *line));
