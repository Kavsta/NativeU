// nustate (2026-12-21): save-state archive, file format, guest memory, FS
// re-open, and park/resume of synthetic guest threads. Synthetic data only.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/cafe_filesystem.h"
#include "runtime/cafe_runtime.h"
#include "runtime/machine.h"
#include "runtime/savestate.h"
#include "runtime/state_archive.h"
#include "runtime/swhd_cpu.h"
#include "test_support.h"
#if __has_include("runtime/write_gen.h")
#include "runtime/write_gen.h"
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace {
using nwii::runtime::CafeFilesystem;
using nwii::runtime::CafeRuntime;
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::GmemMode;
using nwii::runtime::GuestMemory;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
namespace state = nwii::runtime::state;
namespace savestate = nwii::runtime::savestate;
namespace abi = nwii::runtime::abi;

template <class F>
bool throws_state_error(F&& f) {
    try {
        f();
    } catch (const state::StateError&) {
        return true;
    }
    return false;
}

// ---- archive ---------------------------------------------------------------

struct Leaf {
    uint32_t a{};
    uint16_t b{};
    bool operator==(const Leaf&) const = default;
};
struct Node {
    std::string name;
    std::vector<Leaf> leaves;
    std::optional<uint64_t> maybe;
    std::map<uint32_t, std::vector<std::string>> table;
    bool operator==(const Node&) const = default;
    NWII_STATE_FIELDS(name, leaves, maybe, table)
};
struct Everything {
    uint64_t scalar{};
    double real{};
    std::array<Node, 2> nodes;
    std::array<uint32_t, 5> words{};
    std::deque<Leaf> queue;
    std::set<uint32_t> ids;
    std::multimap<uint32_t, uint32_t> blocks;
    std::unordered_map<uint32_t, Node> by_id;
    std::vector<bool> bits;
    std::tuple<int, std::string, Leaf> tup;
    std::unique_ptr<Node> owned;
    std::shared_ptr<std::array<Leaf, 3>> shared;
    std::filesystem::path path;
    std::atomic<uint32_t> counter{};
    CPUContext cpu;
    NWII_STATE_FIELDS(scalar, real, nodes, words, queue, ids, blocks, by_id, bits, tup, owned,
                      shared, path, counter, cpu)
};

void fill(Everything& e) {
    e.scalar = 0x1122334455667788ull;
    e.real = -2.5;
    e.nodes[0] = Node{"zero", {{1, 2}, {3, 4}}, 7, {{9, {"x", "yy"}}}};
    e.nodes[1] = Node{"one", {}, std::nullopt, {}};
    e.words = {1, 2, 3, 4, 5};
    e.queue = {{5, 6}, {7, 8}};
    e.ids = {3, 1, 2};
    e.blocks = {{16, 0x100}, {16, 0x200}, {32, 0x300}};
    e.by_id[42] = Node{"answer", {{42, 42}}, 1, {}};
    e.bits = {true, false, true, true};
    e.tup = {-3, "tuple", Leaf{9, 9}};
    e.owned = std::make_unique<Node>(Node{"owned", {}, 0, {}});
    e.shared = std::make_shared<std::array<Leaf, 3>>();
    (*e.shared)[2] = Leaf{77, 1};
    e.path = "content/Common/a.bin";
    e.counter = 99;
    e.cpu.gpr[5] = 0xDEADBEEF;
    e.cpu.fpr[3] = {0x3FF0000000000000ull, 0x4000000000000000ull};
    e.cpu.cr[2] = 4;
    e.cpu.pc = 0x02000010;
    e.cpu.gqr[7] = 0x70007;
    e.cpu.current_instruction = 0x60000000;
}

void test_archive_round_trip() {
    Everything e;
    fill(e);
    state::Archive out;
    out.section("all");
    out.io(e);
    state::Archive in(out.buffer());
    Everything r;
    in.section("all");
    in.io(r);
    test::require(in.at_end(), "archive reads back exactly what it wrote");
    test::require(r.scalar == e.scalar && r.real == e.real && r.nodes == e.nodes &&
                      r.words == e.words && r.queue == e.queue && r.ids == e.ids &&
                      r.blocks == e.blocks && r.by_id == e.by_id && r.bits == e.bits &&
                      r.tup == e.tup && r.owned && *r.owned == *e.owned && r.shared &&
                      *r.shared == *e.shared && r.path == e.path && r.counter == 99,
                  "every container / wrapper type round-trips");
    test::require(r.cpu.gpr == e.cpu.gpr && r.cpu.fpr == e.cpu.fpr && r.cpu.cr == e.cpu.cr &&
                      r.cpu.pc == e.cpu.pc && r.cpu.gqr == e.cpu.gqr &&
                      r.cpu.current_instruction == e.cpu.current_instruction &&
                      r.cpu.native_executor == nullptr,
                  "CPU context round-trips (paired singles, CR, GQR), host pointer not stored");
}

void test_archive_rejects_bad_input() {
    Everything e;
    fill(e);
    state::Archive out;
    out.section("all");
    out.io(e);
    test::require(throws_state_error([&] {
                      state::Archive in(out.buffer());
                      in.section("other");
                  }),
                  "section mismatch is a StateError");
    test::require(throws_state_error([&] {
                      auto cut = out.buffer();
                      cut.resize(cut.size() / 2);
                      state::Archive in(cut);
                      Everything r;
                      in.section("all");
                      in.io(r);
                  }),
                  "truncated archive is a StateError, not a crash");
    test::require(throws_state_error([&] {
                      state::Archive w;
                      uint64_t huge = ~uint64_t{0} >> 1;
                      w.io(huge);
                      state::Archive in(w.buffer());
                      std::vector<uint32_t> v;
                      in.io(v);
                  }),
                  "implausible element count is refused before allocating");
}

// ---- file format -----------------------------------------------------------

void test_file_format_and_refusal() {
    savestate::Header h;
    h.build_id = "uuid-test-a";
    h.title_id = 0x0005000010138300ull;
    h.swap = 1234;
    h.created = "2026-12-21 12:00:00";
    h.note = "F10";
    h.title = "yoshi-eu-v16";
    h.layout = "00aa11bb22cc33dd";
    h.env = {{"NWIIU_PROFILE", "yoshi-fast"}};
    std::vector<uint8_t> payload(200000);
    for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>(i * 7 / 300);
    const auto file = savestate::encode(h, payload);
    test::require(file.size() < payload.size() / 4, "payload is compressed");
    const auto [rh, rp] = savestate::decode(file);
    test::require(rp == payload && rh.build_id == h.build_id && rh.swap == 1234 &&
                      rh.title_id == h.title_id && rh.env == h.env && rh.note == "F10" &&
                      rh.payload_bytes == payload.size(),
                  "file header + payload round-trip");
    test::require(rh.title == "yoshi-eu-v16" && rh.layout == h.layout, "v2 title + layout round-trip");
    test::require(!savestate::refusal(rh, {"uuid-test-a", h.layout}), "same build loads");
    test::require(!savestate::refusal(rh, {"uuid-test-b", h.layout}),
                  "another host build with the same guest layout loads (cross-build)");
    const auto why = savestate::refusal(rh, {"uuid-test-b", "ffffffffffffffff"});
    test::require(why && why->find("different game binary") != std::string::npos &&
                      why->find(h.layout) != std::string::npos,
                  "another guest layout is refused with both layouts in the message");
    // A v1 state (no layout key) is the old same-build-only rule.
    savestate::Header v1 = h;
    v1.version = 1;
    const auto [r1, p1] = savestate::decode(savestate::encode(v1, payload));
    test::require(r1.version == 1 && r1.layout.empty() && p1 == payload, "v1 file still reads");
    test::require(!savestate::refusal(r1, {"uuid-test-a", h.layout}), "v1: same build loads");
    const auto why1 = savestate::refusal(r1, {"uuid-test-b", h.layout});
    test::require(why1 && why1->find("uuid-test-a") != std::string::npos &&
                      why1->find("uuid-test-b") != std::string::npos,
                  "v1: other build refused with both ids");
    auto bad = file;
    bad[0] = 'X';
    test::require(throws_state_error([&] { savestate::decode(bad); }), "bad magic refused");
    bad = file;
    bad[8] = 99;  // ahead of this reader
    bool version_msg = false;
    try {
        savestate::decode(bad);
    } catch (const state::StateError& e) {
        version_msg = std::string(e.what()).find("v99") != std::string::npos;
    }
    test::require(version_msg, "other format version refused with a clear message");
    bad = file;
    bad.resize(bad.size() - 10);
    test::require(throws_state_error([&] { savestate::decode(bad); }),
                  "truncated payload refused");
    test::require(!savestate::build_id().empty() && savestate::build_id() != "unknown",
                  "the test executable has a build id");
}

// ---- guest memory ------------------------------------------------------------

void test_memory_round_trip(GmemMode mode) {
    GuestMemory a(mode);
    a.map(0x10000000, 0x40000, {true, true, false});
    a.map(0x20000000, 0x2000, {true, true, false});
    a.map(0x30000800, 0x1000, {true, true, false});  // partial pages
    for (uint32_t i = 0; i < 0x4000; i += 4) a.write32(0x10010000 + i, 0xA5000000u | i, 0);
    a.write32(0x20001FFC, 0xCAFEBABE, 0);
    a.write8(0x30000801, 0x5A, 0);
    a.write32(0x10020000, 0, 0);  // touched but zero
    state::Archive out;
    nwii::runtime::memory_state_io(a, out);

    GuestMemory b(mode);
    b.map(0x10000000, 0x40000, {true, true, false});  // 0x20000000 missing: made by the game
    b.map(0x30000800, 0x1000, {true, true, false});
    b.write32(0x10030000, 0x11111111, 0);  // boot noise the state does not hold
    b.write32(0x10010000, 0x22222222, 0);
    state::Archive in(out.buffer());
    nwii::runtime::memory_state_io(b, in);
    test::require(in.at_end(), "memory section fully consumed");
    bool same = true;
    for (uint32_t i = 0; i < 0x4000; i += 4)
        same = same && b.read32(0x10010000 + i, 0) == (0xA5000000u | i);
    test::require(same, "saved pages restored");
    test::require(b.read32(0x20001FFC, 0) == 0xCAFEBABE, "missing mapping re-created and filled");
    test::require(b.read8(0x30000801, 0) == 0x5A, "partial-page mapping restored");
    test::require(b.read32(0x10030000, 0) == 0, "boot-touched page absent from the state is zeroed");
    test::require(out.buffer().size() < 0x4000 + 3 * 0x1000 + 4096,
                  "only touched non-zero pages are stored");

    GuestMemory c(mode);
    c.map(0x10000000, 0x1000, {true, true, false});  // overlaps the state's 0x10000000+0x40000
    state::Archive in2(out.buffer());
    test::require(throws_state_error([&] { nwii::runtime::memory_state_io(c, in2); }),
                  "a conflicting memory layout is refused");
}

// ---- machine: N threads parked at a run boundary ----------------------------

constexpr uint32_t kLoop = 0x02000000;
constexpr uint32_t kLock = 0xC0002000;
constexpr uint32_t kUnlock = 0xC0002004;
constexpr uint32_t kMutex = 0x10000000;
constexpr uint32_t kReturnA = 0x02000200;
constexpr uint32_t kReturnB = 0x02000300;
constexpr uint32_t kThreads = 0x10200000;  // OSThread blocks of the extra test threads

void map_words(ExecutionImage& image, uint32_t address, std::vector<uint32_t> words) {
    std::vector<uint8_t> bytes;
    for (const auto w : words) {
        bytes.push_back(static_cast<uint8_t>(w >> 24));
        bytes.push_back(static_cast<uint8_t>(w >> 16));
        bytes.push_back(static_cast<uint8_t>(w >> 8));
        bytes.push_back(static_cast<uint8_t>(w));
    }
    image.memory.map(address, static_cast<uint32_t>(bytes.size()), {true, false, true}, bytes);
}

ExecutionImage make_image() {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    // loop: r3 += 1; r4 += r3; stw r4, 0(r5); b loop
    map_words(image, kLoop, {0x38630001, 0x7C841A14, 0x90850000, 0x4BFFFFF4});
    map_words(image, kReturnA, {0x60000000, 0x60000000, 0x60000000, 0x60000000});
    map_words(image, kReturnB, {0x60000000, 0x60000000, 0x60000000, 0x60000000});
    image.memory.map(0x10100000, 0x1000, {true, true, false});
    image.memory.map(kThreads, 0x8000, {true, true, false});
    image.imports.emplace(kLock, nwii::runtime::ImportTarget{"coreinit", "OSLockMutex"});
    image.imports.emplace(kUnlock, nwii::runtime::ImportTarget{"coreinit", "OSUnlockMutex"});
    image.memory.map(kMutex, abi::kOsMutexSize, {true, true, false});
    return image;
}

void setup_threads(Machine& m, std::vector<uint32_t>& ids) {
    m.main_context().pc = kLoop;
    m.main_context().gpr[5] = 0x10100000;
    ids.push_back(m.main_thread_address());
    for (uint32_t i = 1; i < 6; ++i) {
        CPUContext c;
        c.pc = kLoop;
        c.gpr[3] = i * 1000;
        c.gpr[5] = 0x10100000 + i * 16;
        c.fpr[1] = {i, i * 2};
        const int32_t priority = 16 + static_cast<int32_t>(i % 2);
        if (i == 1) {
            ids.push_back(m.add_thread(c, priority));
        } else {
            const uint32_t address = kThreads + i * abi::kOsThreadSize;
            m.add_suspended_thread(address, c, priority, 7);
            m.resume_thread(address);
            ids.push_back(address);
        }
    }
}

void test_park_resume_threads() {
    savestate::set_build_id_for_tests("uuid-machine-test");
    auto image_a = make_image();
    Machine a(image_a);
    std::vector<uint32_t> ids;
    setup_threads(a, ids);
    a.run(5000, 37);
    test::require(!a.state_refusal(), "an idle cooperative machine can be saved");
    const auto payload = savestate::capture(a);

    auto image_b = make_image();
    Machine b(image_b);
    std::vector<uint32_t> ids_b;
    b.main_context().pc = 0x02000004;  // boot state that the load replaces
    savestate::restore(b, payload);
    test::require(b.active_thread_count() == a.active_thread_count(),
                  "every thread restored");
    for (const auto id : ids) {
        test::require(b.has_thread(id), "thread exists after load");
        const auto& x = a.context(id);
        const auto& y = b.context(id);
        test::require(x.gpr == y.gpr && x.fpr == y.fpr && x.pc == y.pc &&
                          x.instruction_count == y.instruction_count,
                      "thread context identical after load");
    }
    test::require(b.coreinit().ticks() == a.coreinit().ticks(), "guest time restored");
    // Both machines continue identically (cooperative scheduler, same state).
    a.run(7919, 37);
    b.run(7919, 37);
    for (const auto id : ids) {
        const auto& x = a.context(id);
        const auto& y = b.context(id);
        test::require(x.gpr == y.gpr && x.pc == y.pc && x.instruction_count == y.instruction_count,
                      "resumed threads run exactly like the original");
    }
    bool memory_same = true;
    for (uint32_t i = 0; i < 0x100; i += 4)
        memory_same = memory_same && image_a.memory.read32(0x10100000 + i, 0) ==
                                         image_b.memory.read32(0x10100000 + i, 0);
    test::require(memory_same, "guest stores after resume identical");

    // Load several times in a row into fresh machines: same result each time.
    const auto later = savestate::capture(a);
    for (int round = 0; round < 3; ++round) {
        auto image_c = make_image();
        Machine c(image_c);
        savestate::restore(c, later);
        c.run(1000, 37);
        auto image_d = make_image();
        Machine d(image_d);
        savestate::restore(d, later);
        d.run(1000, 37);
        for (const auto id : ids)
            test::require(c.context(id).gpr == d.context(id).gpr,
                          "repeated loads of one state are identical");
    }
}

void test_blocked_mutex_survives_save_load() {
    auto image_a = make_image();
    Machine a(image_a);
    a.coreinit().init_mutex(kMutex, 0);
    auto& owner = a.main_context();
    owner.pc = kLock;
    owner.lr = kReturnB;
    owner.gpr[3] = kMutex;
    a.run(1, 1);
    CPUContext waiter;
    waiter.pc = kLock;
    waiter.lr = kReturnA;
    waiter.gpr[3] = kMutex;
    const uint32_t waiter_thread = a.add_thread(waiter, 4);
    a.run(1, 1);  // the waiter blocks inside OSLockMutex (retry point)
    test::require(a.context(waiter_thread).pc == kLock, "waiter parked on the import");
    const auto payload = savestate::capture(a);

    auto image_b = make_image();
    Machine b(image_b);
    savestate::restore(b, payload);
    auto& owner_b = b.main_context();
    owner_b.pc = kUnlock;
    owner_b.lr = kReturnB;
    owner_b.gpr[3] = kMutex;
    b.run(2, 1);
    const auto& resumed = b.context(waiter_thread);
    test::require(resumed.pc == kReturnA + 4 && resumed.lr == kReturnA,
                  "blocked waiter wakes after load and returns through LR");
    test::require(image_b.memory.read32(kMutex + abi::kMutexOwnerOffset, 0) == waiter_thread,
                  "mutex ownership transferred to the restored waiter");
}

// ---- filesystem: open file re-opened under another root ----------------------

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kImportBase = 0xC0007000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kClient = kData;
constexpr uint32_t kCmd = kData + 0x4000;
constexpr uint32_t kPath = kData + 0x7000;
constexpr uint32_t kMode = kData + 0x7400;
constexpr uint32_t kHandle = kData + 0x7500;
constexpr uint32_t kBuffer = kData + 0x7600;
constexpr std::array<const char*, 6> kFsImports{"FSInit", "FSInitCmdBlock", "FSAddClient",
                                                "FSOpenFile", "FSReadFile", "FSCloseFile"};

struct FsFixture {
    explicit FsFixture(const std::filesystem::path& title)
        : image(make()), filesystem(image, title, std::nullopt), runtime(image), executor(image) {
        filesystem.register_handlers(runtime);
        runtime.register_imports(executor);
    }
    static ExecutionImage make() {
        ExecutionImage image;
        constexpr std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
        image.memory.map(kReturn, branch.size(), {true, false, true}, branch);
        image.memory.map(kData, 0x10000, {true, true, false});
        for (size_t i = 0; i < kFsImports.size(); ++i)
            image.imports.emplace(kImportBase + static_cast<uint32_t>(i * 4),
                                  nwii::runtime::ImportTarget{"coreinit", kFsImports[i]});
        return image;
    }
    int32_t call(std::string_view symbol, std::initializer_list<uint32_t> args) {
        CPUContext cpu;
        for (size_t i = 0; i < kFsImports.size(); ++i)
            if (symbol == kFsImports[i]) cpu.pc = kImportBase + static_cast<uint32_t>(i * 4);
        cpu.lr = kReturn;
        size_t r = 3;
        for (const auto a : args) cpu.gpr[r++] = a;
        const auto stop = executor.run(cpu, 1);
        test::require(stop.category == StopCategory::instruction_budget, "fs import returns");
        return static_cast<int32_t>(cpu.gpr[3]);
    }
    void string(uint32_t at, std::string_view s) {
        for (size_t i = 0; i < s.size(); ++i)
            image.memory.write8(at + static_cast<uint32_t>(i), static_cast<uint8_t>(s[i]), 0);
        image.memory.write8(at + static_cast<uint32_t>(s.size()), 0, 0);
    }
    ExecutionImage image;
    CafeFilesystem filesystem;
    CafeRuntime runtime;
    Executor executor;
};

void test_fs_reopen_under_other_root() {
    const auto base = std::filesystem::temp_directory_path() /
                      ("nwiiu-state-fs-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    for (const char* t : {"laptop", "b1"}) {
        std::filesystem::create_directories(base / t / "content" / "Common");
        std::ofstream(base / t / "content" / "Common" / "test.bin", std::ios::binary) << "abcdef";
    }
    uint32_t handle = 0;
    std::vector<uint8_t> fs_state;
    {
        FsFixture a(base / "laptop");
        a.call("FSInit", {});
        a.call("FSInitCmdBlock", {kCmd});
        a.call("FSAddClient", {kClient, 0xFFFFFFFF});
        a.string(kPath, "/vol/content/Common/test.bin");
        a.string(kMode, "rb");
        test::require(a.call("FSOpenFile", {kClient, kCmd, kPath, kMode, kHandle, 0xFFFFFFFF}) == 0,
                      "file opens");
        handle = a.image.memory.read32(kHandle, 0);
        test::require(a.call("FSReadFile", {kClient, kCmd, kBuffer, 1, 3, handle, 0, 0xFFFFFFFF}) == 3,
                      "first read");
        state::Archive out;
        a.filesystem.state_io(out);
        fs_state = out.buffer();
    }
    std::filesystem::remove_all(base / "laptop");  // the original root is gone
    FsFixture b(base / "b1");
    state::Archive in(fs_state);
    b.filesystem.state_io(in);
    test::require(in.at_end(), "fs section consumed");
    test::require(b.call("FSReadFile", {kClient, kCmd, kBuffer, 1, 3, handle, 0, 0xFFFFFFFF}) == 3 &&
                      b.image.memory.read8(kBuffer, 0) == 'd' &&
                      b.image.memory.read8(kBuffer + 2, 0) == 'f',
                  "open file re-opened under the new content root at its saved position");
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
}

// ---- whole file through the public API ---------------------------------------

void test_save_and_load_file() {
    savestate::set_build_id_for_tests("uuid-file-test");
    const auto dir = std::filesystem::temp_directory_path() /
                     ("nwiiu-state-file-" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto image_a = make_image();
    Machine a(image_a);
    std::vector<uint32_t> ids;
    setup_threads(a, ids);
    a.run(3000, 50);
    const auto path = savestate::save_file(a, dir, "test", false);
    test::require(std::filesystem::exists(path) && path.extension() == ".nwstate",
                  "state file written with the .nwstate extension");
    test::require(savestate::latest_state(dir) == path, "latest_state finds it");
    auto image_b = make_image();
    Machine b(image_b);
    savestate::load_file(b, path);
    for (const auto id : ids)
        test::require(a.context(id).gpr == b.context(id).gpr, "file load restores threads");
    // Another host build, same game: loads (guest state only).
    savestate::set_build_id_for_tests("uuid-other-build");
    auto image_c = make_image();
    Machine c(image_c);
    savestate::load_file(c, path);
    for (const auto id : ids)
        test::require(a.context(id).gpr == c.context(id).gpr,
                      "state saved by build A loads in build B (cross-build)");
    // A different game binary: refused.
    auto image_d = make_image();
    map_words(image_d, 0x02800000, {0x38600001});  // other code in the image
    Machine d(image_d);
    test::require(d.guest_layout() != c.guest_layout(), "other code bytes -> other layout");
    savestate::set_layout_for_tests(d.guest_layout());
    bool refused = false;
    try {
        savestate::load_file(c, path);
    } catch (const state::StateError& e) {
        refused = std::string(e.what()).find("different game binary") != std::string::npos;
    }
    savestate::set_layout_for_tests("");
    test::require(refused, "a state from another guest layout is refused at load");
    // Host-only difference (a non-executable mapping) does not change the layout.
    auto image_e = make_image();
    image_e.memory.map(0x10180000, 0x2000, {true, true, false});
    Machine e(image_e);
    test::require(e.guest_layout() == c.guest_layout(),
                  "extra data mapping leaves the guest layout unchanged");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// ---- nustate2: schema key, v2 -> v3 header, derived caches ------------------

struct FieldsAB {
    uint32_t a{};
    uint32_t b{};
    NWII_STATE_FIELDS(a, b)
};
struct FieldsBA {
    uint32_t a{};
    uint32_t b{};
    NWII_STATE_FIELDS(b, a)
};
struct FieldsGrown {
    uint32_t a{};
    uint64_t b{};
    NWII_STATE_FIELDS(a, b)
};
struct Tree {
    uint32_t value{};
    std::vector<Tree> kids;
    NWII_STATE_FIELDS(value, kids)
};
template <class T>
uint64_t schema_of(T& v, std::string* text = nullptr) {
    state::Archive ar(state::Archive::SchemaTag{}, text);
    ar.io(v);
    test::require(ar.buffer().empty(), "a schema walk writes no bytes");
    return ar.schema_hash();
}

void test_schema_walk() {
    Everything filled;
    fill(filled);
    Everything empty;
    state::Archive before;
    before.io(filled);
    std::string text;
    const uint64_t key = schema_of(filled, &text);
    test::require(key == schema_of(empty), "the schema key is type level: contents do not move it");
    state::Archive after;
    after.io(filled);
    test::require(before.buffer() == after.buffer(), "a schema walk leaves the object untouched");
    test::require(text.find("raw 8") != std::string::npos && text.find("vector<raw> 8") != std::string::npos &&
                      text.find("string") != std::string::npos && text.find("map") != std::string::npos,
                  "the schema trace lists field kinds and sizes");
    FieldsAB ab;
    FieldsAB ab2;
    ab2.a = 7;
    FieldsBA ba;
    FieldsGrown grown;
    test::require(schema_of(ab) == schema_of(ab2), "same type, same key");
    test::require(schema_of(ab) != schema_of(ba), "a reordered field list changes the key");
    test::require(schema_of(ab) != schema_of(grown), "a grown field changes the key");
    std::vector<FieldsAB> none;
    std::vector<FieldsAB> some(3);
    test::require(schema_of(none) == schema_of(some), "containers are walked through one default element");
    Tree tree;
    tree.kids.resize(2);
    std::string tree_text;
    (void)schema_of(tree, &tree_text);
    test::require(tree_text.find("recursive") != std::string::npos, "a self-holding type ends the walk");
    state::Archive versioned(std::vector<uint8_t>{});
    versioned.set_version(2);
    test::require(versioned.version() == 2 && state::Archive().version() > 1000,
                  "a reader carries the file's format version; a writer is 'current'");
}

// The header a 12-22 play build wrote (format v2; USER state user-busy14, env cut to three rows).
constexpr uint8_t kRecordedV2Header[] = {
    0x4e, 0x57, 0x55, 0x53, 0x54, 0x41, 0x54, 0x31, 0x02, 0x00, 0x00, 0x00, 0x10, 0x01, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x25, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x75, 0x75, 0x69, 0x64,
    0x2d, 0x65, 0x30, 0x34, 0x33, 0x31, 0x65, 0x62, 0x66, 0x62, 0x64, 0x66, 0x32, 0x33, 0x30, 0x32,
    0x35, 0x61, 0x32, 0x65, 0x66, 0x33, 0x66, 0x31, 0x33, 0x62, 0x39, 0x36, 0x66, 0x63, 0x38, 0x61,
    0x63, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc4, 0x1a, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x13, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x32, 0x30, 0x32, 0x36, 0x2d, 0x31, 0x32,
    0x2d, 0x32, 0x32, 0x20, 0x31, 0x35, 0x3a, 0x34, 0x39, 0x3a, 0x31, 0x35, 0x07, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x53, 0x68, 0x69, 0x66, 0x74, 0x2b, 0x3d, 0x03, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x0d, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4e, 0x57, 0x49, 0x49, 0x55,
    0x5f, 0x46, 0x50, 0x53, 0x5f, 0x43, 0x41, 0x50, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x36, 0x30, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4e, 0x57, 0x49, 0x49, 0x55, 0x5f,
    0x48, 0x4f, 0x53, 0x54, 0x5f, 0x54, 0x48, 0x52, 0x45, 0x41, 0x44, 0x53, 0x01, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x30, 0x0d, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4e, 0x57, 0x49,
    0x49, 0x55, 0x5f, 0x50, 0x52, 0x4f, 0x46, 0x49, 0x4c, 0x45, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x79, 0x6f, 0x73, 0x68, 0x69, 0x2d, 0x66, 0x61, 0x73, 0x74, 0x73, 0x5f, 0x60, 0x25,
    0x00, 0x00, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x6f, 0x73, 0x68,
    0x69, 0x2d, 0x65, 0x75, 0x2d, 0x76, 0x31, 0x36, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x33, 0x37, 0x61, 0x34, 0x35, 0x62, 0x34, 0x38, 0x61, 0x61, 0x39, 0x35, 0x36, 0x64, 0x66, 0x39,
};

void test_v2_header_migration() {
    std::vector<uint8_t> file(std::begin(kRecordedV2Header), std::end(kRecordedV2Header));
    const auto v2 = savestate::decode_header(file);
    test::require(v2.version == 2 && v2.swap == 6852 && v2.title == "yoshi-eu-v16" &&
                      v2.layout == "37a45b48aa956df9" && v2.note == "Shift+=" &&
                      v2.build_id == "uuid-e0431ebfbdf23025a2ef3f13b96fc8ac" && v2.env.size() == 3 &&
                      v2.payload_bytes == 627072883 && v2.schema.empty(),
                  "a recorded v2 header still reads (no schema key)");
    auto image = make_image();
    Machine m(image);
    const std::string mine = savestate::schema_key(m);
    test::require(mine.size() == 16, "this build has a schema key");
    state::Archive legacy(state::Archive::SchemaTag{});
    legacy.set_version(3);
    legacy.section("nwustate");
    m.state_io(legacy);
    test::require(legacy.schema_hash() == 0xcf03b3e96b0df4e8ULL,
                  "legacy reader matches the v3 callback and machine layout");
    // THE PIN. If this fails a change moved the state layout: old states would be misread. See
    // "schema" in savestate.cpp (new key = the one printed here) and add a migration if bytes changed.
    if (!savestate::schema_reads("", mine))
        std::fprintf(stderr, "savestate_test: state schema moved, this build's key is %s\n%s", mine.c_str(),
                     savestate::schema_text(m).c_str());
    test::require(savestate::schema_reads("", mine),
                  "schema is pinned: this build still reads v2 states (see the key printed above)");
    test::require(!savestate::refusal(v2, {"uuid-new-build", v2.layout, mine}),
                  "v2 state + same guest layout + pinned schema: loads in a newer build");
    const auto moved = savestate::refusal(v2, {"uuid-new-build", v2.layout, "0123456789abcdef"});
    test::require(moved && moved->find("state layout differs") != std::string::npos &&
                      moved->find("0123456789abcdef") != std::string::npos &&
                      moved->find("e0431ebf") != std::string::npos,
                  "v2 state in a build whose layout moved: refused, names the schema and the writer");
    test::require(savestate::refusal(v2, {"uuid-new-build", "ffffffffffffffff", mine}).has_value(),
                  "v2 state for another guest layout: still refused");
    // v1 (no layout key): same wire layout, so a build with the pinned schema loads it; unpinned: old rule.
    savestate::Header v1 = v2;
    v1.version = 1;
    v1.layout.clear();
    test::require(!savestate::refusal(v1, {"uuid-new-build", v2.layout, mine}),
                  "v1 state from another build loads while the schema is pinned");
    test::require(savestate::refusal(v1, {"uuid-new-build", v2.layout, "0123456789abcdef"}).has_value(),
                  "v1 state in a build whose layout moved: refused");
    // Current header round trip + rules.
    savestate::Header h = v2;
    h.version = savestate::kFormatVersion;
    h.schema = mine;
    const std::vector<uint8_t> payload(5000, 3);
    const auto [r3, p3] = savestate::decode(savestate::encode(h, payload));
    test::require(r3.version == savestate::kFormatVersion && r3.schema == mine && r3.layout == v2.layout && p3 == payload,
                  "current header carries the schema key");
    test::require(!savestate::refusal(r3, {"uuid-new-build", v2.layout, mine}), "current: same schema loads");
    savestate::Header old = r3;
    old.version = 3;
    old.schema = "cf03b3e96b0df4e8";
    test::require(!savestate::refusal(old, {"uuid-new-build", v2.layout, mine}), "read the original v3 wire layout");
    old.version = 4;
    test::require(savestate::refusal(old, {"uuid-new-build", v2.layout, mine}).has_value(),
                  "reject a v3 payload mislabeled as v4");
    old.schema = "13b6dbc0c2a4fa20";
    old.version = 5;
    test::require(!savestate::refusal(old, {"uuid-new-build", v2.layout, mine}), "read v5 writer");
    old.version = 6;
    test::require(savestate::refusal(old, {"uuid-new-build", v2.layout, mine}).has_value(),
                  "reject v5 payload marked as v6");
    savestate::Header other = r3;
    other.schema = "fedcba9876543210";
    const auto why = savestate::refusal(other, {"uuid-new-build", v2.layout, mine});
    test::require(why && why->find("fedcba9876543210") != std::string::npos && why->find(mine) != std::string::npos,
                  "current: another schema is refused with both keys");
    setenv("NWIIU_STATE_FORCE", "1", 1);
    test::require(!savestate::refusal(other, {"uuid-new-build", v2.layout, mine}), "NWIIU_STATE_FORCE=1 tries anyway");
    unsetenv("NWIIU_STATE_FORCE");
    test::require(savestate::schema_reads(mine, mine) && !savestate::schema_reads("fedcba9876543210", mine) &&
                      savestate::schema_reads("anything", ""),
                  "schema_reads: own key yes, unknown key no, unchecked yes");
}

int g_restore_calls = 0;

void test_round_trip_equivalence_and_derived_caches() {
    savestate::set_build_id_for_tests("uuid-roundtrip-test");
    auto image_a = make_image();
    Machine a(image_a);
    std::vector<uint32_t> ids;
    setup_threads(a, ids);
    a.run(4000, 41);
    auto image_b = make_image();
    Machine b(image_b);
    test::require(savestate::schema_key(a) == savestate::schema_key(b),
                  "the schema key is the same for a running and a freshly booted machine");
    // revB: identity() runs at every run boundary; the schema walk behind its key runs once per process.
    (void)savestate::identity(a);
    const uint64_t walks = savestate::schema_walks_for_tests();
    for (int i = 0; i < 5; ++i)
        test::require(savestate::identity(i % 2 ? a : b).schema == savestate::schema_key(a),
                      "identity() carries this build's schema key");
    test::require(savestate::schema_walks_for_tests() - walks == 5,
                  "identity() reuses the schema key (only the 5 direct schema_key() calls walk)");
    const auto payload = savestate::capture(a);
    test::require(savestate::capture(a) == payload, "capture is repeatable (the schema walk had no side effect)");
    const uint64_t epoch = savestate::restore_epoch();
    savestate::on_restore([] { ++g_restore_calls; });
    g_restore_calls = 0;
#if __has_include("runtime/write_gen.h")
    auto* gens = nwii::runtime::wgen::activate();
    const uint32_t gen_before = gens->range_gen(0x10100000, 64);
#endif
    savestate::restore(b, payload);
    test::require(savestate::restore_epoch() == epoch + 1 && g_restore_calls == 1,
                  "a load bumps the restore epoch and runs the on_restore callbacks once");
#if __has_include("runtime/write_gen.h")
    test::require(gens->range_gen(0x10100000, 64) > gen_before && gens->range_gen(0x4FF00000, 4) > gen_before,
                  "a load moves every write generation (generation stores and signature memos rebuild)");
#endif
    const auto again = savestate::capture(b);
    test::require(again == payload, "save -> load -> save gives the same bytes (nothing lost, nothing invented)");
    // The restored machine keeps running exactly like the original.
    a.run(3000, 41);
    b.run(3000, 41);
    for (const auto id : ids) {
        const auto& x = a.context(id);
        const auto& y = b.context(id);
        test::require(x.gpr == y.gpr && x.pc == y.pc && x.instruction_count == y.instruction_count,
                      "a restored state continues to run like the machine it was taken from");
    }
    test::require(savestate::capture(a) == savestate::capture(b), "and stays equal after running on");
    // A payload cut short never half-loads silently.
    auto cut = payload;
    cut.resize(cut.size() / 2);
    auto image_c = make_image();
    Machine c(image_c);
    test::require(throws_state_error([&] { savestate::restore(c, cut); }), "a truncated payload is refused");
}

// NWIIU_STATE_STREAM=1: the file is decompressed straight into guest pages; same machine as the default path.
void test_stream_load_equals_buffered_load() {
    savestate::set_build_id_for_tests("uuid-stream-test");
    const auto dir = std::filesystem::temp_directory_path() /
                     ("nwiiu-state-stream-" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto image_a = make_image();
    Machine a(image_a);
    std::vector<uint32_t> ids;
    setup_threads(a, ids);
    a.run(6000, 43);
    // Enough pages that the stream crosses several input buffers.
    // (1 MiB the boot image does not have, incompressible: the load maps it and refills its input many times).
    image_a.memory.map(0x10400000, 0x100000, {true, true, false});
    uint32_t noise = 0x12345678;
    for (uint32_t i = 0; i < 0x100000; i += 4) {
        noise = noise * 1664525u + 1013904223u;
        image_a.memory.write32(0x10400000 + i, noise, 0);
    }
    const auto path = savestate::save_file(a, dir, "stream", false);
    const auto reference = savestate::capture(a);
    auto image_b = make_image();
    Machine b(image_b);
    image_b.memory.write32(0x10100800, 0x55555555, 0);  // boot noise on a page the state holds
    setenv("NWIIU_STATE_STREAM", "1", 1);
    savestate::load_file(b, path);
    test::require(std::filesystem::file_size(path) > 900000, "the test state spans many stream input buffers");
    test::require(savestate::capture(b) == reference, "streamed load restores the same machine, byte for byte");
    auto cut = path;
    cut += ".cut";
    std::filesystem::copy_file(path, cut);
    std::filesystem::resize_file(cut, std::filesystem::file_size(cut) * 2 / 3);
    auto image_c = make_image();
    Machine c(image_c);
    test::require(throws_state_error([&] { savestate::load_file(c, cut); }),
                  "streamed load of a truncated file is refused");
    unsetenv("NWIIU_STATE_STREAM");
    auto image_d = make_image();
    Machine d(image_d);
    savestate::load_file(d, path);
    test::require(savestate::capture(d) == reference, "buffered load: the same bytes");
    a.run(2000, 43);
    b.run(2000, 43);
    for (const auto id : ids)
        test::require(a.context(id).gpr == b.context(id).gpr && a.context(id).pc == b.context(id).pc,
                      "a stream-loaded machine runs on like the original");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

}  // namespace

// lock60: an executable mapping that does not start on a page boundary is
// hashed over 4 KiB from its start, read per guest page (zeros for untouched
// pages) - the arena value every saved state carries, never a read past a
// separately allocated page (the old memcpy overflowed the heap there: layout
// depended on heap garbage -> savestate_test failed on the build Mac only).
void test_layout_unaligned_exec_mapping() {
    auto make = [](uint32_t fill, bool tail) {
        auto image = make_image();
        map_words(image, 0x02100F00, {0x38600001, 0x4E800020});  // last bytes of a page
        if (tail) {
            image.memory.map(0x02101000, 0x1000, {true, true, false});
            for (uint32_t i = 0; i < 0x1000; i += 4) image.memory.write32(0x02101000 + i, fill ^ i, 0);
        }
        return image;
    };
    auto image_f = make(0x11111111u, false);
    auto image_g = make(0x11111111u, false);
    auto image_h = make(0x11111111u, true);
    auto image_i = make(0x99999999u, true);
    Machine f(image_f), g(image_g), h(image_h), i(image_i);
    test::require(f.guest_layout() == g.guest_layout(), "same image -> same layout (no heap bytes)");
    test::require(f.guest_layout() == f.guest_layout(), "layout is deterministic");
    test::require(h.guest_layout() != i.guest_layout(),
                  "the 4 KiB window of an unaligned mapping reads the next guest page (arena format)");
}

// macyoshi-swhdcpu r3-w51-C: with NWIIU_SWHD_CPU=1 the executor maps the tier's sentinel pages (executable, stop
// addresses) at construction. They must not enter the guest layout, or every state saved without the tier is refused.
void test_layout_ignores_swhd_stops() {
    namespace sw = nwii::runtime::swhd;
    auto image_a = make_image();
    auto image_b = make_image();
    auto image_c = make_image();
    Machine a(image_a), b(image_b), c(image_c);
    const std::string plain = a.guest_layout();
    b.executor().swhd_add_stops(sw::kStopPagePreempt, 2 * sw::kStopMaxDepth, 4);
    b.executor().swhd_add_stops(sw::kStopPageDynamic, sw::kStopMaxDepth, 4);
    test::require(b.executor().swhd_is_stop(sw::kStopPageDynamic) && b.executor().swhd_is_stop(sw::kStopPagePreempt + 4),
                  "stops registered");
    test::require(b.guest_layout() == plain, "SWHD stop pages leave the guest layout unchanged (old states load)");
    // Any other executable page still counts (the skip is exact, not "everything high").
    image_c.memory.map(0xFFFD0000u, 0x1000, {true, false, true});
    test::require(c.guest_layout() != plain, "another executable mapping still changes the layout");
    test::require(!sw::stop_mapping(sw::kStopPageDynamic, 0x2000) && !sw::stop_mapping(0xFFFD0000u, 0x1000) &&
                      sw::stop_mapping(sw::kStopPagePreempt, 0x1000),
                  "stop_mapping: the two sentinel pages only");
}

// A paced run keeps guest time in the clock tie (wall-derived), ahead of coreinit's counter.
// The state stores that time; the loaded machine's counter starts there, and a tie attached
// or running at load is re-tied to it, so no alarm / wake sits minutes in the future.
void test_paced_guest_time_restored() {
    savestate::set_build_id_for_tests("uuid-clock-test");
    int64_t wall = 1'000'000'000;
    auto now = [&wall] { return wall; };
    auto sleep_until = [&wall](int64_t when) { if (when > wall) wall = when; };
    auto image_a = make_image();
    Machine a(image_a);
    std::vector<uint32_t> ids;
    setup_threads(a, ids);
    nwii::runtime::GuestClockTie tie_a(now, sleep_until);
    tie_a.start(a.coreinit().ticks());
    a.set_clock_tie(&tie_a);
    a.run(3000, 37);
    wall += 5'000'000'000;  // 5 s of wall time: the tie leads the counter by ~310M ticks
    const uint64_t guest_now = a.current_time_ticks();
    test::require(guest_now > a.coreinit().ticks() + 300'000'000ull, "tie leads coreinit");
    const auto payload = savestate::capture(a);

    // Fresh boot, tie not started yet: counter restored to the tie time; a later start ties there.
    auto image_b = make_image();
    Machine b(image_b);
    savestate::restore(b, payload);
    test::require(b.coreinit().ticks() == guest_now, "guest time = saved tie time");
    nwii::runtime::GuestClockTie tie_b(now, sleep_until);
    tie_b.start(b.current_time_ticks());
    b.set_clock_tie(&tie_b);
    test::require(b.current_time_ticks() == guest_now, "late tie starts at the saved time");

    // Tie already running at load (long-running process): it is re-tied, not left behind.
    auto image_c = make_image();
    Machine c(image_c);
    nwii::runtime::GuestClockTie tie_c(now, sleep_until);
    tie_c.start(c.coreinit().ticks());
    c.set_clock_tie(&tie_c);
    savestate::restore(c, payload);
    test::require(c.current_time_ticks() == guest_now, "running tie re-tied to the saved time");
    wall += 1'000'000;
    test::require(c.current_time_ticks() > guest_now, "guest time keeps flowing after load");
    c.run(2000, 37);
    a.set_clock_tie(nullptr);
    b.set_clock_tie(nullptr);
    c.set_clock_tie(nullptr);
}

namespace nwii::runtime {
struct Gx2RuntimeTestAccess {
    using List = Gx2Runtime::RecordedDisplayList;
    static Gx2State& state(Gx2Runtime& gx2) { return gx2.state_; }
};
}  // namespace nwii::runtime

// A recorded list's live_barrier is a render-ring ticket of the saving process; it must not
// survive a load (the new ring starts at 0 and the first replay would wait forever).
void test_render_ticket_not_restored() {
    nwii::runtime::Gx2RuntimeTestAccess::List list;
    list.size = 0x40;
    list.recorded_swap = 4242;
    list.live_barrier = 987654;
    state::Archive w;
    w.io(list);
    state::Archive r(w.buffer());
    nwii::runtime::Gx2RuntimeTestAccess::List back;
    r.io(back);
    test::require(back.size == 0x40 && back.recorded_swap == 4242, "list fields restored");
    test::require(back.live_barrier == 0, "render-ring barrier not restored");
}

// nxssflags: GX2SetSpecialState's flag word travels with the state (format v4); a state written by an
// older format does not have it and loads with it off.
void test_special_flags_round_trip_and_old_state() {
    using Access = nwii::runtime::Gx2RuntimeTestAccess;
    auto image_a = make_image();
    Machine a(image_a);
    std::vector<uint32_t> ids;
    setup_threads(a, ids);
    a.run(1000, 37);
    Access::state(a.cafe_runtime().gx2()).special_flags = 0x101;  // clear + clear-as-depth on
    const auto payload = savestate::capture(a);

    auto image_b = make_image();
    Machine b(image_b);
    savestate::restore(b, payload);
    test::require(Access::state(b.cafe_runtime().gx2()).special_flags == 0x101, "special_flags restored");
    test::require(savestate::capture(b) == payload, "current save -> load -> save: same bytes");

    // A real v3 payload: the same walk with the writer held at format 3.
    state::Archive old;
    old.set_version(3);
    old.section("nwustate");
    a.state_io(old);
    auto image_c = make_image();
    Machine c(image_c);
    Access::state(c.cafe_runtime().gx2()).special_flags = 0x4;  // stale: the load must not keep it
    savestate::restore(c, old.buffer(), 3);
    test::require(Access::state(c.cafe_runtime().gx2()).special_flags == 0, "old state: special_flags off");
    test::require(c.coreinit().ticks() == b.coreinit().ticks() && c.context(ids[0]).gpr == a.context(ids[0]).gpr,
                  "old state: the rest of it still loads");

    state::Archive v4;
    v4.set_version(4);
    v4.section("nwustate");
    a.state_io(v4);
    test::require(old.buffer().size() + sizeof(uint16_t) == v4.buffer().size(), "v4 adds exactly the flag word to v3");
    savestate::restore(c, v4.buffer(), 4);
    test::require(Access::state(c.cafe_runtime().gx2()).special_flags == 0x101, "v4 flags preserved");
    state::Archive v4_key(state::Archive::SchemaTag{});
    v4_key.set_version(4);
    v4_key.section("nwustate");
    a.state_io(v4_key);
    test::require(v4_key.schema_hash() == 0x9fed5b303185d589ULL, "v4 writer matches the original schema");
    test::require(savestate::schema_reads("9fed5b303185d589", savestate::schema_key(a)), "v4 writer reads");

    state::Archive v5_key(state::Archive::SchemaTag{});
    v5_key.set_version(5);
    v5_key.section("nwustate");
    a.state_io(v5_key);
    test::require(v5_key.schema_hash() == 0x13b6dbc0c2a4fa20ULL, "v5 keeps original raw pad layout");
    state::Archive v5;
    v5.set_version(5);
    v5.section("nwustate");
    a.state_io(v5);
    const auto* repeat = a.cafe_runtime().find_handler("vpad", "VPADSetBtnRepeat");
    test::require(repeat != nullptr, "repeat handler available");
    nwii::runtime::CPUContext pad{};
    pad.fpr[1][0] = 0x3fe0000000000000ULL;
    pad.fpr[2][0] = 0x3fd0000000000000ULL;
    (*repeat)(pad, image_a.memory);
    a.set_thread_deallocator(ids[0], 0x2001000);
    savestate::restore(c, savestate::capture(a));
    test::require(c.cafe_runtime().padscore().vpad_repeat(0) == std::array<float, 2>{0.5f, 0.25f} &&
                      c.set_thread_deallocator(ids[0], 0x2001000) == 0x2001000, "v6 restores callback and repeat");
    savestate::restore(c, v5.buffer(), 5);
    test::require(c.cafe_runtime().padscore().vpad_repeat(0) == std::array<float, 2>{} &&
                      c.set_thread_deallocator(ids[0], 0) == 0, "v5 clears stale callback and repeat");
    // The layout of the v1..v3 writers stays readable.
    test::require(savestate::schema_reads("cf03b3e96b0df4e8", savestate::schema_key(a)), "v3 writers' key reads");
}

int main() {
    test_archive_round_trip();
    test_archive_rejects_bad_input();
    test_file_format_and_refusal();
    test_memory_round_trip(GmemMode::legacy);
    test_memory_round_trip(GmemMode::fast);
    test_park_resume_threads();
    test_blocked_mutex_survives_save_load();
    test_fs_reopen_under_other_root();
    test_save_and_load_file();
    test_schema_walk();
    test_v2_header_migration();
    test_round_trip_equivalence_and_derived_caches();
    test_stream_load_equals_buffered_load();
    test_layout_unaligned_exec_mapping();
    test_layout_ignores_swhd_stops();
    test_paced_guest_time_restored();
    test_render_ticket_not_restored();
    test_special_flags_round_trip_and_old_state();
    std::puts("savestate_test: all passed");
    return 0;
}
