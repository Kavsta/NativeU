// nxmpexit NWIIU_NX_EXIT_FAST (runtime/exit_fast.h): MP task ends without the big gate.
#include "runtime/exit_fast.h"
#include "runtime/machine.h"
#include "runtime/slice_inline.h"
#include "runtime/slice_probe.h"
#include "runtime/timed_park.h"

namespace nwii::runtime {

std::vector<Machine::SynchronousCallbacks>& Machine::current_sync_batches() {
    if (current_->sync_batches != nullptr) return *current_->sync_batches;
    // Under the gate: the first sync callback of this thread (the map changes only here, gated).
    auto& batches = synchronous_callbacks_[current_->address];
    if (exitfast::on()) current_->sync_batches = &batches;
    return batches;
}

void Machine::sched_enqueued(const Thread& t) {
    if (!exitfast::on()) return;
    for (uint32_t c = 0; c < 3; ++c) {
        if ((t.affinity & (1u << c)) == 0 || (t.pinned_core < 3 && t.pinned_core != c)) continue;
        if (watch_thread_[c] != 0 && t.priority < watch_prio_[c])
            core_gen_[c].fetch_add(1, std::memory_order_release);
    }
}

void Machine::note_direct_verdict() {
    const uint32_t c = current_core_;
    if (current_ == nullptr || c >= 3) return;
    if (watch_thread_[c] != current_->address || watch_prio_[c] != current_->priority) {
        // A new watched thread: the old one's cached verdict was kept against a different priority bar.
        watch_thread_[c] = current_->address;
        watch_prio_[c] = current_->priority;
        core_gen_[c].fetch_add(1, std::memory_order_release);
    }
    current_->xf_gen = core_gen_[c].load(std::memory_order_relaxed);
    current_->xf_core = c;
}

void Machine::mark_sync_fast() {
    if (!exitfast::on() || current_ == nullptr) return;
    auto& batches = current_sync_batches();
    if (batches.empty()) return;
    batches.back().fast = 1;
    if (exitfast::active_machine().load(std::memory_order_acquire) != this) {
        // Armed by the first MP step (under the gate); one machine at a time.
        exitfast::active_machine().store(this, std::memory_order_release);
        exitfast::return_pc().store(callback_return_address_, std::memory_order_release);
    }
}

void Machine::exit_fast_disarm() {
    void* self = this;
    if (exitfast::active_machine().compare_exchange_strong(self, nullptr)) exitfast::return_pc().store(0);
}

// Same steps as return_from_callback's sync branch + the SYNC_DIRECT resume, for a flagged MP batch, with the
// verdict taken from the cache (exit_fast.h). Runs without the gate on the calling host worker.
bool Machine::exit_fast(CPUContext& cpu) {
    if (!exitfast::on() || sliceinline::direct() == 0) return false;
    Thread* const self = current_;
    if (self == nullptr || &self->cpu != &cpu || host_ == nullptr || t_worker_cores_ == nullptr) return false;
    auto* const batches = self->sync_batches;
    if (batches == nullptr || batches->empty()) return false;
    auto& batch = batches->back();
    if (batch.fast == 0 || batch.calls.size() != 1) return false;
    if (borrowed_thread_.load(std::memory_order_acquire) == self->address) return false;
    const uint32_t core = current_core_;
    if (core >= 3 || self->xf_core != core) return false;
    if (self->xf_gen != core_gen_[core].load(std::memory_order_acquire) &&
        !exitfast::ignore_gen_for_test().load(std::memory_order_relaxed))
        return false;
    // nxtimedpark mpq (timed_park.h): the ungated step cannot wake a blocked MPWaitTaskQ waiter; on the way out it
    // hands the wake to the gate (drain_pending + kick) when a waiter is registered.
    struct Offgate {
        Machine* m;
        bool armed;
        ~Offgate() {
            if (armed && timedpark::offgate_done()) {
                timedpark::counters().mpq_defer.fetch_add(1, std::memory_order_relaxed);
                m->offgate_kick_workers();
            }
        }
    } offgate{this, timedpark::mpq()};
    if (offgate.armed) timedpark::offgate_begin();
    if (sliceprobe::on()) sliceprobe::note_exit_callback(sliceprobe::Cause::sync, batch.calls.front().first);
    batch.calls.pop_front();
    const uint32_t result = cpu.gpr[3];
    auto complete = std::move(batch.complete);
    restore_guest_context(cpu, std::move(batch.saved));  // nxreview24: keeps this dispatch's import_tls / direct
    batches->pop_back();
    if (complete) complete(cpu, result);  // the MP step: takes the MP queue lock itself
    sliceinline::counters().direct.fetch_add(1, std::memory_order_relaxed);
    exitfast::counters().fast.fetch_add(1, std::memory_order_relaxed);
    sliceprobe::t_exit_noted = false;  // as sync_direct_ok: the slice does not end here
    return true;
}

namespace exitfast {
bool try_fast_slow(CPUContext& cpu) {
    auto* const m = static_cast<Machine*>(active_machine().load(std::memory_order_acquire));
    return m != nullptr && m->exit_fast(cpu);
}
}  // namespace exitfast

}  // namespace nwii::runtime
