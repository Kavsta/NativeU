"""Check the production index writer on the host with synthetic GPU commands."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

BACKEND = Path(__file__).resolve().parents[1] / "platform/switch/src/gx_deko.c"


@unittest.skipUnless(shutil.which("clang"), "requires clang")
class StripCommands(unittest.TestCase):
    def test_restart_and_capacity(self):
        # Only the command sink and the storage are mocked. Keep the actual
        # writer in the translation unit that owns the slot and its lifetime.
        source = BACKEND.read_text()
        functions = source[source.index("static uint32_t pending_indices"):source.index("static void describe(")]
        harness = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
enum { VERTEX_RING = 16, CONSTANT_RING = 16, DkPrimitive_TriangleStrip = 5 };
static uint32_t buffer[32];
static struct { void *data; } store = {buffer}, *slot = &store;
static void *dkMemBlockGetCpuAddr(void *data) { return data; }
static int cmd, calls, stage_indices, oversized;
static void dkCmdBufDrawIndexed(int c, int prim, unsigned count, unsigned instances,
                                unsigned start, int base, unsigned first) {
    assert(prim == 5 && instances == 1 && base == 0 && first == 0);
    if (calls == 0) assert(start == 0 && count == 8);
    else assert(calls == 1 && start == 8 && count == 3);
    calls++;
}
static void dkCmdBufDraw(int c, int prim, unsigned count, unsigned instances, unsigned first, unsigned base) {
    if (oversized) {
      assert(first == 101 && count == 8193 && prim == 5);
      calls++;
      return;
    }
    assert(calls == 2 && prim == 5 && first == 40 && count == 4 && instances == 1 && base == 0);
    calls++;
}
"""
        test = r"""
int main(void) {
    for (stage_indices = 0; stage_indices <= 1; stage_indices++) {
    calls = index_used = strips_joined = strip_batches = 0;
    index_bytes = 12 * sizeof(uint32_t);
    memset(buffer, 0xac, sizeof buffer);
    flush_strips();
    append_strip(3, 3);
    append_strip(9, 4);
    assert(calls == 0);
    flush_strips();
    flush_strips();
    append_strip(21, 3);
    append_strip(40, 4);
    flush_strips();
    uint32_t want[] = {3, 4, 5, UINT32_MAX, 9, 10, 11, 12, 21, 22, 23};
    assert(!memcmp(buffer + 8, want, sizeof want));
    assert(buffer[7] == 0xacacacac && buffer[19] == 0xacacacac);
    assert(calls == 3 && strips_joined == 1 && strip_batches == 2);
    }
    // An oversized primitive must bypass scratch storage without
    // writing even one index into it, regardless of GPU capacity.
    oversized = stage_indices = 1;
    index_bytes = 9000 * sizeof(uint32_t);
    index_used = 0;
    append_strip(101, 8193);
    assert(!index_used && !strip_count && calls == 4);
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "strips"
            subprocess.run(["clang", "-std=c11", "-Wall", "-Werror", "-x", "c", "-", "-o", exe],
                           input=harness + functions + test, text=True, check=True)
            subprocess.run([exe], check=True)
