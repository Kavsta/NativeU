// fable-L2 NWIIU_NX_AUDIO_OFFLOAD: the offloaded AX mix against the stock mix, on synthetic voice sets.
//   lean   (same frame): guest memory after every AX stage, every voice's host state and the PCM are identical.
//   thread (delay D):    the voices (guest memory + host state) are identical frame by frame; the bus planes, the
//                        final-mix buffers and the PCM of frame n + D are those of the stock frame n.
// The frame driver issues the stages in Machine's order (begin, aux callbacks, final per device) and plays the
// guest: a stateful aux effect and a final-mix callback that edits the buffer.
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/state_archive.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <memory>
#include <random>
#include <span>
#include <string_view>
#include <vector>

namespace {
using nwii::runtime::CafeRuntime;
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::StopCategory;
namespace axoff = nwii::runtime::axoff;
using Stage = CafeRuntime::AudioCallbackStage;
using Pcm = std::array<int16_t, CafeRuntime::kAudioFrameSamples>;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kSamples = 0x10000000;      // 4 MiB of sample data
constexpr uint32_t kSampleBytes = 0x400000;
constexpr uint32_t kScratch = 0x10800000;      // API argument blocks
constexpr uint32_t kApi = 0xC0001000;
constexpr uint32_t kVoices = 0x01012000, kVoiceBytes = 96 * 0x58;
constexpr uint32_t kFinal = 0x0101D000, kFinalBytes = 0x2400;
constexpr uint32_t kAux = 0x01020000, kAuxBytes = 9 * 0x1000;
constexpr std::array<uint32_t, 2> kFinalData{0x0101D000, 0x0101E000};
constexpr std::array<uint32_t, 2> kChannels{6, 4};

enum Api : uint32_t {
    kAcquire, kOffsets, kDeviceMix, kVe, kState, kSrc, kAdpcm, kAdpcmLoop, kLoop, kType, kFree, kFinalCb,
    kAuxReturn, kInitParams, kUpsample, kLoopCount, kAuxCb, kApiCount
};
constexpr std::array<const char*, kApiCount> kApiNames{
    "AXAcquireVoiceEx", "AXSetVoiceOffsets", "AXSetVoiceDeviceMix", "AXSetVoiceVe", "AXSetVoiceState",
    "AXSetVoiceSrc", "AXSetVoiceAdpcm", "AXSetVoiceAdpcmLoop", "AXSetVoiceLoop", "AXSetVoiceType", "AXFreeVoice",
    "AXRegisterDeviceFinalMixCallback", "AXSetAuxReturnVolume", "AXInitWithParams", "AXSetDeviceUpsampleStage",
    "AXGetVoiceLoopCount", "AXRegisterAuxCallback"};

uint64_t fnv(std::span<const uint8_t> bytes, uint64_t hash = 0xCBF29CE484222325ull) {
    for (const uint8_t b : bytes) {
        hash ^= b;
        hash *= 0x100000001B3ull;
    }
    return hash;
}

// One guest-side action, replayed identically in every world.
struct Op {
    Api api{};
    std::array<uint32_t, 5> args{};        // 0xFFFFFF00 | n = the voice acquired n-th
    std::vector<uint8_t> block;            // bytes for the argument block (address in args[block_arg])
    int block_arg{-1};
};

struct AuxKey {
    uint32_t device, id, bus;
    uint32_t data() const { return kAux + ((device == 0 ? 0 : 1 + id) * 3 + bus) * 0x1000; }
};

struct World {
    ExecutionImage image;
    std::unique_ptr<CafeRuntime> cafe;
    std::unique_ptr<Executor> executor;
    CPUContext cpu;
    std::vector<uint32_t> voices;                      // by acquire order
    std::map<uint32_t, std::array<int32_t, 6>> aux_state;  // the guest effect's memory, per aux buffer
    // per frame
    std::vector<uint64_t> voice_hash, digest;
    std::vector<std::vector<uint64_t>> stages;
    std::vector<Pcm> pcm;

    World(axoff::Mode mode, uint32_t delay, std::span<const uint8_t> sample_data, bool verify = true) {
        image.memory.map(kReturn, 4, {true, false, true}, {reinterpret_cast<const uint8_t*>("\x48\0\0\0"), 4});
        image.memory.map(0x01000000, 0x20000, {true, true, false});
        image.memory.map(kSamples, kSampleBytes, {true, true, false});
        image.memory.map(kScratch, 0x1000, {true, true, false});
        image.memory.write_bytes(kSamples, sample_data, 0);
        for (uint32_t i = 0; i < kApiCount; ++i)
            image.imports.emplace(kApi + i * 4, nwii::runtime::ImportTarget{"snd_core", kApiNames[i]});
        cafe = std::make_unique<CafeRuntime>(image);
        cafe->set_audio_bulk(true);
        cafe->set_ax_offload(mode, delay, verify);
        executor = std::make_unique<Executor>(image);
        cafe->register_imports(*executor);
        cpu.lr = kReturn;
    }

    uint32_t call(Api api, std::initializer_list<uint32_t> arguments) {
        std::fill(cpu.gpr.begin() + 3, cpu.gpr.end(), 0);
        std::copy(arguments.begin(), arguments.end(), cpu.gpr.begin() + 3);
        cpu.pc = kApi + api * 4;
        const auto stop = executor->run(cpu, cpu.instruction_count + 1);
        if (stop.category != StopCategory::instruction_budget)
            std::fprintf(stderr, "AX call %s failed: %s\n", kApiNames[api], stop.reason.c_str());
        test::require(stop.category == StopCategory::instruction_budget, "AX call returns");
        return cpu.gpr[3];
    }

    void apply(const Op& op) {
        std::array<uint32_t, 5> args = op.args;
        for (uint32_t& a : args)
            if ((a & 0xFFFFFF00u) == 0xFFFFFF00u) a = voices.at(a & 0xFF);
        if (op.block_arg >= 0) {
            image.memory.write_bytes(kScratch, op.block, 0);
            args[static_cast<size_t>(op.block_arg)] = kScratch;
        }
        const uint32_t result = call(op.api, {args[0], args[1], args[2], args[3], args[4]});
        if (op.api == kAcquire) {
            test::require(result != 0, "voice acquired");
            voices.push_back(result);
        }
        if (op.api == kFree) voices.at(op.args[0] & 0xFF) = 0;
    }

    uint64_t region(uint32_t address, uint32_t size) {
        std::vector<uint8_t> bytes(size);
        image.memory.read_bytes(address, bytes, 0);
        return fnv(bytes);
    }
    uint64_t buffers() { return fnv(std::array<uint8_t, 1>{0}, region(kFinal, kFinalBytes) ^ (region(kAux, kAuxBytes) * 3)); }

    // The guest's aux effect: half the input plus a tail of the previous frame, in place (time-invariant).
    void guest_aux(const AuxKey& key) {
        auto& state = aux_state[key.data()];
        const uint32_t channels = image.memory.read32(key.data() + 0x20, 0);
        const uint32_t samples = image.memory.read32(key.data() + 0x24, 0);
        test::require(channels == kChannels[key.device] && (samples == 144 || samples == 96), "aux info block");
        for (uint32_t channel = 0; channel < channels; ++channel) {
            const uint32_t plane = image.memory.read32(key.data() + channel * 4, 0);
            int32_t last = 0;
            for (uint32_t i = 0; i < samples; ++i) {
                last = static_cast<int32_t>(image.memory.read32(plane + i * 4, 0));
                const int32_t out = last / 2 + state[channel] / 4 - static_cast<int32_t>(i % 3) * (last / 16);
                image.memory.write32(plane + i * 4, static_cast<uint32_t>(out), 0);
            }
            state[channel] = last;
        }
    }

    // The guest's final-mix callback: edits what the host is about to capture.
    void guest_final(uint32_t device) {
        const uint32_t base = kFinalData[device] + 0x100;
        for (uint32_t i = 0; i < 144; i += 3) {
            const int32_t v = static_cast<int32_t>(image.memory.read32(base + 576 + i * 4, 0));
            image.memory.write32(base + 576 + i * 4, static_cast<uint32_t>(-v), 0);
        }
        image.memory.write32(base + 3 * 576, 77, 0);
    }

    void frame(std::span<const AuxKey> aux, std::array<bool, 2> final_cb) {
        std::vector<uint64_t> hashes;
        cafe->begin_audio_callback(Stage::begin, 0);
        voice_hash.push_back(region(kVoices, kVoiceBytes));
        digest.push_back(cafe->ax_voice_digest(false));
        hashes.push_back(buffers());
        for (const AuxKey& key : aux) {
            cafe->begin_audio_callback(Stage::aux, key.data());
            guest_aux(key);
            cafe->end_audio_callback(Stage::aux, key.data());
            hashes.push_back(buffers());
        }
        for (uint32_t device = 0; device < 2; ++device) {
            cafe->begin_audio_callback(Stage::final, kFinalData[device]);
            // without a guest final-mix callback nothing can look at the buffer before capture clears it
            if (final_cb[device]) hashes.push_back(buffers());
            if (final_cb[device]) guest_final(device);
            cafe->end_audio_callback(Stage::final, kFinalData[device]);
            hashes.push_back(buffers());
        }
        stages.push_back(std::move(hashes));
        Pcm out{};
        test::require(cafe->pop_audio_frame(out), "one host frame per AX frame");
        pcm.push_back(out);
        test::require(!cafe->pop_audio_frame(out), "exactly one");
    }
};

void put16(std::vector<uint8_t>& block, size_t at, uint16_t value) {
    if (block.size() < at + 2) block.resize(at + 2);
    block[at] = static_cast<uint8_t>(value >> 8);
    block[at + 1] = static_cast<uint8_t>(value);
}
void put32(std::vector<uint8_t>& block, size_t at, uint32_t value) {
    put16(block, at, static_cast<uint16_t>(value >> 16));
    put16(block, at + 2, static_cast<uint16_t>(value));
}

struct Script {
    std::vector<std::vector<Op>> frames;  // ops before each AX frame
    uint32_t acquired{};
};

// A random but well-formed guest: voices of every format, ends and loop points that are hit, header-aligned
// ADPCM starts, SRC ratios from 0 to far above 1, volume and mix ramps on every device / bus, restarts, frees.
Script make_script(uint32_t seed, uint32_t frames, bool wild_ratio) {
    std::mt19937 rng(seed);
    const auto pick = [&](uint32_t lo, uint32_t hi) { return lo + static_cast<uint32_t>(rng() % (hi - lo + 1)); };
    Script script;
    script.frames.resize(frames);
    struct Live {
        uint32_t handle;
        bool playing;
    };
    std::vector<Live> live;
    const auto voice_ref = [](uint32_t n) { return 0xFFFFFF00u | n; };
    const auto offsets_op = [&](uint32_t n, std::vector<Op>& ops) {
        const uint32_t format = std::array<uint32_t, 3>{0x0A, 0x19, 0}[pick(0, 2)];
        const uint32_t data = kSamples + (pick(0, 0x7FFF) & ~1u) * 16;
        uint32_t start = pick(0, 400), length = pick(20, 2500);
        if (format == 0) {
            start = (start & ~0xFu) | pick(0, 15);          // header-aligned starts included
            if (pick(0, 3) == 0) start &= ~0xFu;
        }
        uint32_t end = start + length;
        if (format == 0 && (end & 0xF) < 2) end += 2;       // a reachable end nibble
        uint32_t loop = pick(start, end);
        // some loops land on a header (not with wild ratios: a loop that skips past the end never stops)
        if (format == 0 && (loop & 0xF) < 2 && (wild_ratio || pick(0, 2) != 0)) loop += 2;
        loop = std::min(loop, end);
        Op op;
        op.api = kOffsets;
        op.args = {voice_ref(n)};
        op.block_arg = 1;
        put16(op.block, 0, static_cast<uint16_t>(format));
        put16(op.block, 2, pick(0, 2) != 0);
        put32(op.block, 4, loop);
        put32(op.block, 8, end);
        put32(op.block, 12, start);
        put32(op.block, 16, data);
        ops.push_back(std::move(op));
    };
    const auto ve_op = [&](uint32_t n, std::vector<Op>& ops) {
        Op op;
        op.api = kVe;
        op.args = {voice_ref(n)};
        op.block_arg = 1;
        put16(op.block, 0, static_cast<uint16_t>(pick(0, 3) == 0 ? pick(0, 0xFFFF) : pick(0x2000, 0x9000)));
        put16(op.block, 2, static_cast<uint16_t>(static_cast<int16_t>(static_cast<int32_t>(pick(0, 1200)) - 600)));
        ops.push_back(std::move(op));
    };
    const auto src_op = [&](uint32_t n, std::vector<Op>& ops) {
        static constexpr std::array<uint32_t, 8> ratios{0x10000, 0x8000, 0x18000, 0xAAAA, 0x2ABCD, 0x10000, 0, 0x5555};
        uint32_t ratio = ratios[pick(0, 7)];
        if (pick(0, 5) == 0) ratio = pick(1, 0x3FFFF);
        if (wild_ratio && pick(0, 5) == 0)
            ratio = std::array<uint32_t, 3>{0x00FFFFFF, 0x80000001, 0xFFFFFFFF}[pick(0, 2)];
        Op op;
        op.api = kSrc;
        op.args = {voice_ref(n)};
        op.block_arg = 1;
        put32(op.block, 0, ratio);
        ops.push_back(std::move(op));
    };
    const auto mix_op = [&](uint32_t n, std::vector<Op>& ops) {
        const uint32_t device = pick(0, 3) == 0 ? 1 : 0, id = device == 1 ? pick(0, 1) : 0;
        Op op;
        op.api = kDeviceMix;
        op.args = {voice_ref(n), device, id};
        op.block_arg = 3;
        op.block.assign(kChannels[device] * 16, 0);
        const uint32_t routes = pick(1, 4);
        for (uint32_t r = 0; r < routes; ++r) {
            const uint32_t channel = pick(0, 2) != 0 ? pick(0, 1) : pick(0, kChannels[device] - 1);
            const uint32_t bus = pick(0, 2) != 0 ? 0 : pick(1, 3);
            put16(op.block, channel * 16 + bus * 4, static_cast<uint16_t>(pick(0, 5) == 0 ? 0 : pick(0x1000, 0xC000)));
            put16(op.block, channel * 16 + bus * 4 + 2,
                  static_cast<uint16_t>(static_cast<int16_t>(pick(0, 2) == 0 ? static_cast<int32_t>(pick(0, 900)) - 450 : 0)));
        }
        ops.push_back(std::move(op));
    };
    const auto adpcm_op = [&](uint32_t n, std::vector<Op>& ops) {
        Op op;
        op.api = kAdpcm;
        op.args = {voice_ref(n)};
        op.block_arg = 1;
        op.block.assign(0x28, 0);
        for (uint32_t i = 0; i < 16; ++i)
            put16(op.block, i * 2, static_cast<uint16_t>(static_cast<int16_t>(static_cast<int32_t>(pick(0, 4096)) - 2048)));
        put16(op.block, 0x22, static_cast<uint16_t>(pick(0, 0x7C)));
        put16(op.block, 0x24, static_cast<uint16_t>(pick(0, 0xFFFF)));
        put16(op.block, 0x26, static_cast<uint16_t>(pick(0, 0xFFFF)));
        ops.push_back(std::move(op));
        Op loop;
        loop.api = kAdpcmLoop;
        loop.args = {voice_ref(n)};
        loop.block_arg = 1;
        put16(loop.block, 0, static_cast<uint16_t>(pick(0, 0x7C)));
        put16(loop.block, 2, static_cast<uint16_t>(pick(0, 0xFFFF)));
        put16(loop.block, 4, static_cast<uint16_t>(pick(0, 0xFFFF)));
        ops.push_back(std::move(loop));
    };
    for (uint32_t frame = 0; frame < frames; ++frame) {
        auto& ops = script.frames[frame];
        const uint32_t playing = static_cast<uint32_t>(std::count_if(live.begin(), live.end(),
                                                                     [](const Live& l) { return l.playing; }));
        if (script.acquired < 200 && live.size() < 14 && (playing < 3 || pick(0, 3) == 0)) {
            const uint32_t n = script.acquired++;
            ops.push_back(Op{kAcquire, {31, 0, 0}, {}, -1});
            offsets_op(n, ops);
            adpcm_op(n, ops);
            ve_op(n, ops);
            src_op(n, ops);
            mix_op(n, ops);
            if (pick(0, 2) == 0) mix_op(n, ops);
            ops.push_back(Op{kType, {voice_ref(n), pick(0, 1)}, {}, -1});
            ops.push_back(Op{kState, {voice_ref(n), 1}, {}, -1});
            live.push_back({n, true});
        }
        for (size_t i = 0; i < live.size();) {
            const uint32_t n = live[i].handle;
            switch (pick(0, 39)) {
            case 0: ve_op(n, ops); break;
            case 1: src_op(n, ops); break;
            case 2: mix_op(n, ops); break;
            case 3:  // restart on new data, new ADPCM state
                offsets_op(n, ops);
                adpcm_op(n, ops);
                ops.push_back(Op{kState, {voice_ref(n), 1}, {}, -1});
                break;
            case 4: offsets_op(n, ops); break;  // retarget, history kept
            case 5: ops.push_back(Op{kState, {voice_ref(n), pick(0, 1)}, {}, -1}); break;
            case 6: ops.push_back(Op{kLoop, {voice_ref(n), pick(0, 1)}, {}, -1}); break;
            case 7: adpcm_op(n, ops); break;
            case 8:
                ops.push_back(Op{kFree, {voice_ref(n)}, {}, -1});
                live.erase(live.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            default: break;
            }
            ++i;
        }
    }
    return script;
}

std::vector<uint8_t> make_samples(uint32_t seed) {
    std::mt19937 rng(seed * 7919u + 1);
    std::vector<uint8_t> data(kSampleBytes);
    for (size_t i = 0; i < data.size(); i += 4) {
        const uint32_t v = rng();
        data[i] = static_cast<uint8_t>(v);
        data[i + 1] = static_cast<uint8_t>(v >> 8);
        data[i + 2] = static_cast<uint8_t>(v >> 16);
        data[i + 3] = static_cast<uint8_t>(v >> 24);
    }
    return data;
}

struct Setup {
    std::vector<AuxKey> aux;
    std::array<bool, 2> final_cb{};
    bool renderer32{};
    uint32_t upsample_stage{};
};

void prepare(World& w, const Setup& setup) {
    if (setup.renderer32) {
        w.image.memory.write32(kScratch + 0x800, 0, 0);  // renderer 0 = 32 kHz
        w.image.memory.write32(kScratch + 0x804, 0, 0);
        w.image.memory.write32(kScratch + 0x808, 0, 0);
        test::require(w.call(kInitParams, {kScratch + 0x800}) == 0, "AXInitWithParams");
        w.call(kUpsample, {0, setup.upsample_stage});
    }
    for (const AuxKey& key : setup.aux) {
        w.call(kAuxCb, {key.device, key.id, key.bus, kReturn, 0x1234});
        w.call(kAuxReturn, {key.device, key.id, key.bus, 0x6000u + key.bus * 0x1000});
    }
    for (uint32_t device = 0; device < 2; ++device)
        if (setup.final_cb[device]) w.call(kFinalCb, {device, kReturn});
}

struct Totals {
    uint64_t frames{}, nonzero_pcm{}, fast{}, slow{}, skipped{}, written{}, waits{};
};

Totals run_case(uint32_t seed, uint32_t frames, const Setup& setup, uint32_t delay, bool wild_ratio) {
    const auto samples = make_samples(seed);
    const Script script = make_script(seed, frames, wild_ratio);
    World stock(axoff::Mode::off, 0, samples);
    World lean(axoff::Mode::lean, 0, samples);
    World thread(axoff::Mode::thread, delay, samples);
    test::require(stock.cafe->ax_offload_mode() == axoff::Mode::off && lean.cafe->ax_offload_mode() == axoff::Mode::lean &&
                  thread.cafe->ax_offload_mode() == axoff::Mode::thread, "modes");
    for (World* w : {&stock, &lean, &thread}) prepare(*w, setup);
    Totals totals;
    for (uint32_t n = 0; n < frames; ++n) {
        for (World* w : {&stock, &lean, &thread}) {
            for (const Op& op : script.frames[n]) w->apply(op);
            w->frame(setup.aux, setup.final_cb);
        }
        const auto fail = [&](const char* what) {
            std::fprintf(stderr, "seed=%u frame=%u delay=%u: %s\n", seed, n, delay, what);
            test::require(false, what);
        };
        // lean: the stock frame, byte for byte
        if (lean.voice_hash[n] != stock.voice_hash[n]) fail("lean: AX voice blocks in guest memory");
        if (lean.cafe->ax_voice_digest(true) != stock.cafe->ax_voice_digest(true)) fail("lean: host voice state");
        if (lean.stages[n] != stock.stages[n]) fail("lean: final-mix / aux buffers after every stage");
        if (lean.pcm[n] != stock.pcm[n]) fail("lean: PCM");
        // thread: the voices move with the frame, the samples follow `delay` frames later
        if (thread.voice_hash[n] != stock.voice_hash[n]) fail("thread: AX voice blocks in guest memory");
        if (thread.digest[n] != stock.digest[n]) fail("thread: host voice state");
        if (n >= delay) {
            // (the first stock frame starts from never-written buffer headers; every later one has a predecessor)
            if (n > delay && thread.stages[n] != stock.stages[n - delay])
                fail("thread: buffers of frame n = stock frame n - delay");
            if (thread.pcm[n] != stock.pcm[n - delay]) fail("thread: PCM of frame n = stock frame n - delay");
        } else if (thread.pcm[n] != Pcm{}) {
            fail("thread: silence until the first mix arrives");
        }
        for (const int16_t s : stock.pcm[n]) totals.nonzero_pcm += s != 0;
        for (uint32_t v = 0; v < stock.voices.size(); ++v)
            if (stock.voices[v] != 0 &&
                (stock.call(kLoopCount, {stock.voices[v]}) != thread.call(kLoopCount, {thread.voices[v]}) ||
                stock.call(kLoopCount, {stock.voices[v]}) != lean.call(kLoopCount, {lean.voices[v]})))
                fail("loop counts");
    }
    thread.cafe->ax_offload_sync();
    test::require(thread.cafe->ax_voice_digest(true) == stock.cafe->ax_voice_digest(true),
                  "thread: after a sync the voices carry the stock ADPCM history");
    for (World* w : {&lean, &thread}) {
        const auto stats = w->cafe->ax_offload_stats();
        test::require(stats.frames == frames && stats.verify_failures == 0, "every skipped plane was zero in guest memory");
        totals.fast += stats.fast_voices;
        totals.slow += stats.slow_voices;
        totals.skipped += stats.planes_skipped;
        totals.written += stats.planes_written;
        totals.waits += stats.waits;
    }
    totals.frames = frames;
    return totals;
}

void fuzz() {
    const std::vector<AuxKey> tv_aux{{0, 0, 0}, {0, 0, 2}};
    const std::vector<AuxKey> all_aux{{0, 0, 0}, {0, 0, 1}, {0, 0, 2}, {1, 0, 0}, {1, 1, 2}};
    const std::array<Setup, 6> setups{{
        {{}, {false, false}, false, 0},
        {tv_aux, {false, false}, false, 0},
        {tv_aux, {true, false}, false, 0},
        {all_aux, {true, true}, false, 0},
        {tv_aux, {true, false}, true, 0},   // 32 kHz renderer, upsampled before the final mix
        {tv_aux, {false, false}, true, 1},  // 32 kHz renderer, 96-sample final mix
    }};
    Totals sum;
    uint32_t cases = 0;
    for (uint32_t seed = 1; seed <= 36; ++seed) {
        const Setup& setup = setups[seed % setups.size()];
        const uint32_t delay = std::array<uint32_t, 4>{2, 1, 5, 12}[seed % 4];
        const Totals t = run_case(seed, 140, setup, delay, false);
        sum.frames += t.frames;
        sum.nonzero_pcm += t.nonzero_pcm;
        sum.fast += t.fast;
        sum.slow += t.slow;
        sum.skipped += t.skipped;
        sum.written += t.written;
        sum.waits += t.waits;
        ++cases;
    }
    // SRC ratios far above 1 (thousands of loop passes per sample, 32-bit phase wrap): few frames, same checks
    for (uint32_t seed = 101; seed <= 104; ++seed) {
        const Totals t = run_case(seed, 6, setups[seed % setups.size()], 2, true);
        sum.frames += t.frames;
        sum.slow += t.slow;
        ++cases;
    }
    std::printf("fuzz: %u cases, %llu AX frames x3 worlds, nonzero PCM samples %llu, voice frames fast %llu / slow %llu, "
                "planes skipped %llu / written %llu, guest waits %llu\n",
                cases, static_cast<unsigned long long>(sum.frames), static_cast<unsigned long long>(sum.nonzero_pcm),
                static_cast<unsigned long long>(sum.fast), static_cast<unsigned long long>(sum.slow),
                static_cast<unsigned long long>(sum.skipped), static_cast<unsigned long long>(sum.written),
                static_cast<unsigned long long>(sum.waits));
    test::require(sum.nonzero_pcm > sum.frames * 20, "the voice sets are audible");
    test::require(sum.fast > 1000 && sum.slow > 100, "both the closed-form and the sample-by-sample advance ran");
    test::require(sum.skipped > sum.written, "most planes are silent and skipped");
}

// AXInit drops the mixes still in the pipeline: they belong to voices that no longer exist.
void reinit() {
    const auto samples = make_samples(5);
    const Script script = make_script(5, 60, false);
    constexpr uint32_t delay = 3, at = 30;
    World stock(axoff::Mode::off, 0, samples), thread(axoff::Mode::thread, delay, samples);
    const Setup setup{{}, {false, false}, false, 0};
    for (uint32_t n = 0; n < 60; ++n) {
        for (World* w : {&stock, &thread}) {
            if (n == at) {
                w->image.memory.write32(kScratch + 0x800, 1, 0);  // 48 kHz
                w->image.memory.write32(kScratch + 0x804, 0, 0);
                w->image.memory.write32(kScratch + 0x808, 0, 0);
                test::require(w->call(kInitParams, {kScratch + 0x800}) == 0, "AXInitWithParams");
                w->voices.clear();
            }
            // after the re-init the script's voice numbers restart: replay its first frames
            for (const Op& op : script.frames[n < at ? n : n - at]) w->apply(op);
            w->frame(setup.aux, setup.final_cb);
        }
        test::require(thread.voice_hash[n] == stock.voice_hash[n] && thread.digest[n] == stock.digest[n],
                      "re-init: voices stay in step");
        const bool empty = n < delay || (n >= at && n < at + delay);
        test::require(thread.pcm[n] == (empty ? Pcm{} : stock.pcm[n - delay]),
                      "re-init: old mixes are dropped, new ones arrive after the delay");
    }
    test::require(thread.cafe->ax_offload_stats().verify_failures == 0, "re-init: plane knowledge survives");
}

// revB: the savestate schema walk (every run boundary when states are on) must not drain the mixer pipeline; a
// save does, once. The walk changes no output either.
void schema_walk_no_sync() {
    const auto samples = make_samples(7);
    const Script script = make_script(7, 24, false);
    constexpr uint32_t delay = 2;
    World plain(axoff::Mode::thread, delay, samples), walked(axoff::Mode::thread, delay, samples);
    const Setup setup{{}, {false, false}, false, 0};
    for (uint32_t n = 0; n < 24; ++n) {
        for (World* w : {&plain, &walked}) {
            for (const Op& op : script.frames[n]) w->apply(op);
            w->frame(setup.aux, setup.final_cb);
        }
        nwii::runtime::state::Archive schema(nwii::runtime::state::Archive::SchemaTag{});
        walked.cafe->state_io(schema);
        test::require(walked.pcm[n] == plain.pcm[n] && walked.digest[n] == plain.digest[n],
                      "schema walk: output unchanged");
    }
    test::require(walked.cafe->ax_offload_stats().syncs == 0, "schema walk: no pipeline drain");
    nwii::runtime::state::Archive save;
    walked.cafe->state_io(save);
    test::require(walked.cafe->ax_offload_stats().syncs == 1, "a save drains the pipeline once");
}

// The verify word catches a guest that writes a plane the host believes is zero.
void verify_detects() {
    const auto samples = make_samples(9);
    World lean(axoff::Mode::lean, 0, samples, true);
    const Setup setup{{}, {false, false}, false, 0};
    lean.frame(setup.aux, setup.final_cb);
    lean.frame(setup.aux, setup.final_cb);
    test::require(lean.cafe->ax_offload_stats().verify_failures == 0, "silent frames verify");
    lean.image.memory.write32(kFinalData[1] + 0x100 + 5 * 576 + 40, 0x1234, 0);  // DRC plane, behind the host's back
    lean.frame(setup.aux, setup.final_cb);
    test::require(lean.cafe->ax_offload_stats().verify_failures != 0, "a foreign write to a skipped plane is reported");
}

// A voice that points at unmapped memory faults on the guest thread in every mode.
void fault() {
    const auto samples = make_samples(3);
    for (const axoff::Mode mode : {axoff::Mode::off, axoff::Mode::lean, axoff::Mode::thread}) {
        World w(mode, 2, samples);
        Op acquire{kAcquire, {31, 0, 0}, {}, -1};
        w.apply(acquire);
        Op offsets;
        offsets.api = kOffsets;
        offsets.args = {0xFFFFFF00u};
        offsets.block_arg = 1;
        put16(offsets.block, 0, 0x0A);
        put16(offsets.block, 2, 0);
        put32(offsets.block, 4, 0);
        put32(offsets.block, 8, 100000);
        put32(offsets.block, 12, 0);
        put32(offsets.block, 16, 0x7F000000);  // not mapped
        w.apply(offsets);
        Op mix;
        mix.api = kDeviceMix;
        mix.args = {0xFFFFFF00u, 0, 0};
        mix.block_arg = 3;
        mix.block.assign(6 * 16, 0);
        put16(mix.block, 0, 0x8000);
        w.apply(mix);
        w.apply(Op{kState, {0xFFFFFF00u, 1}, {}, -1});
        bool thrown = false;
        const Setup setup{{}, {false, false}, false, 0};
        for (uint32_t n = 0; n < 4 && !thrown; ++n) {
            try {
                w.frame(setup.aux, setup.final_cb);
            } catch (...) {
                thrown = true;
            }
        }
        test::require(thrown, "an unmapped sample read stops the guest in every mode");
    }
}

// --bench (not a ctest): host time per AX frame for a title-like load (4 looping ADPCM voices on TV left/right +
// Aux A, two TV aux callbacks that do nothing, no final-mix callback), guest-thread side and mixer side.
void bench() {
    const auto samples = make_samples(11);
    constexpr uint32_t kBenchFrames = 30000;
    for (const axoff::Mode mode : {axoff::Mode::off, axoff::Mode::lean, axoff::Mode::thread}) {
        World w(mode, 2, samples, false);
        const std::vector<AuxKey> aux{{0, 0, 0}, {0, 0, 2}};
        prepare(w, Setup{aux, {false, false}, false, 0});
        for (uint32_t n = 0; n < 4; ++n) {
            w.apply(Op{kAcquire, {31, 0, 0}, {}, -1});
            Op offsets;
            offsets.api = kOffsets;
            offsets.args = {0xFFFFFF00u | n};
            offsets.block_arg = 1;
            put16(offsets.block, 0, 0);
            put16(offsets.block, 2, 1);
            put32(offsets.block, 4, 2);
            put32(offsets.block, 8, 2 + 16 * 4000 + 7);
            put32(offsets.block, 12, 2);
            put32(offsets.block, 16, kSamples + n * 0x10000);
            w.apply(offsets);
            Op src;
            src.api = kSrc;
            src.args = {0xFFFFFF00u | n};
            src.block_arg = 1;
            put32(src.block, 0, 0xAAAB);
            w.apply(src);
            Op mix;
            mix.api = kDeviceMix;
            mix.args = {0xFFFFFF00u | n, 0, 0};
            mix.block_arg = 3;
            mix.block.assign(6 * 16, 0);
            put16(mix.block, 0, 0x2000);
            put16(mix.block, 16, 0x2000);
            put16(mix.block, 4, 0x1000);
            put16(mix.block, 16 + 4, 0x1000);
            w.apply(mix);
            w.apply(Op{kState, {0xFFFFFF00u | n, 1}, {}, -1});
        }
        Pcm out{};
        const auto t0 = std::chrono::steady_clock::now();
        for (uint32_t n = 0; n < kBenchFrames; ++n) {
            w.cafe->begin_audio_callback(Stage::begin, 0);
            for (const AuxKey& key : aux) {
                w.cafe->begin_audio_callback(Stage::aux, key.data());
                w.cafe->end_audio_callback(Stage::aux, key.data());
            }
            for (uint32_t device = 0; device < 2; ++device) {
                w.cafe->begin_audio_callback(Stage::final, kFinalData[device]);
                w.cafe->end_audio_callback(Stage::final, kFinalData[device]);
            }
            w.cafe->pop_audio_frame(out);
        }
        const double total_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        const auto stats = w.cafe->ax_offload_stats();
        const double mix_us = static_cast<double>(stats.mix_ns) / 1e3 / kBenchFrames;
        std::printf("bench mode=%-6s guest thread %.2f us/AX frame%s, mixer %.2f us/AX frame, waits %llu, planes written/f %.1f\n",
                    axoff::mode_name(mode), total_us / kBenchFrames - (mode == axoff::Mode::lean ? 0.0 : 0.0),
                    mode == axoff::Mode::lean ? " (mixer included)" : "", mix_us,
                    static_cast<unsigned long long>(stats.waits),
                    static_cast<double>(stats.planes_written) / kBenchFrames);
    }
}
}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "--bench") {
        bench();
        return 0;
    }
    fuzz();
    reinit();
    schema_walk_no_sync();
    verify_detects();
    fault();
    std::printf("ax_offload_test OK\n");
    return 0;
}
