// asa-gcctx (os_context_publish.h): a thread that stops running has its registers in its guest OSContext, as Cafe OS
// leaves them, so guest code that inspects another thread (Mono's Boehm GC: context.gpr[] as roots, the stack scanned
// from context.gpr[1]) sees where that thread really is. Synthetic guest code only.
//
//   os_context_publish_test unit     publish(): every field at the Cafe OSContext offsets, other fields untouched
//   os_context_publish_test suspend <cores>  a thread suspends itself (OSSuspendThread) with <cores> = 1 (cooperative) or 3 (host
//                                    worker threads): its OSContext then holds its lowered r1, non-volatile GPRs, LR,
//                                    CTR, CR, the resume pc, FPRs / paired singles and GQRs; NWIIU_OSCONTEXT=0 keeps
//                                    the creation values (the old behaviour: r1 = the stack top)
//   os_context_publish_test callback <cores>  a queued callback borrowing the thread does not overwrite its OSContext
//   os_context_publish_test quantum <cores>  a thread preempted at a quantum end (spinning, never calls the OS) has its live
//                                    registers published too (cooperative + host workers)
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/machine.h"
#include "runtime/os_context_publish.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
namespace abi = nwii::runtime::abi;
namespace oscontext = nwii::runtime::oscontext;
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Machine;

constexpr uint32_t kCode = 0x02000000;
constexpr uint32_t kSuspend = 0xC0001000;  // coreinit::OSSuspendThread import
constexpr uint32_t kCallback = kCode + 0x800;

constexpr uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return op << 26 | rt << 21 | ra << 16 | (static_cast<uint32_t>(d) & 0xFFFF);
}
constexpr uint32_t li(uint32_t rt, int32_t v) { return d_form(14, rt, 0, v); }
constexpr uint32_t addi(uint32_t rt, uint32_t ra, int32_t v) { return d_form(14, rt, ra, v); }
constexpr uint32_t lis(uint32_t rt, int32_t v) { return d_form(15, rt, 0, v); }
constexpr uint32_t ori(uint32_t ra, uint32_t rs, uint32_t v) { return 24u << 26 | rs << 21 | ra << 16 | (v & 0xFFFF); }
constexpr uint32_t cmpwi(uint32_t crf, uint32_t ra, int32_t v) {
    return 11u << 26 | crf << 23 | ra << 16 | (static_cast<uint32_t>(v) & 0xFFFF);
}
constexpr uint32_t mtctr(uint32_t rs) { return 0x7C0903A6u | rs << 21; }
constexpr uint32_t kBctrl = 0x4E800421u;
constexpr uint32_t kSelfLoop = 0x48000000u;

// r20..r31 = distinctive values, r1 -= 0x180, cr2 = (r20 > 5): GT; then either OSSuspendThread(r3) or spin.
std::vector<uint32_t> body(bool suspend) {
    std::vector<uint32_t> w;
    w.push_back(addi(1, 1, -0x180));
    for (uint32_t r = 20; r < 32; ++r) {
        w.push_back(lis(r, static_cast<int32_t>(0x1000 + r)));
        w.push_back(ori(r, r, 0xA000 + r));
    }
    w.push_back(cmpwi(2, 20, 5));
    if (suspend) {
        w.push_back(lis(12, static_cast<int16_t>(kSuspend >> 16)));
        w.push_back(ori(12, 12, kSuspend & 0xFFFF));
        w.push_back(mtctr(12));
        w.push_back(kBctrl);  // OSSuspendThread(r3 = this thread); resumes at the next word
    }
    w.push_back(kSelfLoop);
    return w;
}

ExecutionImage make_image(const std::vector<uint32_t>& words) {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    std::vector<uint8_t> bytes;
    for (const uint32_t v : words)
        for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(v >> s));
    bytes.resize(0x900, 0);
    // kCallback: r20 = 0xDEAD, r1 -= 0x40, spin (a queued callback that is still running when run() returns)
    const uint32_t cb[] = {li(20, 0xDEA), addi(1, 1, -0x40), kSelfLoop};
    for (size_t i = 0; i < 3; ++i)
        for (int k = 0; k < 4; ++k) bytes[0x800 + i * 4 + k] = static_cast<uint8_t>(cb[i] >> (24 - 8 * k));
    image.memory.map(kCode, static_cast<uint32_t>(bytes.size()), {true, false, true}, bytes);
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    image.imports.emplace(kSuspend, nwii::runtime::ImportTarget{"coreinit", "OSSuspendThread"});
    return image;
}

void set_mode(uint32_t cores, const char* publish) {
    setenv("NWIIU_GUEST_CORES", std::to_string(cores).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
    if (publish == nullptr) unsetenv("NWIIU_OSCONTEXT");
    else setenv("NWIIU_OSCONTEXT", publish, 1);
}

uint32_t ctx32(ExecutionImage& image, uint32_t thread, uint32_t offset) { return image.memory.read32(thread + offset, 0); }
uint64_t ctx64(ExecutionImage& image, uint32_t thread, uint32_t offset) { return image.memory.read64(thread + offset, 0); }

constexpr uint64_t kF5 = 0x400921FB54442D18ULL;   // pi, paired-single slot 0
constexpr uint64_t kPs5 = 0x4005BF0A8B145769ULL;  // e, slot 1
constexpr uint32_t kGqr7 = 0x00070007u;

// One run of the body: suspend = OSSuspendThread(self) arm, else the spin arm (preempted at a quantum end).
// Returns the failures (0 = pass) so one arm can be expected to fail (publish off).
int run_arm(bool suspend, uint32_t cores, const char* publish, bool expect_published) {
    set_mode(cores, publish);
    const auto words = body(suspend);
    auto image = make_image(words);
    Machine machine(image);
    const uint32_t thread = machine.main_thread_address();
    auto& cpu = machine.main_context();
    const uint32_t r1_initial = cpu.gpr[1];
    const uint32_t ctx_r1_before = ctx32(image, thread, abi::kOsContextGprOffset + 4);
    cpu.running = true;
    cpu.pc = kCode;
    cpu.gpr[3] = thread;
    cpu.fpr[5][0] = kF5;
    cpu.fpr[5][1] = kPs5;
    cpu.gqr[7] = kGqr7;
    const uint32_t resume_pc = kCode + static_cast<uint32_t>(words.size() - 1) * 4;  // the word after bctrl
    // Suspend arm: the thread stops at its import; nothing else is runnable (the run reports that). Spin arm: a
    // budget of several quanta, so the thread is preempted (requeued) at least once.
    machine.run(suspend ? 4000 : 20000, 1000);

    int fails = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            ++fails;
            if (expect_published)
                std::fprintf(stderr, "FAIL [%s cores=%u] %s\n", suspend ? "suspend" : "quantum", cores, what);
        }
    };
    const uint32_t ctx_r1 = ctx32(image, thread, abi::kOsContextGprOffset + 4);
    if (!expect_published) {
        test::require(ctx_r1 == ctx_r1_before, "publish off: OSContext r1 keeps its creation value");
        test::require(ctx32(image, thread, abi::kOsContextGprOffset + 20 * 4) == 0,
                      "publish off: OSContext r20 untouched");
        return 0;
    }
    check(ctx_r1 == r1_initial - 0x180 && ctx_r1 == cpu.gpr[1], "r1 = the lowered stack pointer");
    check(ctx_r1 != ctx_r1_before, "r1 moved from the creation value");
    for (uint32_t r = 20; r < 32; ++r)
        check(ctx32(image, thread, abi::kOsContextGprOffset + r * 4) == ((0x1000u + r) << 16 | (0xA000u + r)),
              "r20..r31");
    check(ctx32(image, thread, abi::kOsContextGprOffset + 3 * 4) == cpu.gpr[3], "r3");
    check(((ctx32(image, thread, oscontext::kCrOffset) >> 20) & 0xF) == 0x4, "cr2 = GT");
    check(ctx32(image, thread, oscontext::kCrOffset) == oscontext::pack_cr(cpu), "cr");
    check(ctx64(image, thread, oscontext::kFprOffset + 5 * 8) == kF5, "f5 slot 0");
    check(ctx64(image, thread, oscontext::kPsfOffset + 5 * 8) == kPs5, "f5 slot 1 (psf)");
    check(ctx32(image, thread, abi::kOsContextGqrOffset + 7 * 4) == kGqr7, "gqr7");
    check(ctx32(image, thread, abi::kOsContextGqrOffset + 2 * 4) == 0x40004, "gqr2 kept");
    check(ctx64(image, thread, abi::kOsContextTagOffset) == abi::kOsContextTag, "tag kept");
    if (suspend) {
        check(image.memory.read32(thread + abi::kOsThreadSuspendOffset, 0) == 1, "thread suspended (count 1)");
        check(ctx32(image, thread, abi::kOsContextSrr0Offset) == resume_pc, "srr0 = the resume pc");
        check(ctx32(image, thread, abi::kOsContextLrOffset) == resume_pc, "lr = the return address");
        check(ctx32(image, thread, oscontext::kCtrOffset) == kSuspend, "ctr");
    } else {
        check(ctx32(image, thread, abi::kOsContextSrr0Offset) == resume_pc, "srr0 = the spin loop");
    }
    return fails;
}

int unit() {
    ExecutionImage image;
    constexpr uint32_t kThread = 0x10000000;
    image.memory.map(kThread, 0x1000, {true, true, false});
    for (uint32_t o = 0; o < abi::kOsThreadSize; o += 4) image.memory.write32(kThread + o, 0xEEEEEEEEu, 0);
    CPUContext cpu;
    for (uint32_t i = 0; i < 32; ++i) {
        cpu.gpr[i] = 0x11110000u + i;
        cpu.fpr[i][0] = 0x3FF0000000000000ULL + i;
        cpu.fpr[i][1] = 0x4000000000000000ULL + i;
    }
    for (uint32_t i = 0; i < 8; ++i) {
        cpu.cr[i] = static_cast<uint8_t>(i + 1);
        cpu.gqr[i] = 0x00010001u * i;
    }
    cpu.lr = 0x02001234;
    cpu.ctr = 0x55;
    cpu.xer = 0x20000000;
    cpu.pc = 0x02005678;
    cpu.fpscr = 0x4;
    oscontext::publish(image.memory, kThread, cpu);
    auto& m = image.memory;
    for (uint32_t i = 0; i < 32; ++i) {
        test::require(m.read32(kThread + 0x08 + i * 4, 0) == 0x11110000u + i, "gpr at 0x08");
        test::require(m.read64(kThread + 0xB8 + i * 8, 0) == 0x3FF0000000000000ULL + i, "fpr at 0xB8");
        test::require(m.read64(kThread + 0x1E0 + i * 8, 0) == 0x4000000000000000ULL + i, "psf at 0x1E0");
    }
    test::require(m.read32(kThread + 0x88, 0) == 0x12345678u, "cr at 0x88 (cr0 = top nibble)");
    test::require(m.read32(kThread + 0x8C, 0) == 0x02001234u, "lr at 0x8C");
    test::require(m.read32(kThread + 0x90, 0) == 0x55u, "ctr at 0x90");
    test::require(m.read32(kThread + 0x94, 0) == 0x20000000u, "xer at 0x94");
    test::require(m.read32(kThread + 0x98, 0) == 0x02005678u, "srr0 at 0x98");
    test::require(m.read32(kThread + 0xB4, 0) == 0x4u, "fpscr at 0xB4");
    for (uint32_t i = 0; i < 8; ++i) test::require(m.read32(kThread + 0x1BC + i * 4, 0) == 0x00010001u * i, "gqr");
    // Untouched: tag, srr1, dsisr/dar, the gap before fpscr, pir, time fields, attr, the OSThread part.
    for (const uint32_t o : {0x00u, 0x04u, 0x9Cu, 0xA0u, 0xA4u, 0xA8u, 0xB0u, 0x1B8u, 0x1DCu, 0x2E0u, 0x300u, 0x304u,
                             0x31Cu, abi::kOsThreadTagOffset, abi::kOsThreadSuspendOffset})
        test::require(m.read32(kThread + o, 0) == 0xEEEEEEEEu, "field outside the published set untouched");
    test::require(m.read32(kThread + abi::kOsThreadSize, 0) == 0, "nothing written past the OSThread");
    // asa-mac-swhdcpu: a SWHD-tier thread publishes r1 = 0 (whole-stack GC scan), every other field as publish().
    for (uint32_t o = 0; o < abi::kOsThreadSize; o += 4) image.memory.write32(kThread + o, 0xEEEEEEEEu, 0);
    oscontext::publish_swhd(image.memory, kThread, cpu);
    test::require(m.read32(kThread + 0x08 + 4, 0) == 0, "swhd: r1 published as 0");
    test::require(cpu.gpr[1] == 0x11110001u, "swhd: the thread's own r1 is unchanged");
    for (uint32_t i = 0; i < 32; ++i)
        if (i != 1) test::require(m.read32(kThread + 0x08 + i * 4, 0) == 0x11110000u + i, "swhd: other gprs");
    test::require(m.read32(kThread + 0x8C, 0) == 0x02001234u && m.read32(kThread + 0x98, 0) == 0x02005678u,
                  "swhd: lr / srr0");
    test::require(m.read64(kThread + 0xB8 + 31 * 8, 0) == 0x3FF0000000000000ULL + 31, "swhd: fprs");
    test::require(m.read32(kThread + 0x00, 0) == 0xEEEEEEEEu, "swhd: tag untouched");
    oscontext::publish_thread(image.memory, kThread, cpu, false);
    test::require(m.read32(kThread + 0x08 + 4, 0) == 0x11110001u, "publish_thread(no tier): r1 as it is");
    oscontext::publish_thread(image.memory, kThread, cpu, true);
    test::require(m.read32(kThread + 0x08 + 4, 0) == 0, "publish_thread(tier): r1 = 0");
    // The env word: on unless "0".
    unsetenv("NWIIU_OSCONTEXT");
    test::require(oscontext::enabled_from_env(), "default on");
    setenv("NWIIU_OSCONTEXT", "0", 1);
    test::require(!oscontext::enabled_from_env(), "0 = off");
    setenv("NWIIU_OSCONTEXT", "1", 1);
    test::require(oscontext::enabled_from_env(), "1 = on");
    unsetenv("NWIIU_OSCONTEXT");
    return 0;
}

// A queued callback borrows the (spinning) thread and is still running when run() returns: the thread's OSContext
// keeps the thread's own registers (published before the callback), not the callback's (r20 = 0xDEA).
int callback_arm(uint32_t cores) {
    set_mode(cores, nullptr);
    auto image = make_image(body(false));
    Machine machine(image);
    const uint32_t thread = machine.main_thread_address();
    auto& cpu = machine.main_context();
    cpu.running = true;
    cpu.pc = kCode;
    machine.run(20000, 1000);
    const uint32_t r20 = ctx32(image, thread, abi::kOsContextGprOffset + 20 * 4);
    test::require(r20 == ((0x1000u + 20) << 16 | (0xA000u + 20)), "callback: thread registers published first");
    machine.queue_callback(kCallback, 0);
    machine.run(20000, 1000);
    test::require(ctx32(image, thread, abi::kOsContextGprOffset + 20 * 4) == r20,
                  "callback: a running callback's registers are not the thread's OSContext");
    return 0;
}

// NWIIU_GUEST_CORES is read once per process (env_cache.h): one scheduler mode per process.
int machine_arms(bool suspend, uint32_t cores) {
    int fails = 0;
    fails += run_arm(suspend, cores, nullptr, true);
    fails += run_arm(suspend, cores, "1", true);
    run_arm(suspend, cores, "0", false);
    test::require(fails == 0, suspend ? "suspend arms published" : "quantum arms published");
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
    const uint32_t cores = argc > 2 ? static_cast<uint32_t>(std::atoi(argv[2])) : 1u;
    if (mode == "unit") return unit();
    if (mode == "suspend") return machine_arms(true, cores);
    if (mode == "quantum") return machine_arms(false, cores);
    if (mode == "callback") return callback_arm(cores);
    std::fprintf(stderr, "usage: os_context_publish_test unit | suspend <cores> | quantum <cores>\n");
    return 2;
}
