// nxcbgate (2026-12-24): NWIIU_CB_UNGATED (runtime/cb_ungated.h). The AX stage work of a borrowed callback runs
// after the host worker drops the big gate, under the AX lock.
//   cb_ungated_test unit     word parsing, the cb_kind= line, the AX lock on/off
//   cb_ungated_test order    parallel scheduler, AX voice + aux / final-mix / frame / app callbacks: callbacks, their
//                            order, the samples they see, PCM, final-mix memory and voice state are identical with
//                            the word off / audio / all, stock mix and lean offload; the ungated worlds really
//                            deferred every stage (job count); generation change between pick and job = dropped
//   cb_ungated_test stress   three host workers: a guest thread on core 0 hammers AXSetVoice* (gated, AX lock)
//                            while the callbacks' stage work runs ungated on the other worker. Under a TSan build
//                            (NWIIU_TSAN=ON): no race.
//   cb_ungated_test direct   nxaudiodirect: NWIIU_AUDIO_DIRECT's scheduler point (CafeRuntime::audio_point) on the
//                            parallel scheduler: the AX frames are queued a few at a time by the point instead of all
//                            at once; callbacks, order, PCM and voice state equal the all-at-once reference, word off /
//                            audio / all; the point ran on one host worker only (the one serving Cafe core 0)
//   cb_ungated_test direct_stress   three workers, AXSetVoice* loop on core 0, ungated stage jobs, the scheduler point
//                            and a swap point (an HLE on main, Cafe core 1) both popping + queueing. TSan: no race.
//   cb_ungated_test direct_nogate   negative control: a host thread outside the gate pops the mixed frames while the
//                            machine runs. Under a TSan build the race on the frame ring must be reported.
//   cb_ungated_test axfree   nximports NWIIU_NX_AX_UNGATED: the reviewed voice calls without the gate: callbacks, PCM,
//                            final-mix memory and voice state equal the gated reference (cb off / audio)
//   cb_ungated_test axfree_stress   the AXSetVoice* loop off the gate against gated (cb off) and ungated stage work,
//                            and against the AUDIO_DIRECT points. TSan: no race.
//   cb_ungated_test axfree_nolock   negative control: cb off and the AX lock not forced on: TSan must report
//   cb_ungated_test stress_nolock   negative control: the same with the job's AX lock skipped (test hook). Under a
//                            TSan build the race on the voice table must be reported (ctest sanitizer control).
#undef NDEBUG
#include "runtime/ax_ungated.h"
#include "runtime/cafe_abi.h"
#include "runtime/cb_ungated.h"
#include "runtime/machine.h"
#include "runtime/sched_phase.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <mutex>
#include <set>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
using nwii::runtime::CafeRuntime;
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
namespace abi = nwii::runtime::abi;
namespace cb = nwii::runtime::cbungated;
namespace axoff = nwii::runtime::axoff;

constexpr uint32_t kCallback = 0x02000400;
constexpr uint32_t kLoop = 0x02000800;
constexpr uint32_t kAxLoop = 0x02000900;
constexpr uint32_t kApi = 0x02100000;  // AX imports (unmapped stubs, within bl range of the programs)
constexpr uint32_t kAudioRegister = kApi + 0x40;
constexpr uint32_t kData = 0x10001000, kOffsets = kData + 0x100, kMix = kData + 0x120, kSamples = kData + 0x1000;
constexpr uint32_t kFinalMix = 0x0101D000;
constexpr uint32_t kSwapLoop = 0x02000A00;  // nxaudiodirect: main calls the Swap HLE forever
constexpr uint32_t kSwap = kApi + 0x80;

void map_words(ExecutionImage& image, uint32_t address, std::vector<uint32_t> words) {
    words.resize((words.size() + 15) / 16 * 16, 0);  // 64-byte blocks (the callbacks are 0x40 apart)
    std::vector<uint8_t> bytes;
    for (const uint32_t w : words)
        for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(w >> s));
    image.memory.map(address, static_cast<uint32_t>(bytes.size()), {true, false, true}, bytes);
}

constexpr uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return op << 26 | rt << 21 | ra << 16 | (static_cast<uint32_t>(d) & 0xFFFF);
}
constexpr uint32_t addi(uint32_t rt, uint32_t ra, int32_t v) { return d_form(14, rt, ra, v); }
constexpr uint32_t mr(uint32_t ra, uint32_t rs) { return 31u << 26 | rs << 21 | ra << 16 | rs << 11 | 444u << 1; }
uint32_t bl(uint32_t from, uint32_t to) { return 18u << 26 | ((to - from) & 0x03FFFFFC) | 1; }
uint32_t b(uint32_t from, uint32_t to) { return 18u << 26 | ((to - from) & 0x03FFFFFC); }

const std::array<const char*, 10> kFunctions{
    "AXAcquireVoiceEx", "AXSetVoiceOffsets", "AXSetVoiceDeviceMix", "AXSetVoiceState",
    "AXRegisterAuxCallback", "AXSetAuxReturnVolume", "AXRegisterFrameCallback",
    "AXRegisterAppFrameCallback", "AXSetVoiceVe", "AXSetVoiceSrcRatio"};
uint32_t api(const char* name) {
    for (uint32_t i = 0; i < kFunctions.size(); ++i)
        if (std::strcmp(kFunctions[i], name) == 0) return kApi + i * 4;
    std::abort();
}

void set_cores(uint32_t cores) {
    setenv("NWIIU_GUEST_CORES", std::to_string(cores).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
}

// ---- unit ----
void test_unit() {
    test::require(cb::mode_from(nullptr) == cb::Mode::off && cb::mode_from("") == cb::Mode::off &&
                      cb::mode_from("0") == cb::Mode::off && cb::mode_from("x") == cb::Mode::off,
                  "word: unset / empty / 0 / junk = off");
    test::require(cb::mode_from("audio") == cb::Mode::audio && cb::mode_from("1") == cb::Mode::audio,
                  "word: audio / 1");
    test::require(cb::mode_from("all") == cb::Mode::all && cb::mode_from("2") == cb::Mode::all, "word: all / 2");
    test::require(cb::take_line(10, false).empty(), "cb_kind: nothing when the counter is not armed");
    cb::add(1, cb::kBegin, 2'000'000);
    cb::add(1, cb::kBegin, 2'000'000);
    cb::add(0, cb::kJob, 10'000'000);
    cb::g_slots[1].stale.fetch_add(5);
    const std::string line = cb::take_line(2, true);
    test::require(line.rfind(" cb_kind=c0:begin:0.000/0.0,", 0) == 0, "cb_kind: starts with slot c0 " + line);
    test::require(line.find("job:5.000/0.5,stale:0.0;c1:begin:2.000/1.0,aux:") != std::string::npos,
                  "cb_kind: per-frame ms and counts per slot " + line);
    test::require(line.find("stale:2.5;c2:") != std::string::npos, "cb_kind: stale per frame " + line);
    test::require(cb::take_line(2, true).find("begin:2.000") == std::string::npos, "cb_kind: reset after a line");
    test::require(CafeRuntime::prepare_audio_frame_works(kFinalMix) &&
                      !CafeRuntime::prepare_audio_frame_works(0) && !CafeRuntime::prepare_audio_frame_works(0x0101E000),
                  "legacy prepare path: the TV final-mix buffer only");
    // word off: a Machine's CafeRuntime keeps the AX lock off (default path = today's code)
    cb::mode() = cb::Mode::off;
    set_cores(1);
    {
        ExecutionImage image;
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        Machine machine(image);
        test::require(!machine.cafe_runtime().ax_lock(), "word off: AX lock off");
    }
    cb::mode() = cb::Mode::audio;
    {
        ExecutionImage image;
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        Machine machine(image);
        test::require(machine.cafe_runtime().ax_lock(), "word audio: AX lock on");
    }
    cb::mode() = cb::Mode::off;
    std::printf("unit: ok\n");
}

// ---- the AX scenario of machine_test's offload order test, on the parallel scheduler ----
struct World {
    struct Event {
        char kind;
        int32_t value;
        bool operator==(const Event&) const = default;
    };
    std::vector<Event> events;
    std::vector<std::array<int16_t, CafeRuntime::kAudioFrameSamples>> pcm;
    std::vector<uint8_t> final_mix;
    uint64_t voices{};
    uint64_t jobs{};
    uint64_t stale{};
};

struct Scenario {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    uint32_t voice{};
    static constexpr uint32_t aux_callback = kCallback, final_callback = kCallback + 0x40,
                              frame_callback = kCallback + 0x80, app_callback = kCallback + 0xC0;
    CPUContext cpu;

    uint32_t call(uint32_t address, std::initializer_list<uint32_t> args) {
        std::fill(cpu.gpr.begin() + 3, cpu.gpr.end(), 0);
        std::copy(args.begin(), args.end(), cpu.gpr.begin() + 3);
        cpu.pc = address;
        machine->executor().run(cpu, cpu.instruction_count + 1);
        return cpu.gpr[3];
    }

    // `ax_loop`: the core-0 default thread runs AXSetVoiceState / AXSetVoiceOffsets forever.
    // `ax_seq` > 0: instead, the core-0 thread makes that many rounds of voice calls, then spins (deterministic).
    void build(axoff::Mode offload, bool ax_loop, bool swap_loop = false, uint32_t ax_seq = 0) {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        map_words(image, kLoop, {0x48000000});
        if (swap_loop) map_words(image, kSwapLoop, {bl(kSwapLoop, kSwap), b(kSwapLoop + 4, kSwapLoop)});
        for (const uint32_t callback : {aux_callback, final_callback, frame_callback, app_callback})
            map_words(image, callback, {0x4E800020});
        if (ax_loop) {
            std::vector<uint32_t> w;
            const auto at = [&] { return kAxLoop + static_cast<uint32_t>(w.size()) * 4; };
            w.push_back(mr(3, 30));
            w.push_back(addi(4, 0, 1));
            w.push_back(bl(at(), api("AXSetVoiceState")));
            w.push_back(mr(3, 30));
            w.push_back(mr(4, 31));
            w.push_back(bl(at(), api("AXSetVoiceOffsets")));
            w.push_back(mr(3, 30));
            w.push_back(addi(4, 0, 0x4000));
            w.push_back(bl(at(), api("AXSetVoiceSrcRatio")));
            w.push_back(addi(29, 29, 1));
            w.push_back(b(at(), kAxLoop));
            map_words(image, kAxLoop, w);
        }
        if (ax_seq != 0) {
            std::vector<uint32_t> w;
            const auto at = [&] { return kAxLoop + static_cast<uint32_t>(w.size()) * 4; };
            const auto call2 = [&](const char* name, uint32_t r4_add) {
                w.push_back(mr(3, 30));
                w.push_back(addi(4, 31, static_cast<int32_t>(r4_add)));
                w.push_back(bl(at(), api(name)));
            };
            call2("AXSetVoiceOffsets", 0);      // kOffsets
            call2("AXSetVoiceVe", 0x200);       // a volume word that the loop rewrites
            w.push_back(mr(3, 30));
            w.push_back(addi(4, 0, 0));
            w.push_back(addi(5, 0, 0));
            w.push_back(addi(6, 31, 0x20));     // kMix
            w.push_back(bl(at(), api("AXSetVoiceDeviceMix")));
            w.push_back(mr(3, 30));
            w.push_back(addi(4, 0, 1));
            w.push_back(bl(at(), api("AXSetVoiceState")));
            w.push_back(d_form(44, 29, 31, 0x200));  // sth r29, 0x200(r31): the next round's volume
            w.push_back(addi(29, 29, 1));
            w.push_back(d_form(11, 0, 29, static_cast<int32_t>(ax_seq)));  // cmpwi r29, ax_seq
            w.push_back(16u << 26 | 12u << 21 | ((kAxLoop - at()) & 0xFFFCu));  // blt loop
            w.push_back(b(at(), at()));
            map_words(image, kAxLoop, w);
        }
        image.memory.map(kData, 0x8000, {true, true, false});
        image.memory.map(0x4FFE0000, 0x10000, {true, true, false});
        for (uint32_t i = 0; i < kFunctions.size(); ++i)
            image.imports.emplace(kApi + i * 4, nwii::runtime::ImportTarget{"sndcore2", kFunctions[i]});
        image.imports.emplace(kAudioRegister,
                              nwii::runtime::ImportTarget{"sndcore2", "AXRegisterDeviceFinalMixCallback"});
        image.imports.emplace(aux_callback, nwii::runtime::ImportTarget{"test", "Aux"});
        image.imports.emplace(final_callback, nwii::runtime::ImportTarget{"test", "Final"});
        image.imports.emplace(frame_callback, nwii::runtime::ImportTarget{"test", "Frame"});
        image.imports.emplace(app_callback, nwii::runtime::ImportTarget{"test", "App"});
        if (swap_loop) image.imports.emplace(kSwap, nwii::runtime::ImportTarget{"test", "Swap"});
        machine = std::make_unique<Machine>(image);
        auto& cafe = machine->cafe_runtime();
        cafe.set_audio_bulk(true);
        if (offload != axoff::Mode::off) cafe.set_ax_offload(offload, 2, true);
        cpu.lr = kLoop;
        for (uint32_t i = 0; i < 144 * 40; ++i)
            image.memory.write16(kSamples + i * 2, static_cast<uint16_t>((i / 144 + 1) * 100), 0);
        image.memory.write16(kOffsets, 0x0A, 0);
        image.memory.write32(kOffsets + 8, 144 * 40 - 1, 0);
        image.memory.write32(kOffsets + 0x10, kSamples, 0);
        image.memory.write16(kMix, 0x8000, 0);       // main
        image.memory.write16(kMix + 12, 0x8000, 0);  // Aux C
        voice = call(api("AXAcquireVoiceEx"), {31, 0, 0});
        call(api("AXSetVoiceOffsets"), {voice, kOffsets});
        call(api("AXSetVoiceDeviceMix"), {voice, 0, 0, kMix});
        call(api("AXSetVoiceState"), {voice, 1});
        call(api("AXRegisterAuxCallback"), {0, 0, 2, aux_callback, 0});
        call(api("AXSetAuxReturnVolume"), {0, 0, 2, 0x8000});
        call(api("AXRegisterFrameCallback"), {frame_callback});
        call(api("AXRegisterAppFrameCallback"), {app_callback});
        call(kAudioRegister, {0, final_callback});
        machine->clear_active_callback();
        auto& main = machine->main_context();
        main.pc = swap_loop ? kSwapLoop : kLoop;
        main.gpr[1] = 0x4FFF0000;
        if (ax_loop || ax_seq != 0) {
            const uint32_t t = abi::kDefaultThreadCore0;
            auto& c0 = machine->context(t);
            c0.pc = kAxLoop;
            c0.gpr[30] = voice;
            c0.gpr[31] = kOffsets;
            machine->set_thread_affinity(t, 1u);
            machine->resume_thread(t);
        }
    }
};

World run_order(cb::Mode mode, axoff::Mode offload) {
    constexpr uint32_t kFrames = 12;
    cb::mode() = mode;
    set_cores(2);
    const uint64_t jobs0 = cb::g_jobs.load(), stale0 = cb::g_stale.load();
    Scenario s;
    s.build(offload, false);
    auto& machine = *s.machine;
    auto& cafe = machine.cafe_runtime();
    test::require(machine.host_thread_count() == 2, "order: two host workers");
    test::require(cafe.ax_lock() == (mode != cb::Mode::off || nwii::runtime::axungated::enabled()),
                  "order: AX lock follows the words");
    World w;
    machine.executor().register_hle(s.frame_callback, [&](CPUContext&, GuestMemory& memory) {
        w.events.push_back({'F', static_cast<int32_t>(memory.read32(s.voice + 0x40, 0))});
        return HleAction::return_to_lr;
    });
    machine.executor().register_hle(s.app_callback, [&](CPUContext&, GuestMemory& memory) {
        w.events.push_back({'P', static_cast<int32_t>(memory.read32(s.voice + 0x40, 0))});
        return HleAction::return_to_lr;
    });
    machine.executor().register_hle(s.aux_callback, [&](CPUContext& callback, GuestMemory& memory) {
        const uint32_t channel = memory.read32(callback.gpr[3], 0);
        w.events.push_back({'A', static_cast<int32_t>(memory.read32(channel, 0))});
        for (uint32_t i = 0; i < 144; ++i)
            memory.write32(channel + i * 4, memory.read32(channel + i * 4, 0) * 2, 0);
        return HleAction::return_to_lr;
    });
    machine.executor().register_hle(s.final_callback, [&](CPUContext& callback, GuestMemory& memory) {
        w.events.push_back({'M', static_cast<int32_t>(memory.read32(callback.gpr[3] + 0x100, 0))});
        return HleAction::return_to_lr;
    });
    cafe.service_audio_frames(kFrames);
    const auto stop = machine.run(20000, 1);
    test::require(stop.category == StopCategory::instruction_budget, "order: the callbacks drain (" + stop.reason + ")");
    std::array<int16_t, CafeRuntime::kAudioFrameSamples> out{};
    while (cafe.pop_audio_frame(out)) w.pcm.push_back(out);
    w.final_mix.resize(0x2000);
    s.image.memory.read_bytes(kFinalMix, w.final_mix, 0);
    w.voices = cafe.ax_voice_digest(true);
    w.jobs = cb::g_jobs.load() - jobs0;
    w.stale = cb::g_stale.load() - stale0;
    cb::mode() = cb::Mode::off;
    return w;
}

void test_order() {
    for (const axoff::Mode offload : {axoff::Mode::off, axoff::Mode::lean}) {
        const World gated = run_order(cb::Mode::off, offload);
        test::require(gated.events.size() == 12 * 4 && gated.pcm.size() == 12,
                      "order: four callbacks and one host frame per AX frame (gated)");
        test::require(gated.jobs == 0, "order: word off defers nothing");
        for (const cb::Mode mode : {cb::Mode::audio, cb::Mode::all}) {
            const World u = run_order(mode, offload);
            const std::string what = std::string("order ") + cb::mode_name(mode) + " / " + axoff::mode_name(offload);
            test::require(u.events == gated.events, what + ": same callbacks, same order, same data seen");
            test::require(u.pcm == gated.pcm, what + ": same PCM");
            test::require(u.final_mix == gated.final_mix, what + ": same final-mix guest memory");
            test::require(u.voices == gated.voices, what + ": same voice host state (incl. ADPCM history)");
            // per AX frame: begin, aux, final TV, final DRC (the return thunk: no guest callback) = 4 stage jobs
            test::require(u.jobs == 12 * 4 && u.stale == 0, what + ": every stage deferred, none stale (" +
                                                               std::to_string(u.jobs) + ")");
            std::printf("%s: %zu callbacks, %zu PCM frames identical, %llu jobs ungated\n", what.c_str(),
                        u.events.size(), u.pcm.size(), static_cast<unsigned long long>(u.jobs));
        }
    }
}

// AXInit / AXQuit between the pick and the job: the job drops the stage work (as begin_callback drops a callback
// of an old generation) and leaves the AX state alone.
void test_generation() {
    cb::mode() = cb::Mode::audio;
    set_cores(2);
    Scenario s;
    s.build(axoff::Mode::lean, false);
    auto& cafe = s.machine->cafe_runtime();
    using Stage = CafeRuntime::AudioCallbackStage;
    const uint64_t before = cafe.ax_voice_digest(true);
    test::require(!cafe.begin_audio_callback_at(Stage::begin, 0, cafe.audio_generation() + 1),
                  "generation: a job of an old generation is dropped");
    test::require(cafe.ax_voice_digest(true) == before && cafe.ax_offload_stats().frames == 0,
                  "generation: a dropped job leaves the voices and the offload state alone");
    test::require(cafe.begin_audio_callback_at(Stage::begin, 0, cafe.audio_generation()),
                  "generation: a current job runs");
    test::require(cafe.ax_voice_digest(true) != before && cafe.ax_offload_stats().frames == 1,
                  "generation: a current job mixes one AX frame");
    test::require(!cafe.prepare_audio_frame_at(kFinalMix, cafe.audio_generation() + 1),
                  "generation: the legacy prepare job checks it too");
    cb::mode() = cb::Mode::off;
    std::printf("generation: ok\n");
}

// ---- stress: AX imports on core 0 against ungated stage work ----
void run_stress(bool skip_lock, uint32_t kFrames = 400, uint64_t budget = 4'000'000,
                cb::Mode mode = cb::Mode::audio) {
    cb::mode() = mode;
    set_cores(3);
    const uint64_t jobs0 = cb::g_jobs.load();
    Scenario s;
    s.build(axoff::Mode::lean, true);
    auto& machine = *s.machine;
    auto& cafe = machine.cafe_runtime();
    cafe.set_ax_lock_skip_in_job_for_test(skip_lock);
    std::atomic<uint32_t> callbacks{0};
    for (const uint32_t f : {s.frame_callback, s.app_callback, s.aux_callback, s.final_callback})
        machine.executor().register_hle(f, [&](CPUContext&, GuestMemory&) {
            callbacks.fetch_add(1, std::memory_order_relaxed);
            return HleAction::return_to_lr;
        });
    cafe.service_audio_frames(kFrames);
    const auto stop = machine.run(budget, 16);
    test::require(stop.category == StopCategory::instruction_budget, "stress: runs to the budget (" + stop.reason + ")");
    const uint64_t jobs = cb::g_jobs.load() - jobs0;
    const uint32_t loops = machine.context(abi::kDefaultThreadCore0).gpr[29];
    std::printf("stress%s: %u AX frames, %u callbacks, %llu ungated jobs, %u AXSetVoice* loops on core 0\n",
                skip_lock ? " (job without the AX lock)" : "", kFrames, callbacks.load(),
                static_cast<unsigned long long>(jobs), loops);
    test::require(callbacks.load() == kFrames * 4, "stress: every callback ran");
    test::require(jobs == (mode == cb::Mode::off ? 0 : kFrames * 4), "stress: every stage deferred (or none)");
    test::require(loops > 100, "stress: the import loop ran alongside");
    cb::mode() = cb::Mode::off;
}

// ---- nxaudiodirect: the AUDIO_DIRECT service point on the parallel scheduler ----
// The service the renderer installs (WiiURenderer::service_audio_direct), reduced to what touches shared state: pop
// every mixed frame (into `pcm`), then queue at most `cap` AX frames while fewer than `cap` are owed, up to `total`.
struct Point {
    CafeRuntime* cafe{};
    Machine* machine{};
    uint32_t cap{3};
    uint32_t total{};
    uint32_t queued{};
    uint64_t calls{};
    std::vector<std::array<int16_t, CafeRuntime::kAudioFrameSamples>> pcm;
    std::set<std::thread::id> threads;
    void service() {
        ++calls;
        threads.insert(std::this_thread::get_id());
        std::array<int16_t, CafeRuntime::kAudioFrameSamples> out{};
        while (cafe->pop_audio_frame(out)) pcm.push_back(out);
        if (cafe->audio_frames_pending() >= cap || queued >= total) return;
        const uint32_t n = std::min(cap, total - queued);
        cafe->service_audio_frames(n);
        queued += n;
    }
    static void fn(void* self, uint64_t) { static_cast<Point*>(self)->service(); }
};

World run_direct(cb::Mode mode, axoff::Mode offload, Point& point) {
    constexpr uint32_t kFrames = 12;
    cb::mode() = mode;
    set_cores(2);
    Scenario s;
    s.build(offload, false);
    auto& machine = *s.machine;
    auto& cafe = machine.cafe_runtime();
    test::require(machine.host_thread_count() == 2, "direct: two host workers");
    World w;
    machine.executor().register_hle(s.frame_callback, [&](CPUContext&, GuestMemory& memory) {
        w.events.push_back({'F', static_cast<int32_t>(memory.read32(s.voice + 0x40, 0))});
        return HleAction::return_to_lr;
    });
    machine.executor().register_hle(s.app_callback, [&](CPUContext&, GuestMemory& memory) {
        w.events.push_back({'P', static_cast<int32_t>(memory.read32(s.voice + 0x40, 0))});
        return HleAction::return_to_lr;
    });
    machine.executor().register_hle(s.aux_callback, [&](CPUContext& callback, GuestMemory& memory) {
        const uint32_t channel = memory.read32(callback.gpr[3], 0);
        w.events.push_back({'A', static_cast<int32_t>(memory.read32(channel, 0))});
        for (uint32_t i = 0; i < 144; ++i)
            memory.write32(channel + i * 4, memory.read32(channel + i * 4, 0) * 2, 0);
        return HleAction::return_to_lr;
    });
    machine.executor().register_hle(s.final_callback, [&](CPUContext& callback, GuestMemory& memory) {
        w.events.push_back({'M', static_cast<int32_t>(memory.read32(callback.gpr[3] + 0x100, 0))});
        return HleAction::return_to_lr;
    });
    point.cafe = &cafe;
    point.machine = &machine;
    point.total = kFrames;
    cafe.set_audio_point(&Point::fn, &point, 0);  // period 0: every round of the point's worker
    const auto stop = machine.run(200000, 1);
    test::require(stop.category == StopCategory::instruction_budget, "direct: runs to the budget (" + stop.reason + ")");
    cafe.set_audio_point(nullptr, nullptr, 0);
    std::array<int16_t, CafeRuntime::kAudioFrameSamples> out{};
    while (cafe.pop_audio_frame(out)) point.pcm.push_back(out);
    w.pcm = point.pcm;
    w.final_mix.resize(0x2000);
    s.image.memory.read_bytes(kFinalMix, w.final_mix, 0);
    w.voices = cafe.ax_voice_digest(true);
    cb::mode() = cb::Mode::off;
    return w;
}

void test_direct() {
    for (const axoff::Mode offload : {axoff::Mode::off, axoff::Mode::lean}) {
        const World ref = run_order(cb::Mode::off, offload);
        for (const cb::Mode mode : {cb::Mode::off, cb::Mode::audio, cb::Mode::all}) {
            Point point;
            const World d = run_direct(mode, offload, point);
            const std::string what = std::string("direct ") + cb::mode_name(mode) + " / " + axoff::mode_name(offload);
            test::require(point.queued == 12, what + ": the point queued every frame (" + std::to_string(point.queued) + ")");
            test::require(d.events == ref.events, what + ": same callbacks, same order, same data seen");
            test::require(d.pcm == ref.pcm, what + ": same PCM as all frames at once");
            test::require(d.final_mix == ref.final_mix, what + ": same final-mix guest memory");
            test::require(d.voices == ref.voices, what + ": same voice host state");
            test::require(point.threads.size() == 1, what + ": the point ran on one host worker only");
            test::require(point.threads.count(std::this_thread::get_id()) == 0, what + ": not on the test's thread");
            std::printf("%s: %llu points, %zu PCM frames identical\n", what.c_str(),
                        static_cast<unsigned long long>(point.calls), d.pcm.size());
        }
    }
}

// three workers: AXSetVoice* on core 0, ungated stage jobs, the scheduler point (Cafe core 0 worker) and a swap
// point (an HLE on main = Cafe core 1 worker) on two host threads. nogate: a foreign thread pops outside the gate.
void run_direct_stress(bool nogate) {
    cb::mode() = cb::Mode::audio;
    set_cores(3);
    Scenario s;
    s.build(axoff::Mode::lean, true, true);
    auto& machine = *s.machine;
    auto& cafe = machine.cafe_runtime();
    test::require(machine.host_thread_count() == 3, "direct stress: three host workers");
    std::atomic<uint32_t> callbacks{0};
    for (const uint32_t f : {s.frame_callback, s.app_callback, s.aux_callback, s.final_callback})
        machine.executor().register_hle(f, [&](CPUContext&, GuestMemory&) {
            callbacks.fetch_add(1, std::memory_order_relaxed);
            return HleAction::return_to_lr;
        });
    Point point;
    point.cafe = &cafe;
    point.machine = &machine;
    point.cap = 6;
    point.total = 300;
    uint64_t swaps = 0;
    machine.executor().register_hle(kSwap, [&](CPUContext&, GuestMemory&) {
        ++swaps;
        cafe.note_audio_point(0);
        point.service();  // the swap point: same service, main's worker
        return HleAction::return_to_lr;
    });
    cafe.set_audio_point(&Point::fn, &point, 0);
    std::atomic<bool> done{false};
    std::thread foreign;
    if (nogate)
        foreign = std::thread([&] {
            std::array<int16_t, CafeRuntime::kAudioFrameSamples> out{};
            while (!done.load(std::memory_order_relaxed)) cafe.pop_audio_frame(out);
        });
    const auto stop = machine.run(4'000'000, 16);
    done = true;
    if (foreign.joinable()) foreign.join();
    cafe.set_audio_point(nullptr, nullptr, 0);
    test::require(stop.category == StopCategory::instruction_budget, "direct stress: runs to the budget (" + stop.reason + ")");
    const uint32_t loops = machine.context(abi::kDefaultThreadCore0).gpr[29];
    std::printf("direct_stress%s: %u AX frames queued, %u callbacks, %zu PCM, %llu points from %zu host threads, %llu swaps, %u AXSetVoice* loops\n",
                nogate ? " (foreign pop outside the gate)" : "", point.queued, callbacks.load(), point.pcm.size(),
                static_cast<unsigned long long>(point.calls), point.threads.size(),
                static_cast<unsigned long long>(swaps), loops);
    if (!nogate) {
        test::require(point.queued == 300, "direct stress: every frame queued");
        test::require(point.pcm.size() >= 290, "direct stress: the mixed frames reached the points");
        test::require(point.threads.size() == 2, "direct stress: two producers (Cafe core 0 worker + main's swap)");
        test::require(swaps > 10 && loops > 100, "direct stress: swaps and the import loop ran alongside");
    }
    cb::mode() = cb::Mode::off;
}

}  // namespace

// ---- nximports: NWIIU_NX_AX_UNGATED ----
namespace axfree = nwii::runtime::axungated;

// Voice calls made by guest code on core 0 under the parallel scheduler, then 12 AX frames: PCM, voice host state and
// the voice's guest block are what the word produces or not.
struct Seq {
    World world;
    std::vector<uint8_t> voice_block;
    uint32_t rounds{};
    uint64_t free_calls{};
};
Seq run_seq(cb::Mode mode, axoff::Mode offload) {
    constexpr uint32_t kRounds = 64;
    cb::mode() = mode;
    set_cores(2);
    const uint64_t before = axfree::calls().load();
    Scenario s;
    s.build(offload, false, false, kRounds);
    auto& machine = *s.machine;
    auto& cafe = machine.cafe_runtime();
    for (const uint32_t f : {s.frame_callback, s.app_callback, s.aux_callback, s.final_callback})
        machine.executor().register_hle(f, [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    Seq r;
    auto stop = machine.run(20000, 1);
    test::require(stop.category == StopCategory::instruction_budget, "seq: the calls run (" + stop.reason + ")");
    r.rounds = machine.context(abi::kDefaultThreadCore0).gpr[29];
    cafe.service_audio_frames(12);
    stop = machine.run(20000, 1);
    test::require(stop.category == StopCategory::instruction_budget, "seq: the frames drain (" + stop.reason + ")");
    std::array<int16_t, CafeRuntime::kAudioFrameSamples> out{};
    while (cafe.pop_audio_frame(out)) r.world.pcm.push_back(out);
    r.world.voices = cafe.ax_voice_digest(true);
    r.voice_block.resize(0x60);
    s.image.memory.read_bytes(s.voice, r.voice_block, 0);
    r.free_calls = axfree::calls().load() - before;
    test::require(r.rounds == kRounds, "seq: every round ran (" + std::to_string(r.rounds) + ")");
    cb::mode() = cb::Mode::off;
    return r;
}

void test_axfree() {
    for (const axoff::Mode offload : {axoff::Mode::off, axoff::Mode::lean}) {
        axfree::set_override(0);
        const World gated = run_order(cb::Mode::off, offload);
        const Seq seq = run_seq(cb::Mode::off, offload);
        test::require(seq.free_calls == 0 && seq.world.pcm.size() == 12, "seq reference: all gated, 12 frames");
        axfree::set_override(1);
        for (const cb::Mode mode : {cb::Mode::off, cb::Mode::audio}) {
            const std::string what = std::string("axfree ") + cb::mode_name(mode) + " / " + axoff::mode_name(offload);
            const World u = run_order(mode, offload);
            test::require(u.events == gated.events, what + ": same callbacks, same order, same data seen");
            test::require(u.pcm == gated.pcm, what + ": same PCM");
            test::require(u.final_mix == gated.final_mix, what + ": same final-mix guest memory");
            test::require(u.voices == gated.voices, what + ": same voice host state");
            const Seq q = run_seq(mode, offload);
            test::require(q.free_calls >= 64 * 4, what + ": voice calls ran without the gate (" +
                                                      std::to_string(q.free_calls) + ")");
            test::require(q.world.pcm == seq.world.pcm, what + ": seq same PCM");
            test::require(q.world.voices == seq.world.voices, what + ": seq same voice host state");
            test::require(q.voice_block == seq.voice_block, what + ": seq same guest voice block");
            std::printf("%s: identical (%llu calls off the gate)\n", what.c_str(),
                        static_cast<unsigned long long>(q.free_calls));
        }
    }
    axfree::set_override(-1);
}

void run_axfree_stress() {
    axfree::set_override(1);
    for (const cb::Mode mode : {cb::Mode::off, cb::Mode::audio}) {
        const uint64_t before = axfree::calls().load();
        run_stress(false, 400, 4'000'000, mode);
        test::require(axfree::calls().load() - before > 300, "axfree stress: the loop ran off the gate");
    }
    run_direct_stress(false);
    axfree::set_override(-1);
}

void run_axfree_nolock() {
    axfree::set_override(1);
    axfree::no_lock_for_test().store(true);
    for (int attempt = 0; attempt < 3; ++attempt) run_stress(false, 400, 4'000'000, cb::Mode::off);
    axfree::no_lock_for_test().store(false);
    axfree::set_override(-1);
}

int main(int argc, char** argv) {
    unsetenv("NWIIU_NX_AUDIO_OFFLOAD");
    unsetenv("NWIIU_CB_UNGATED");
    unsetenv("NWIIU_NX_AX_UNGATED");
    const std::string what = argc > 1 ? argv[1] : "all";
    if (what == "unit" || what == "all") test_unit();
    if (what == "order" || what == "all") {
        test_order();
        test_generation();
    }
    if (what == "stress" || what == "all") run_stress(false);
    if (what == "direct" || what == "all") test_direct();
    if (what == "direct_stress" || what == "all") run_direct_stress(false);
    if (what == "axfree" || what == "all") test_axfree();
    if (what == "axfree_stress" || what == "all") run_axfree_stress();
    if (what == "axfree_nolock") run_axfree_nolock();
    if (what == "direct_nogate")
        for (int attempt = 0; attempt < 3; ++attempt) run_direct_stress(true);
    // nxtsantri: three tries (TSan stops at the first report): on a loaded box one run now and then had the
    // scheduler's own locks order the unlocked stage work after the AX imports, and the control raced unseen.
    if (what == "stress_nolock")
        for (int attempt = 0; attempt < 3; ++attempt) run_stress(true);
    // a ~3 s run for the census lines (GATE-COST / nxgate every 2 s): not in ctest
    if (what == "stress_long") run_stress(false, 6000, 60'000'000);
    return 0;
}
