// pmharden: these tests use assert(); keep it live in Release (-DNDEBUG) builds.
#undef NDEBUG
// pushmo 12-31: handlers for the imports Pushmo World (US v0) reaches that no other title used
// (padscore WPAD init, VPAD gyro setters, ProcUIInForeground, GX2 DRC mode / retired timestamp /
// perf / *Reg, UC writes, default-heap allocator, ghs ftrylock, FS user data / free space /
// calendar, zlib one-shot). Synthetic data only.
#include "runtime/cafe_abi.h"
#include "runtime/cafe_coreinit.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <zlib.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::ExecutionStop;
using nwii::runtime::ImportTarget;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
namespace abi = nwii::runtime::abi;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kDataSize = 0x40000;
constexpr uint32_t kImportBase = 0xC0001000;
constexpr uint32_t kFakeSp = kData + 0x3F000;

using Names = std::vector<std::pair<std::string, std::string>>;

struct Rig {
    ExecutionImage image;
    std::map<std::string, uint32_t> address;
    std::unique_ptr<Machine> machine;

    explicit Rig(const Names& imports,
                 const std::filesystem::path& title = {},
                 const std::optional<std::filesystem::path>& save =
                     std::nullopt) {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        image.memory.map(kReturn, 0x20, {true, false, true},
                         {reinterpret_cast<const uint8_t*>(
                              "\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"
                              "\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"),
                          0x20});
        image.memory.map(kData, kDataSize, {true, true, false});
        uint32_t next = kImportBase;
        for (const auto& [module, symbol] : imports) {
            address[symbol] = next;
            image.imports.emplace(next, ImportTarget{module, symbol});
            next += 4;
        }
        machine = std::make_unique<Machine>(image, title, save);
    }

    uint32_t at(const std::string& name) const { return address.at(name); }

    ExecutionStop call(const std::string& name,
                       std::array<uint32_t, 8> args = {}) {
        auto& cpu = machine->main_context();
        cpu.running = true;
        cpu.pc = at(name);
        cpu.lr = kReturn;
        for (size_t i = 0; i < args.size(); ++i) {
            cpu.gpr[i + 3] = args[i];
        }
        return machine->run(1, 1);
    }
    uint32_t r3() { return machine->main_context().gpr[3]; }
    uint32_t r4() { return machine->main_context().gpr[4]; }
    uint32_t rd(uint32_t a) { return image.memory.read32(a, 0); }
    void wr(uint32_t a, uint32_t v) { image.memory.write32(a, v, 0); }
    void str(uint32_t a, const std::string& s) {
        for (size_t i = 0; i <= s.size(); ++i) {
            image.memory.write8(a + static_cast<uint32_t>(i),
                                i < s.size() ? static_cast<uint8_t>(s[i]) : 0,
                                0);
        }
    }
    uint32_t state_of(uint32_t thread) {
        return image.memory.read8(thread + abi::kOsThreadStateOffset, 0);
    }
    // A second thread parked on `wait_object`, about to run `import`.
    uint32_t peer(const std::string& import, std::array<uint32_t, 4> args,
                  int priority = 17) {
        CPUContext cpu;
        cpu.pc = at(import);
        cpu.lr = kReturn;
        for (size_t i = 0; i < args.size(); ++i) {
            cpu.gpr[i + 3] = args[i];
        }
        const uint32_t thread = machine->add_thread(cpu, priority);
        machine->set_thread_affinity(thread, 1);
        machine->block_thread(thread, 0xDEAD0000);
        return thread;
    }
    // Start the main thread on `import` (no argument reset, no run).
    void arm_main(const std::string& name, std::array<uint32_t, 4> args) {
        auto& cpu = machine->main_context();
        cpu.running = true;
        cpu.pc = at(name);
        cpu.lr = kReturn;
        for (size_t i = 0; i < args.size(); ++i) {
            cpu.gpr[i + 3] = args[i];
        }
    }
};

struct Dirs {
    test::TempDir tree;
    std::filesystem::path title, save;
    Dirs() {
        title = tree.path() / "title";
        save = tree.path() / "save";
        std::filesystem::create_directories(title / "content");
        std::filesystem::create_directories(save);
        std::ofstream(title / "content" / "data.bin", std::ios::binary) << "0123456789ABCDEF";
    }
};

const Names kPushmoNew = {
    {"padscore", "WPADInit"}, {"padscore", "WPADGetStatus"}, {"padscore", "WPADSetConnectCallback"},
    {"vpad", "VPADEnableGyroAccRevise"}, {"vpad", "VPADInitGyroAccReviseParam"},
    {"vpad", "VPADInitGyroDirReviseParam"}, {"vpad", "VPADInitGyroZeroDriftMode"},
    {"vpad", "VPADInitGyroZeroPlayParam"}, {"vpad", "VPADSetGyroAccReviseParam"},
    {"vpad", "VPADSetGyroAngle"}, {"proc_ui", "ProcUIInForeground"},
    {"gx2", "GX2GetSystemDRCMode"}, {"gx2", "GX2GetRetiredTimeStamp"},
    {"gx2", "GX2SetLineWidthReg"}, {"gx2", "GX2SetPointLimitsReg"}, {"gx2", "GX2SetPointSizeReg"},
    {"gx2", "GX2PerfInit"}, {"gx2", "GX2PerfFree"}, {"gx2", "GX2PerfFrameStart"},
    {"gx2", "GX2PerfFrameEnd"}, {"gx2", "GX2PerfPassStart"}, {"gx2", "GX2PerfPassEnd"},
    {"gx2", "GX2PerfTagStart"}, {"gx2", "GX2PerfTagEnd"}, {"gx2", "GX2PerfTagEnable"},
    {"gx2", "GX2PerfMetricEnable"}, {"gx2", "GX2PerfMetricsClear"},
    {"gx2", "GX2PerfSetCollectionMethod"}, {"gx2", "GX2PerfGetNumPasses"},
    {"gx2", "GX2PerfGetResultByFrame"}, {"gx2", "GX2PerfGetResultByTagId"},
    {"coreinit", "UCWriteSysConfig"}, {"coreinit", "UCDeleteSysConfig"},
    {"coreinit", "MEMInitAllocatorForDefaultHeap"}, {"coreinit", "MEMDumpHeap"},
    {"coreinit", "__ghs_ftrylock_file"}, {"coreinit", "FSSetUserData"},
    {"coreinit", "FSGetUserData"}, {"coreinit", "FSGetFreeSpaceSize"},
    {"coreinit", "FSTimeToCalendarTime"}, {"zlib125", "compress"}, {"zlib125", "uncompress"},
    {"coreinit", "FSRemove"}, {"coreinit", "FSRename"}, {"coreinit", "FSCancelAllCommands"},
    {"nn_boss", "__ct__Q3_2nn4boss7TitleIDFUL"}, {"nn_boss", "__ct__Q3_2nn4boss7StorageFv"},
    {"nn_boss", "Wait__Q3_2nn4boss4TaskFUiQ3_2nn4boss13TaskWaitState"},
    {"nn_boss", "GetDataList__Q3_2nn4boss7StorageCFPQ3_2nn4boss8DataNameUiPUiT2"},
    {"nn_boss", "Read__Q3_2nn4boss6NsDataFPLPvUi"},
    {"nn_olv", "SetTopicTag__Q3_2nn3olv19StartPortalAppParamFPCw"},
    {"nn_olv", "DownloadCommunityDataList__Q2_2nn3olvFPQ3_2nn3olv23DownloadedCommunityDataPUiUiPCQ3_2nn3olv30DownloadCommunityDataListParam"},
    {"nn_olv", "UploadPostData__Q2_2nn3olvFPQ3_2nn3olv16UploadedPostDataPCQ3_2nn3olv19UploadPostDataParam"},
    {"nn_act", "GetDeviceHash__Q2_2nn3actFPUL"}, {"nn_ac", "GetAssignedAddress__Q2_2nn2acFPUl"},
    {"nn_olv", "SetFlags__Q3_2nn3olv19StartPortalAppParamFUi"}, {"gx2", "GX2DrawStreamOut"},
    {"camera", "CAMGetState"}, {"camera", "CAMSetState"}, {"coreinit", "FSAppendFile"},
};

void test_every_new_import_is_bound() {
    for (const auto& [module, symbol] : kPushmoNew) {
        Rig rig({{module, symbol}});
        const auto stop = rig.call(symbol, {0, kData + 0x100, kData + 0x200, kData + 0x300});
        test::require(stop.category != StopCategory::missing_hle, symbol);
    }
}

void test_padscore_wpad() {
    Rig rig({{"padscore", "WPADInit"}, {"padscore", "WPADGetStatus"},
             {"padscore", "WPADSetConnectCallback"}});
    rig.call("WPADInit");
    rig.call("WPADGetStatus");
    test::require(rig.r3() == 1, "WPADGetStatus reports initialised (1): titles spin until they read 1");
    rig.call("WPADSetConnectCallback", {1, 0x02001234});
    test::require(rig.r3() == 0, "first WPAD connect callback: previous is 0");
    rig.call("WPADSetConnectCallback", {1, 0x02005678});
    test::require(rig.r3() == 0x02001234, "WPADSetConnectCallback returns the previous callback");
    rig.call("WPADSetConnectCallback", {0, 0x02009999});
    test::require(rig.r3() == 0, "channels are independent");
    rig.call("WPADSetConnectCallback", {4, 0x02001111});
    test::require(rig.r3() == 0, "channel 4 is out of range: 0, nothing recorded");
    rig.call("WPADSetConnectCallback", {4, 0x02002222});
    test::require(rig.r3() == 0, "channel 4 stays unrecorded");
}

void test_small_answers() {
    Rig rig({{"proc_ui", "ProcUIInForeground"}, {"gx2", "GX2GetSystemDRCMode"},
             {"gx2", "GX2GetRetiredTimeStamp"}, {"gx2", "GX2Flush"}, {"gx2", "GX2PerfGetNumPasses"},
             {"gx2", "GX2PerfGetResultByFrame"}, {"coreinit", "UCWriteSysConfig"},
             {"coreinit", "UCDeleteSysConfig"}});
    rig.call("ProcUIInForeground");
    test::require(rig.r3() == 1, "ProcUIInForeground: always foreground");
    rig.call("GX2GetSystemDRCMode");
    test::require(rig.r3() == 1, "GX2GetSystemDRCMode: GX2_DRC_SINGLE");
    rig.call("GX2GetRetiredTimeStamp", {0xAAAAAAAA, 0xBBBBBBBB});
    test::require(rig.r3() == 0 && rig.r4() == 0, "GX2GetRetiredTimeStamp: 0 before any submission (r3:r4)");
    rig.call("GX2Flush");
    rig.call("GX2Flush");
    // best-0101: the handler is non-blocking (ASA); a guest that keeps polling the same answer (3 polls) retires
    // everything submitted, so a poll loop still sees progress.
    rig.call("GX2GetRetiredTimeStamp");
    rig.call("GX2GetRetiredTimeStamp");
    rig.call("GX2GetRetiredTimeStamp");
    test::require(rig.r3() == 0 && rig.r4() == 2,
                  "GX2GetRetiredTimeStamp: outstanding work retires for a polling guest (2 flushes -> 2 in r4)");
    rig.call("GX2PerfGetNumPasses", {0x1234});
    test::require(rig.r3() == 1, "GX2Perf: one pass (a per-pass draw loop still draws)");
    rig.wr(kData + 0x400, 0xCAFEBABE);
    rig.call("GX2PerfGetResultByFrame", {0x1234, 0, kData + 0x400});
    test::require(rig.r3() == 0 && rig.rd(kData + 0x400) == 0xCAFEBABE, "GX2Perf: no result, nothing written");
    rig.call("UCWriteSysConfig", {1, 1, kData + 0x500});
    test::require(rig.r3() == 0, "UCWriteSysConfig accepted");
    rig.call("UCDeleteSysConfig", {1, 1, kData + 0x500});
    test::require(rig.r3() == 0, "UCDeleteSysConfig accepted");
}

void test_default_heap_allocator() {
    Rig rig({{"coreinit", "MEMInitAllocatorForDefaultHeap"}});
    constexpr uint32_t allocator = kData + 0x800;
    rig.wr(allocator, 0x11111111);
    rig.wr(allocator + 4, 0x22222222);
    rig.wr(allocator + 8, 0x33333333);
    rig.wr(allocator + 12, 0x44444444);
    rig.call("MEMInitAllocatorForDefaultHeap", {allocator});
    test::require(rig.rd(allocator) == 0 && rig.rd(allocator + 4) == rig.image.mem2_heap_base &&
                      rig.rd(allocator + 8) == 8 && rig.rd(allocator + 12) == 0x44444444,
                  "default-heap allocator = {0, MEM2 base heap, align 8}, nothing past it");
}

void test_ghs_ftrylock() {
    Rig rig({{"coreinit", "__ghs_ftrylock_file"}, {"coreinit", "__ghs_funlock_file"}});
    rig.call("__ghs_ftrylock_file", {0});
    test::require(rig.r3() == 0, "ftrylock on a free lock takes it (0)");
    rig.call("__ghs_ftrylock_file", {1});
    test::require(rig.r3() == 0, "the same thread may take it again (recursive, 0)");
    rig.call("__ghs_funlock_file", {1});
    rig.call("__ghs_funlock_file", {0});
    const auto stop = rig.call("__ghs_ftrylock_file", {abi::kGhsIobCount});
    test::require(stop.category == StopCategory::guest_fault, "an out-of-range file index faults");
}

void test_ghs_ftrylock_contended() {
    // The test machine has one extra thread slot: main holds the lock and parks,
    // a second thread tries it.
    constexpr uint32_t sem = kData + 0x100;
    Rig rig({{"coreinit", "OSInitSemaphore"}, {"coreinit", "OSWaitSemaphore"},
             {"coreinit", "__ghs_ftrylock_file"}});
    rig.call("OSInitSemaphore", {sem, 0});
    rig.call("__ghs_ftrylock_file", {0});
    test::require(rig.r3() == 0, "main takes the free lock (0)");
    const uint32_t other = rig.peer("__ghs_ftrylock_file", {3});
    rig.arm_main("OSWaitSemaphore", {sem});
    rig.machine->run(1, 1);  // main parks on the empty semaphore, still holding the lock
    rig.machine->wake_thread(other);
    for (int i = 0; i < 4; ++i) rig.machine->run(1, 1);
    test::require(rig.machine->context(other).gpr[3] != 0,
                  "ftrylock while another thread holds it: non-zero, no wait");
    test::require(rig.state_of(other) != abi::kThreadWaiting, "the contender did not block");
}

void test_fs_user_data_free_space_calendar() {
    Dirs dirs;
    Rig rig({{"coreinit", "FSInit"}, {"coreinit", "FSAddClient"}, {"coreinit", "FSInitCmdBlock"},
             {"coreinit", "FSSetUserData"}, {"coreinit", "FSGetUserData"},
             {"coreinit", "FSGetFreeSpaceSize"}, {"coreinit", "FSTimeToCalendarTime"}},
            dirs.title, dirs.save);
    constexpr uint32_t client = kData + 0x10000, block = kData + 0x12000, other = kData + 0x13000;
    constexpr uint32_t path = kData + 0x14000, out = kData + 0x14100;
    rig.call("FSInit");
    rig.call("FSAddClient", {client, 0});
    rig.call("FSInitCmdBlock", {block});
    rig.call("FSGetUserData", {block});
    test::require(rig.r3() == 0, "user data starts at 0");
    rig.call("FSSetUserData", {block, 0x12345678});
    rig.call("FSSetUserData", {other, 0x0BADF00D});
    rig.call("FSGetUserData", {block});
    test::require(rig.r3() == 0x12345678, "FSGetUserData returns what FSSetUserData stored");
    test::require(rig.rd(block + 0xA7C) == 0x12345678,
                  "the word lives in the guest command block (guest memory: savestates keep it)");
    rig.call("FSGetUserData", {other});
    test::require(rig.r3() == 0x0BADF00D, "user data is per command block");
    rig.call("FSInitCmdBlock", {block});
    rig.call("FSGetUserData", {block});
    test::require(rig.r3() == 0, "FSInitCmdBlock clears the user data");

    rig.str(path, "/vol/save");
    rig.wr(out, 0xFFFFFFFF);
    rig.wr(out + 4, 0xFFFFFFFF);
    rig.call("FSGetFreeSpaceSize", {client, block, path, out, 0xFFFFFFFF});
    test::require(rig.r3() == 0 && rig.rd(out) == 0 && rig.rd(out + 4) == (512u << 20),
                  "FSGetFreeSpaceSize: OK, 512 MiB as a big-endian u64");
    rig.wr(out, 0x5A5A5A5A);
    rig.call("FSGetFreeSpaceSize", {client, block, path, 0, 0});
    test::require(static_cast<int32_t>(rig.r3()) < 0, "FSGetFreeSpaceSize without an output fails");

    // 2024-02-29 12:34:56.500250 in microseconds since 1980-01-01 (7305 days to 2000).
    const uint64_t us = ((7305ull + 8825ull) * 86400 + 12 * 3600 + 34 * 60 + 56) * 1000000ull + 500250;
    rig.call("FSTimeToCalendarTime", {static_cast<uint32_t>(us >> 32), static_cast<uint32_t>(us), out});
    test::require(rig.rd(out + 0x00) == 56 && rig.rd(out + 0x04) == 34 && rig.rd(out + 0x08) == 12 &&
                      rig.rd(out + 0x0C) == 29 && rig.rd(out + 0x10) == 1 && rig.rd(out + 0x14) == 2024 &&
                      rig.rd(out + 0x18) == 4 && rig.rd(out + 0x1C) == 59 && rig.rd(out + 0x20) == 500 &&
                      rig.rd(out + 0x24) == 250,
                  "FSTimeToCalendarTime: microseconds since 2000 -> calendar incl. msec/usec");
    rig.call("FSTimeToCalendarTime", {0, 0, out});
    test::require(rig.rd(out + 0x14) == 1980 && rig.rd(out + 0x10) == 0 && rig.rd(out + 0x0C) == 1 &&
                      rig.rd(out + 0x18) == 2 && rig.rd(out + 0x1C) == 0,
                  "FSTime 0 is Tuesday 1980-01-01");
}

void test_fs_remove_rename() {
    Dirs dirs;
    Rig rig({{"coreinit", "FSInit"}, {"coreinit", "FSAddClient"}, {"coreinit", "FSInitCmdBlock"},
             {"coreinit", "FSMakeDir"}, {"coreinit", "FSRemove"}, {"coreinit", "FSRename"},
             {"coreinit", "FSCancelAllCommands"}, {"nn_save", "SAVEInit"},
             {"nn_save", "SAVEInitSaveDir"}},
            dirs.title, dirs.save);
    constexpr uint32_t client = kData + 0x10000, block = kData + 0x12000;
    constexpr uint32_t a = kData + 0x14000, b = kData + 0x14100, c = kData + 0x14200,
                       ro = kData + 0x14300, root = kData + 0x14400;
    rig.call("FSInit");
    rig.call("FSAddClient", {client, 0});
    rig.call("FSInitCmdBlock", {block});
    rig.call("SAVEInit");
    rig.call("SAVEInitSaveDir", {0});  // FSMakeDir / FSRemove / FSRename resolve /vol/save in slot 0
    rig.str(a, "/vol/save/dirA");
    rig.str(b, "/vol/save/dirB");
    rig.str(c, "/vol/save/dirC");
    rig.str(ro, "/vol/content/data.bin");
    rig.str(root, "/vol/save");
    rig.call("FSMakeDir", {client, block, a, 0xFFFFFFFF});
    test::require(rig.r3() == 0, "setup: save dir A");
    rig.call("FSMakeDir", {client, block, c, 0xFFFFFFFF});
    test::require(rig.r3() == 0, "setup: save dir C");
    rig.call("FSRename", {client, block, a, b, 0xFFFFFFFF});
    test::require(rig.r3() == 0, "FSRename in the save volume: OK");
    rig.call("FSRename", {client, block, a, b, 0xFFFFFFFF});
    test::require(static_cast<int32_t>(rig.r3()) < 0, "FSRename of a missing source fails");
    rig.call("FSRename", {client, block, b, c, 0xFFFFFFFF});
    test::require(static_cast<int32_t>(rig.r3()) < 0, "FSRename onto an existing entry fails");
    rig.call("FSRemove", {client, block, b, 0xFFFFFFFF});
    test::require(rig.r3() == 0, "FSRemove of the renamed dir: OK (so the rename really moved it)");
    rig.call("FSRemove", {client, block, b, 0xFFFFFFFF});
    test::require(static_cast<int32_t>(rig.r3()) < 0, "FSRemove of a missing entry fails");
    rig.call("FSRemove", {client, block, ro, 0xFFFFFFFF});
    test::require(static_cast<int32_t>(rig.r3()) < 0 &&
                      std::filesystem::exists(dirs.title / "content" / "data.bin"),
                  "content is read-only: FSRemove fails and the file stays");
    const uint32_t permission = [&] {
        rig.call("FSRemove", {client, block, ro, 0xFFFFFFFF});
        return rig.r3();
    }();
    rig.call("FSRemove", {client, block, c, 0xFFFFFFFF});
    test::require(rig.r3() == 0 && std::filesystem::is_empty(dirs.save / "slot-0"),
                  "setup: the save slot is empty, so only the guard protects it");
    for (const char* spelling : {"/vol/save", "/vol/save/", "/vol/save/."}) {
        rig.str(root, spelling);
        rig.call("FSRemove", {client, block, root, 0xFFFFFFFF});
        test::require(static_cast<int32_t>(rig.r3()) < 0 && std::filesystem::exists(dirs.save / "slot-0"),
                      "the save root itself is never removed");
    }
    rig.str(root, "/vol/save");
    rig.call("FSRemove", {client, block, root, 0xFFFFFFFF});
    test::require(rig.r3() == permission, "removing the slot root is a permission error");
    rig.call("FSRename", {client, block, root, b, 0xFFFFFFFF});
    test::require(rig.r3() == permission && std::filesystem::exists(dirs.save / "slot-0"),
                  "the slot root is never renamed");

    // Nothing outside the save slot is reachable.
    const auto outside = dirs.tree.path() / "outside.bin";
    std::ofstream(outside) << "keep";
    constexpr uint32_t escape = kData + 0x14500;
    rig.str(escape, "/vol/save/../../outside.bin");
    rig.call("FSRemove", {client, block, escape, 0xFFFFFFFF});
    test::require(static_cast<int32_t>(rig.r3()) < 0 && std::filesystem::exists(outside),
                  "FSRemove cannot climb out of the save volume");
    rig.call("FSRename", {client, block, escape, b, 0xFFFFFFFF});
    test::require(static_cast<int32_t>(rig.r3()) < 0 && std::filesystem::exists(outside),
                  "FSRename cannot climb out of the save volume");
    const auto stop = rig.call("FSCancelAllCommands", {client});
    test::require(stop.category != StopCategory::missing_hle, "FSCancelAllCommands bound");
}

void test_fs_append_file() {
    Dirs dirs;
    Rig rig({{"coreinit", "FSInit"}, {"coreinit", "FSAddClient"}, {"coreinit", "FSInitCmdBlock"},
             {"coreinit", "FSOpenFile"}, {"coreinit", "FSAppendFile"}, {"coreinit", "FSCloseFile"},
             {"coreinit", "FSMakeDir"}, {"coreinit", "FSRemove"}, {"coreinit", "FSRename"},
             {"nn_save", "SAVEInit"}, {"nn_save", "SAVEInitSaveDir"}, {"nn_save", "SAVEOpenFile"}},
            dirs.title, dirs.save);
    constexpr uint32_t client = kData + 0x10000, block = kData + 0x12000;
    constexpr uint32_t path = kData + 0x14000, ro = kData + 0x14100, mode = kData + 0x14200,
                       handle = kData + 0x14300, ro_mode = kData + 0x14400, dir = kData + 0x14500,
                       other = kData + 0x14600;
    rig.call("FSInit");
    rig.call("FSAddClient", {client, 0});
    rig.call("FSInitCmdBlock", {block});
    rig.call("SAVEInit");
    rig.call("SAVEInitSaveDir", {0});
    rig.str(dir, "/vol/save/d");
    rig.str(path, "/vol/save/d/new.bin");
    constexpr uint32_t relative = kData + 0x14700;
    rig.str(relative, "d/new.bin");
    rig.str(other, "/vol/save/moved");
    rig.str(ro, "/vol/content/data.bin");
    rig.str(mode, "w");
    rig.str(ro_mode, "r");
    rig.call("FSMakeDir", {client, block, dir, 0xFFFFFFFF});
    rig.call("SAVEOpenFile", {client, block, 0, relative, mode, handle, 0xFFFFFFFF});
    test::require(rig.r3() == 0, "setup: open a save file for writing");
    const uint32_t file = rig.rd(handle);
    const auto host = dirs.save / "slot-0" / "d" / "new.bin";
    rig.call("FSAppendFile", {client, block, 4, 25, file, 0xFFFFFFFF});
    test::require(rig.r3() == 25, "FSAppendFile returns the element count");
    rig.call("FSAppendFile", {client, block, 4, 25, file + 100, 0xFFFFFFFF});
    test::require(static_cast<int32_t>(rig.r3()) < 0, "FSAppendFile on an unknown handle fails");
    for (const uint32_t target : {path, dir}) {
        rig.call("FSRemove", {client, block, target, 0xFFFFFFFF});
        test::require(static_cast<int32_t>(rig.r3()) < 0, "an open file (or its directory) is not removed");
        rig.call("FSRename", {client, block, target, other, 0xFFFFFFFF});
        test::require(static_cast<int32_t>(rig.r3()) < 0 && std::filesystem::exists(host),
                      "an open file (or its directory) is not renamed");
    }
    rig.call("FSCloseFile", {client, block, file, 0xFFFFFFFF});
    test::require(std::filesystem::file_size(host) == 0,
                  "FSAppendFile reserves only: the file length is unchanged");
    rig.call("FSRename", {client, block, dir, other, 0xFFFFFFFF});
    test::require(rig.r3() == 0, "once closed the directory can be renamed");
    rig.call("FSOpenFile", {client, block, ro, ro_mode, handle, 0xFFFFFFFF});
    test::require(rig.r3() == 0, "setup: open content read-only");
    rig.call("FSAppendFile", {client, block, 1, 1, rig.rd(handle), 0xFFFFFFFF});
    test::require(static_cast<int32_t>(rig.r3()) < 0, "FSAppendFile on a read-only file fails");
}

void test_offline_social_outputs() {
    Rig rig({{"nn_boss", "__ct__Q3_2nn4boss8DataNameFv"}, {"nn_boss", "Read__Q3_2nn4boss6NsDataFPLPvUi"},
             {"nn_boss", "GetDataList__Q3_2nn4boss7StorageCFPQ3_2nn4boss8DataNameUiPUiT2"},
             {"nn_olv", "DownloadCommunityDataList__Q2_2nn3olvFPQ3_2nn3olv23DownloadedCommunityDataPUiUiPCQ3_2nn3olv30DownloadCommunityDataListParam"},
             {"nn_olv", "GetAppData__Q3_2nn3olv23DownloadedCommunityDataCFPUcPUiUi"},
             {"nn_olv", "GetTitleText__Q3_2nn3olv23DownloadedCommunityDataCFPwUi"}});
    constexpr uint32_t obj = kData + 0x600, out = kData + 0x700;
    const auto junk = [&] {
        for (uint32_t i = 0; i < 40; i += 4) rig.wr(obj + i, 0x41414141);
        rig.wr(out, 0x77777777);
        rig.wr(out + 4, 0x66666666);
    };
    junk();
    rig.call("__ct__Q3_2nn4boss8DataNameFv", {obj});
    test::require(rig.r3() == obj && rig.rd(obj) == 0 && rig.rd(obj + 28) == 0 &&
                      rig.rd(obj + 32) == 0x41414141,
                  "DataName: an empty 32-byte string, nothing past it");
    junk();
    rig.call("Read__Q3_2nn4boss6NsDataFPLPvUi", {obj, out, obj, 64});
    test::require(rig.rd(out) == 0 && rig.rd(out + 4) == 0, "NsData::Read: the s64 read count is 0");
    junk();
    rig.call("GetDataList__Q3_2nn4boss7StorageCFPQ3_2nn4boss8DataNameUiPUiT2", {obj, obj, 8, out, 0});
    test::require(rig.r3() == 0 && rig.rd(out) == 0 && rig.rd(out + 4) == 0x66666666,
                  "GetDataList: count 0");
    junk();
    rig.call("DownloadCommunityDataList__Q2_2nn3olvFPQ3_2nn3olv23DownloadedCommunityDataPUiUiPCQ3_2nn3olv30DownloadCommunityDataListParam",
             {obj, out, 4, obj});
    test::require(rig.r3() == 0xA1103000u && rig.rd(out) == 0, "community list: zero entries, failure");
    junk();
    rig.call("GetAppData__Q3_2nn3olv23DownloadedCommunityDataCFPUcPUiUi", {obj, obj, out, 64});
    test::require(rig.r3() == 0xA1103000u && rig.rd(out) == 0, "community app data: size 0, failure");
    junk();
    rig.call("GetTitleText__Q3_2nn3olv23DownloadedCommunityDataCFPwUi", {obj, out, 8});
    test::require(rig.r3() == 0xA1103000u && rig.rd(out) == 0x00007777, "title text: empty string, failure");
    junk();
    rig.call("GetTitleText__Q3_2nn3olv23DownloadedCommunityDataCFPwUi", {obj, out, 0});
    test::require(rig.rd(out) == 0x77777777, "title text: a zero-length buffer is not written");
}

void test_offline_social() {
    Rig rig({{"nn_boss", "__ct__Q3_2nn4boss7TitleIDFUL"}, {"nn_boss", "__ct__Q3_2nn4boss7StorageFv"},
             {"nn_boss", "Wait__Q3_2nn4boss4TaskFUiQ3_2nn4boss13TaskWaitState"},
             {"nn_boss", "GetUnreadDataList__Q3_2nn4boss7StorageCFPQ3_2nn4boss8DataNameUiPUiT2"},
             {"nn_boss", "Read__Q3_2nn4boss6NsDataFPLPvUi"},
             {"nn_olv", "DownloadCommentDataList__Q2_2nn3olvFPQ3_2nn3olv21DownloadedCommentDataPUiUiPCQ3_2nn3olv28DownloadCommentDataListParam"},
             {"nn_act", "GetDeviceHash__Q2_2nn3actFPUL"}, {"nn_ac", "GetAssignedAddress__Q2_2nn2acFPUl"}});
    constexpr uint32_t obj = kData + 0x600, out = kData + 0x700;
    rig.call("__ct__Q3_2nn4boss7TitleIDFUL", {obj, 0, 0x00050000, 0x10171F00});
    test::require(rig.r3() == obj && rig.rd(obj) == 0x00050000 && rig.rd(obj + 4) == 0x10171F00,
                  "TitleID(u64): returns this, keeps the r5:r6 id");
    rig.call("__ct__Q3_2nn4boss7StorageFv", {obj});
    test::require(rig.r3() == obj, "constructors return this");
    rig.call("Wait__Q3_2nn4boss4TaskFUiQ3_2nn4boss13TaskWaitState", {obj, 100, 1});
    test::require(rig.r3() == 1, "Task::Wait is over at once");
    rig.wr(out, 77);
    rig.call("GetUnreadDataList__Q3_2nn4boss7StorageCFPQ3_2nn4boss8DataNameUiPUiT2", {obj, kData + 0x800, 8, out, 0});
    test::require(rig.r3() == 0 && rig.rd(out) == 0, "SpotPass storage: zero entries");
    rig.wr(out, 77);
    rig.call("Read__Q3_2nn4boss6NsDataFPLPvUi", {obj, out, kData + 0x800, 64});
    test::require(rig.r3() != 0 && rig.rd(out) == 0, "NsData::Read: nothing read, failure");
    rig.wr(out, 77);
    rig.call("DownloadCommentDataList__Q2_2nn3olvFPQ3_2nn3olv21DownloadedCommentDataPUiUiPCQ3_2nn3olv28DownloadCommentDataListParam",
             {kData + 0x800, out, 4, obj});
    test::require(rig.r3() == 0xA1103000u && rig.rd(out) == 0, "Miiverse list: zero entries and a failure");
    rig.wr(out, 1);
    rig.wr(out + 4, 2);
    rig.call("GetDeviceHash__Q2_2nn3actFPUL", {out});
    test::require(rig.r3() == 0 && rig.rd(out) == 0 && rig.rd(out + 4) == 0, "device hash 0");
    rig.wr(out, 5);
    rig.call("GetAssignedAddress__Q2_2nn2acFPUl", {out});
    test::require(rig.r3() != 0 && rig.rd(out) == 0, "offline: no address, failure");
}

void test_zlib_one_shot() {
    Rig rig({{"zlib125", "compress"}, {"zlib125", "uncompress"}});
    constexpr uint32_t src = kData + 0x2000, packed = kData + 0x3000, len = kData + 0x4000,
                       back = kData + 0x5000, len2 = kData + 0x4010;
    std::string text;
    for (int i = 0; i < 64; ++i) text += "pushmo-block ";
    rig.str(src, text);
    const uint32_t n = static_cast<uint32_t>(text.size());
    rig.wr(len, 0x800);
    rig.call("compress", {packed, len, src, n});
    test::require(rig.r3() == 0, "compress: Z_OK");
    const uint32_t packed_size = rig.rd(len);
    test::require(packed_size > 0 && packed_size < n, "compress: *destLen = packed size, smaller than input");
    rig.wr(len2, 0x1000);
    rig.call("uncompress", {back, len2, packed, packed_size});
    test::require(rig.r3() == 0 && rig.rd(len2) == n, "uncompress: Z_OK and the original size");
    bool same = true;
    for (uint32_t i = 0; i < n; ++i) same &= rig.image.memory.read8(back + i, 0) == static_cast<uint8_t>(text[i]);
    test::require(same, "uncompress restores the bytes");
    rig.wr(len2, 8);
    rig.wr(back + 0x2000, 0x77777777);
    rig.call("uncompress", {back + 0x2000, len2, packed, packed_size});
    test::require(static_cast<int32_t>(rig.r3()) == Z_BUF_ERROR && rig.rd(len2) == 8 &&
                      rig.rd(back + 0x2000) == 0x77777777,
                  "uncompress into a short buffer: Z_BUF_ERROR, nothing written");
}
}  // namespace

int main() {
    test_every_new_import_is_bound();
    test_padscore_wpad();
    test_small_answers();
    test_default_heap_allocator();
    test_ghs_ftrylock();
    test_ghs_ftrylock_contended();
    test_fs_user_data_free_space_calendar();
    test_fs_remove_rename();
    test_offline_social();
    test_offline_social_outputs();
    test_fs_append_file();
    test_zlib_one_shot();
    std::puts("pushmo_hle_test ok");
    return 0;
}
