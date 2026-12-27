// nxprobes: runtime/slice_probe.h counters on synthetic events, injected clock. Word off = no state, no clock call,
// no field.
#undef NDEBUG
#include "runtime/slice_probe.h"
#include "test_support.h"

#include <cstdio>
#include <string>

namespace sp = nwii::runtime::sliceprobe;
namespace phase = nwii::runtime::schedphase;
using nwii::runtime::sliceprobe::Cause;

namespace {
uint64_t g_now = 0, g_calls = 0;
uint64_t fake_clock() {
    ++g_calls;
    return g_now;
}
const char* name(void*, uint32_t pc) {
    return pc == 0xC0000010 ? "OSReceiveMessage" : pc == 0xC0000020 ? "OSExitThread" : nullptr;
}
bool has(const std::string& line, const char* part) {
    if (line.find(part) != std::string::npos) return true;
    std::fprintf(stderr, "missing '%s' in: %s\n", part, line.c_str());
    return false;
}
void exit_slice() { sp::note_slice_end(Cause::import, 0xC0000020); }

void test_off() {
    phase::enabled() = false;
    sp::note_thread_created(0x100, 0x2000000);
    sp::note_thread_exit(0x100);
    sp::note_exit_callback(Cause::sync, 1);
    sp::note_slice_end(Cause::budget, 0);
    { sp::CopyScope s(sp::kMemcpy, 16, true); s.before_guest_copy(); }
    test::require(g_calls == 0, "word off: no clock call");
    test::require(sp::state().ends.empty() && sp::state().created.empty() && sp::state().exited.empty() &&
                      sp::state().entry_of.empty() && sp::state().copy[sp::kMemcpy].calls == 0,
                  "word off: nothing counted");
    test::require(!sp::t_exit_noted, "word off: no exit note");
    test::require(sp::take_line(1, name, nullptr).empty(), "word off: no field");
}

void test_on() {
    phase::enabled() = true;
    sp::note_thread_created(0x100, 0x02001000);
    sp::note_thread_created(0x200, 0x02002000);
    for (int i = 0; i < 4; ++i) sp::note_slice_end(Cause::budget, 0);
    for (int i = 0; i < 6; ++i) sp::note_slice_end(Cause::import, 0xC0000010);
    sp::note_slice_end(Cause::import, 0xC0000099);  // unnamed import
    for (int i = 0; i < 3; ++i) {
        sp::note_exit_callback(Cause::sync, 0x02CE0000);
        exit_slice();
    }
    sp::note_exit_callback(Cause::cb_begin, 0x02C90000);
    exit_slice();
    sp::note_thread_exit(0x200);
    exit_slice();
    sp::note_thread_exit(0x300);  // thread never seen being created
    exit_slice();
    // A note that was consumed must not leak into the next import slice end.
    sp::note_slice_end(Cause::import, 0xC0000010);

    phase::g_clock = &fake_clock;
    {
        sp::CopyScope s(sp::kBlockMove, 32, true);
        g_now += 1'000'000;
        s.before_guest_copy();
        sp::note_table(sp::kTableHit);
        g_now += 3'000'000;
    }
    {
        sp::CopyScope s(sp::kBlockMove, 4096, false);
        g_now += 2'000'000;
    }
    const std::string line = sp::take_line(2, name, nullptr);
    test::require(has(line, "slice_end=total:9.0,OSReceiveMessage:3.5,budget:2.0"), "top causes per frame");
    test::require(has(line, "OSExitThread/sync:02CE0000:1.5"), "sync callback exits by function");
    test::require(has(line, "OSExitThread/cb_begin:02C90000:0.5"), "audio callback exit");
    test::require(has(line, "OSExitThread/thread:02002000:0.5"), "real thread exit by entry pc");
    test::require(has(line, "OSExitThread/thread:00000000:0.5"), "unknown thread");
    test::require(has(line, "C0000099:0.5"), "unnamed import as hex");
    test::require(has(line, "thr=create:total:1.0,02001000:0.5,02002000:0.5"), "created");
    test::require(has(line, ";exit:total:1.0,00000000:0.5,02002000:0.5"), "exited");
    // two calls over two frames: 6 ms total, 3 ms of it in on_guest_copy, one gated, sizes <=64 and >1K, one table hit
    test::require(has(line, "OSBlockMove:1.0/3.000ms,gcopy:1.500,kb:2.0,gated:0.5,free:0.5,sz:0.5|0.0|0.0|0.5,tbl:0.5|0.0|0.5"),
                  "copy path");
    test::require(sp::state().ends.empty() && sp::state().copy[sp::kBlockMove].calls == 0, "reset");
    test::require(sp::state().entry_of.size() == 2, "entry map kept across windows");
}
}  // namespace

int main() {
    phase::g_clock = &fake_clock;
    test_off();
    test_on();
    std::puts("slice_probe_test ok");
}
