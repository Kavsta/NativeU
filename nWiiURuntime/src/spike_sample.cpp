#include "runtime/spike_sample.h"

#include <chrono>
#include <string>
#include <thread>

#if defined(__APPLE__) && (defined(__arm64__) || defined(__aarch64__))
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/thread_act.h>
#include <mach-o/loader.h>
#include <cstring>
#define NWII_SPIKE_SAMPLE_MACH 1
#else
#define NWII_SPIKE_SAMPLE_MACH 0
#endif

namespace nwii::runtime::spikesample {
namespace {

struct State {
    uint32_t us = 0;
    std::string file;
    Accumulator acc;
    std::atomic<uint32_t> guest_thread{0};
    std::atomic<const uint32_t*> guest_pc{nullptr}, guest_lr{nullptr};
    std::atomic<bool> stop{false};
    std::thread sampler;
    std::chrono::steady_clock::time_point last_swap{};
    bool have_swap = false;
    bool rt = false;  // NWIIU_SPIKE_SAMPLE_RT (only set where the sampler exists; read by on_render_service everywhere)
#if NWII_SPIKE_SAMPLE_MACH
    std::atomic<thread_act_t> target{MACH_PORT_NULL};
    std::atomic<thread_act_t> rt_target{MACH_PORT_NULL};
    uint64_t image_lo = 0, image_hi = 0;  // runner image __TEXT (slid)
#endif
    State(uint32_t u, const char* f, double thresh) : us(u), acc(thresh) {
        if (f != nullptr && f[0] != '\0') file = f;
        else if (const char* d = std::getenv("NWIIU_USER_DIR")) file = std::string(d) + "/spike_sample.txt";
        else file = "spike_sample.txt";
    }
};

State* state() {
    static State* const s = [] () -> State* {
        const uint32_t us = parse_us(std::getenv("NWIIU_SPIKE_SAMPLE"));
        if (us == 0 || !NWII_SPIKE_SAMPLE_MACH) return nullptr;
        auto* st = new State(us, std::getenv("NWIIU_SPIKE_SAMPLE_FILE"),
                             parse_thresh(std::getenv("NWIIU_SPIKE_SAMPLE_MS")));
#if NWII_SPIKE_SAMPLE_MACH
        st->rt = rt_wanted(std::getenv("NWIIU_SPIKE_SAMPLE_RT"));
#endif
        return st;
    }();
    return s;
}

void write_report(State& s) {
#if NWII_SPIKE_SAMPLE_MACH
    const uint64_t slide = static_cast<uint64_t>(_dyld_get_image_vmaddr_slide(0));
#else
    const uint64_t slide = 0;
#endif
    const std::string text = s.acc.report(slide, s.us);
    const std::string tmp = s.file + ".tmp";
    if (std::FILE* f = std::fopen(tmp.c_str(), "w")) {
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
        std::rename(tmp.c_str(), s.file.c_str());
    }
}

#if NWII_SPIKE_SAMPLE_MACH
// Suspends t, reads pc/lr + the first in-image return address, resumes. guest_now != nullptr: the guest thread
// (and the import pc/lr) are read while t is suspended. No allocation or lock while suspended.
bool sample_one(State* s, thread_act_t t, Sample& sm, uint32_t* guest_now_out = nullptr) {
    if (thread_suspend(t) != KERN_SUCCESS) return false;
    arm_thread_state64_t st{};
    mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
    const kern_return_t kr =
        thread_get_state(t, ARM_THREAD_STATE64, reinterpret_cast<thread_state_t>(&st), &count);
    const uint32_t guest_now = guest_now_out ? s->guest_thread.load(std::memory_order_relaxed) : 0;
    if (kr == KERN_SUCCESS) {
        sm.pc = arm_thread_state64_get_pc(st);
        sm.lr = arm_thread_state64_get_lr(st);
        // Frame-record walk {prev fp, ret} (stack reads of a suspended thread of this process, no locks):
        // ret = the first return address inside the runner image. A wait inside the system libraries
        // (condvar, semaphore) then still names the runtime function that waits.
        uint64_t fp = arm_thread_state64_get_fp(st);
        for (int depth = 0; depth < 24 && fp != 0 && (fp & 7) == 0; ++depth) {
            vm_size_t got = 0;
            uint64_t rec[2] = {0, 0};
            if (vm_read_overwrite(mach_task_self(), static_cast<vm_address_t>(fp), sizeof rec,
                                  reinterpret_cast<vm_address_t>(rec), &got) != KERN_SUCCESS ||
                got != sizeof rec)
                break;
            const uint64_t ra = rec[1] & 0x0000FFFFFFFFFFFFull;  // strip a PAC signature
            if (ra >= s->image_lo && ra < s->image_hi) { sm.ret = ra; break; }
            if (rec[0] <= fp) break;  // the stack grows down: caller frames are higher
            fp = rec[0];
        }
        if (guest_now_out != nullptr) {
            sm.guest_thread = guest_now;
            const uint32_t* gp = s->guest_pc.load(std::memory_order_relaxed);
            const uint32_t* gl = s->guest_lr.load(std::memory_order_relaxed);
            if (guest_now != 0 && gp != nullptr && is_import_pc(*gp)) {
                sm.import_pc = *gp;
                sm.import_lr = gl != nullptr ? *gl : 0;
            }
        }
    }
    thread_resume(t);
    if (guest_now_out != nullptr) *guest_now_out = guest_now;
    return kr == KERN_SUCCESS;
}

void sampler_loop(State* s) {
    const auto period = std::chrono::microseconds(s->us);
    auto next = std::chrono::steady_clock::now() + period;
    while (!s->stop.load(std::memory_order_relaxed)) {
        std::this_thread::sleep_until(next);
        next += period;
        const auto now = std::chrono::steady_clock::now();
        if (next < now) next = now + period;  // never burst after a stall
        const thread_act_t rt = s->rt_target.load(std::memory_order_acquire);
        if (rt != MACH_PORT_NULL) {
            Sample sm{};
            if (sample_one(s, rt, sm)) {
                sm.guest_thread = kRenderThread;
                s->acc.add(sm);
            }
        }
        const thread_act_t t = s->target.load(std::memory_order_acquire);
        if (t == MACH_PORT_NULL) continue;
        const uint32_t guest = s->guest_thread.load(std::memory_order_relaxed);
        if (guest == 0) continue;  // not inside a guest slice (idle, swap pacing, host work)
        Sample sm{};
        uint32_t guest_now = 0;
        const bool ok = sample_one(s, t, sm, &guest_now);
        if (ok && guest_now != 0) s->acc.add(sm);
    }
}
#endif

}  // namespace

bool rt_wanted(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

void on_render_service() {
    State* s = state();
    if (s == nullptr || !s->rt) return;
#if NWII_SPIKE_SAMPLE_MACH
    if (s->rt_target.load(std::memory_order_relaxed) != MACH_PORT_NULL) return;
    static std::once_flag once;
    std::call_once(once, [s] {
        s->rt_target.store(mach_thread_self(), std::memory_order_release);
        std::fprintf(stderr, "SPIKE-SAMPLE render thread registered\n");
    });
#endif
}

bool configured() {
    static const bool on = state() != nullptr;
    return on;
}

void on_slice(uint32_t guest_thread, const uint32_t* pc, const uint32_t* lr) {
    State* s = state();
    if (s == nullptr) return;
#if NWII_SPIKE_SAMPLE_MACH
    if (s->target.load(std::memory_order_relaxed) == MACH_PORT_NULL) {
        static std::once_flag once;
        std::call_once(once, [s] {
            // __TEXT range of the main image, read once here (no dyld calls while the target is suspended)
            const auto* mh = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(0));
            const auto slide = static_cast<uint64_t>(_dyld_get_image_vmaddr_slide(0));
            const auto* lc = reinterpret_cast<const load_command*>(mh + 1);
            for (uint32_t i = 0; i < mh->ncmds; ++i) {
                if (lc->cmd == LC_SEGMENT_64) {
                    const auto* seg = reinterpret_cast<const segment_command_64*>(lc);
                    if (std::string(seg->segname, strnlen(seg->segname, 16)) == "__TEXT") {
                        s->image_lo = seg->vmaddr + slide;
                        s->image_hi = seg->vmaddr + seg->vmsize + slide;
                    }
                }
                lc = reinterpret_cast<const load_command*>(reinterpret_cast<const char*>(lc) + lc->cmdsize);
            }
            s->target.store(mach_thread_self(), std::memory_order_release);
            s->sampler = std::thread(sampler_loop, s);
            s->sampler.detach();
            std::fprintf(stderr, "SPIKE-SAMPLE on us=%u thresh_ms=%.1f file=%s\n", s->us, s->acc.thresh_ms(),
                         s->file.c_str());
            std::atexit([] {
                if (State* st = state()) {
                    st->stop.store(true);
                    st->guest_thread.store(0);
                    write_report(*st);
                }
            });
        });
    }
#endif
    if (guest_thread == 0) s->guest_thread.store(0, std::memory_order_relaxed);
    s->guest_pc.store(pc, std::memory_order_relaxed);
    s->guest_lr.store(lr, std::memory_order_relaxed);
    if (guest_thread != 0) s->guest_thread.store(guest_thread, std::memory_order_relaxed);
}

std::string report_now() {
    State* s = state();
    if (s == nullptr) return {};
#if NWII_SPIKE_SAMPLE_MACH
    const uint64_t slide = static_cast<uint64_t>(_dyld_get_image_vmaddr_slide(0));
#else
    const uint64_t slide = 0;
#endif
    return s->acc.report(slide, s->us);
}

void on_guest_swap() {
    State* s = state();
    if (s == nullptr) return;
    const auto now = std::chrono::steady_clock::now();
    const double ms = s->have_swap ? std::chrono::duration<double, std::milli>(now - s->last_swap).count() : 0.0;
    s->last_swap = now;
    s->have_swap = true;
    s->acc.close_frame(ms);
    if (s->acc.frames() > 0 && s->acc.frames() % 600 == 0) {
        write_report(*s);
        std::fprintf(stderr, "SPIKE-SAMPLE frames=%llu spike_frames=%llu samples=%llu spike_samples=%llu\n",
                     static_cast<unsigned long long>(s->acc.frames()),
                     static_cast<unsigned long long>(s->acc.spike_frames()),
                     static_cast<unsigned long long>(s->acc.all_samples()),
                     static_cast<unsigned long long>(s->acc.spike_samples()));
    }
}

}  // namespace nwii::runtime::spikesample
