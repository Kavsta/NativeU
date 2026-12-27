// snd_user AXFX layer and the setup / offline boot stubs (synthetic images).
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {
using nwii::runtime::ExecutionImage;
using nwii::runtime::ExecutionStop;
using nwii::runtime::ImportTarget;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
namespace abi = nwii::runtime::abi;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kImportBase = 0xC0001000;

bool in_return(uint32_t pc) { return pc >= kReturn && pc < kReturn + 0x20; }

using Names = std::vector<std::pair<std::string, std::string>>;

struct Rig {
    ExecutionImage image;
    std::map<std::string, uint32_t> address;
    std::unique_ptr<Machine> machine;

    explicit Rig(const Names& imports) {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        std::array<uint8_t, 0x20> nops{};
        for (size_t i = 0; i < nops.size(); i += 4) nops[i] = 0x60;
        image.memory.map(kReturn, nops.size(), {true, false, true},
                         {nops.data(), nops.size()});
        image.memory.map(kData, 0x10000, {true, true, false});
        uint32_t next = kImportBase;
        for (const auto& [module, symbol] : imports) {
            address[module + "::" + symbol] = next;
            image.imports.emplace(next, ImportTarget{module, symbol});
            next += 4;
        }
        machine = std::make_unique<Machine>(image);
    }
    ExecutionStop call(const std::string& module, const std::string& symbol,
                       std::array<uint32_t, 6> args = {}) {
        auto& cpu = machine->main_context();
        cpu.running = true;
        cpu.pc = address.at(module + "::" + symbol);
        cpu.lr = kReturn;
        for (size_t i = 0; i < args.size(); ++i) cpu.gpr[i + 3] = args[i];
        const auto stop = machine->run(1, 1);
        test::require(stop.category != StopCategory::missing_hle &&
                          stop.category != StopCategory::guest_fault,
                      (symbol + " is handled").c_str());
        return stop;
    }
    uint32_t r3() { return machine->main_context().gpr[3]; }
    uint32_t rd(uint32_t a) { return image.memory.read32(a, 0); }
    void wr(uint32_t a, uint32_t v) { image.memory.write32(a, v, 0); }
};

void test_snd_user_fx() {
    Names names = {{"snd_user", "AXFXSetHooks"}, {"snd_user", "AXFXGetHooks"},
                   {"snd_user", "AXFX2SetMemAllocFns"},
                   {"snd_user", "AXFX2GetMemAllocFns"}};
    for (const char* fx : {"ReverbHiExp", "ReverbStdExp", "ChorusExp", "DelayExp",
                           "MultiChReverb", "MultiChChorus", "MultiChDelay"}) {
        for (const char* suffix : {"Init", "Shutdown", "GetMemSize", "Callback",
                                   "Settings", "SettingsUpdate"}) {
            names.push_back({"snd_user", std::string("AXFX") + fx + suffix});
        }
    }
    Rig rig(names);
    rig.call("snd_user", "AXFXSetHooks", {0x02001000, 0x02002000});
    rig.call("snd_user", "AXFXGetHooks", {kData, kData + 4});
    test::require(rig.rd(kData) == 0x02001000 && rig.rd(kData + 4) == 0x02002000,
                  "AXFXGetHooks returns the hooks set");
    rig.call("snd_user", "AXFX2GetMemAllocFns", {kData, kData + 4});
    test::require(rig.rd(kData) == 0 && rig.rd(kData + 4) == 0,
                  "AXFX2 allocators are separate and start empty");
    rig.call("snd_user", "AXFXReverbHiExpGetMemSize", {kData + 0x100});
    test::require(rig.r3() != 0, "GetMemSize is non-zero");
    rig.call("snd_user", "AXFXReverbHiExpInit", {kData + 0x100});
    test::require(rig.r3() == 1, "Init succeeds");

    // AUXCBSAMPLEDATA at kData+0x200: three channel pointers, info at +0x20.
    constexpr uint32_t data = kData + 0x200;
    constexpr uint32_t samples = kData + 0x1000;
    for (uint32_t channel = 0; channel < 6; ++channel) {
        rig.wr(data + channel * 4, samples + channel * 0x400);
        for (uint32_t i = 0; i < 0x100; ++i) {
            rig.wr(samples + channel * 0x400 + i * 4, 0x1234);
        }
    }
    rig.wr(data + 0x20, 3);
    rig.wr(data + 0x24, 144);
    rig.call("snd_user", "AXFXReverbHiExpCallback", {data, kData + 0x100});
    test::require(rig.rd(samples) == 0 && rig.rd(samples + 2 * 0x400 + 143 * 4) == 0 &&
                      rig.rd(samples + 2 * 0x400 + 144 * 4) == 0x1234 &&
                      rig.rd(samples + 3 * 0x400) == 0x1234,
                  "Exp callback clears the three wet channels for numSamples");
    rig.wr(kData + 0x300, 6);
    rig.wr(kData + 0x304, 96);
    rig.call("snd_user", "AXFXMultiChReverbCallback", {data, kData + 0x100, kData + 0x300});
    test::require(rig.rd(samples + 5 * 0x400 + 95 * 4) == 0 &&
                      rig.rd(samples + 5 * 0x400 + 96 * 4) == 0x1234,
                  "MultiCh callback clears six channels from the channel info");
}

void test_boot_setup_and_offline_stubs() {
    Rig rig({{"vpad", "VPADInit"}, {"vpad", "VPADShutdown"},
             {"vpad", "VPADSetStickOrigin"}, {"vpad", "VPADSetCrossStickEmulationParamsL"},
             {"padscore", "KPADReset"}, {"padscore", "WPADRegisterAllocator"},
             {"padscore", "WPADGetInfoAsync"}, {"proc_ui", "ProcUISetBucketStorage"},
             {"gx2", "GX2SetDebugMode"}, {"gx2", "GX2RInvalidateSurface"},
             {"gx2", "GX2RCreateSurfaceUserMemory"},
             {"coreinit", "OSGetForegroundBucket"},
             {"coreinit", "OSGetForegroundBucketFreeArea"},
             {"coreinit", "OSIsThreadSuspended"}, {"coreinit", "__gh_errno_ptr"},
             {"coreinit", "__gh_set_errno"},
             {"snd_core", "AXGetDeviceFinalOutput"},
             {"nn_ac", "ConnectAsync__Q2_2nn2acFv"},
             {"nn_ac", "IsApplicationConnected__Q2_2nn2acFPb"},
             {"nn_ac", "GetStatus__Q2_2nn2acFPQ3_2nn2ac6Status"},
             {"nn_nfp", "Initialize__Q2_2nn3nfpFv"}, {"nn_nfp", "Restore__Q2_2nn3nfpFv"},
             {"nn_olv", "SetSearchKey__Q3_2nn3olv19UploadPostDataParamFPCwUc"},
             {"nn_olv", "SetSearchKey__Q3_2nn3olv25DownloadPostDataListParamFPCw"},
             {"nn_olv", "SetTopicTag__Q3_2nn3olv19UploadPostDataParamFPCw"},
             {"nn_olv", "GetMiiData__Q3_2nn3olv18DownloadedDataBaseCFP12FFLStoreData"}});
    for (const auto& [module, symbol] :
         std::vector<std::pair<std::string, std::string>>{
             {"vpad", "VPADInit"}, {"vpad", "VPADShutdown"},
             {"vpad", "VPADSetStickOrigin"}, {"vpad", "VPADSetCrossStickEmulationParamsL"},
             {"padscore", "KPADReset"}, {"padscore", "WPADRegisterAllocator"},
             {"proc_ui", "ProcUISetBucketStorage"}, {"gx2", "GX2SetDebugMode"},
             {"gx2", "GX2RInvalidateSurface"}}) {
        rig.call(module, symbol, {kData, 1, 2, 3});
    }
    // 64x64 RGBA8 2D surface, linear-aligned tiling.
    constexpr uint32_t surface = kData + 0x800;
    const uint32_t fields[] = {1, 64, 64, 1, 1, 0x1A, 0, 0};
    for (uint32_t i = 0; i < 8; ++i) rig.wr(surface + i * 4, fields[i]);
    rig.wr(surface + 0x30, 4);
    rig.call("gx2", "GX2RCreateSurfaceUserMemory",
             {surface, kData + 0x4000, kData + 0x8000, (1u << 29) | (1u << 30) | 0x14});
    test::require(rig.r3() == 1 && rig.rd(surface + 0x1C) == 0x14 &&
                      rig.rd(surface + 0x20) >= 64 * 64 * 4 &&
                      rig.rd(surface + 0x24) == kData + 0x4000 &&
                      rig.rd(surface + 0x2C) == kData + 0x8000 &&
                      in_return(rig.machine->main_context().pc),
                  "GX2RCreateSurfaceUserMemory sizes the surface and keeps user pointers");
    rig.call("coreinit", "OSGetForegroundBucketFreeArea", {kData, kData + 4});
    test::require(rig.r3() == 1 && rig.rd(kData) == abi::kFgHeap &&
                      rig.rd(kData + 4) == abi::kFgEnd - abi::kFgHeap,
                  "foreground bucket is the mapped FG range");
    rig.call("coreinit", "OSGetForegroundBucket", {0, 0});
    test::require(rig.r3() == 1, "null outputs are allowed");
    rig.wr(kData + 0x100 + abi::kOsThreadSuspendOffset, 2);
    rig.call("coreinit", "OSIsThreadSuspended", {kData + 0x100});
    test::require(rig.r3() == 1, "suspend count > 0 is suspended");
    rig.wr(kData + 0x100 + abi::kOsThreadSuspendOffset, 0);
    rig.call("coreinit", "OSIsThreadSuspended", {kData + 0x100});
    test::require(rig.r3() == 0, "suspend count 0 is not");
    rig.call("coreinit", "__gh_set_errno", {34});
    rig.call("coreinit", "__gh_errno_ptr");
    test::require(rig.rd(rig.r3()) == 34, "__gh_errno_ptr points at the errno __gh_set_errno writes");
    rig.call("padscore", "WPADGetInfoAsync", {1, kData, 0});
    test::require(rig.r3() == 0xFFFFFFFFu, "no Wii remote: WPAD_ERR_NO_CONTROLLER");
    rig.call("snd_core", "AXGetDeviceFinalOutput", {0, kData + 0x2000, 0x1000, kData + 0x40});
    test::require(rig.r3() == 0 && rig.rd(kData + 0x40) == 2 && rig.rd(kData + 0x50) != 0,
                  "final output reports a silent stereo frame");
    rig.call("snd_core", "AXGetDeviceFinalOutput", {0, kData + 0x2000, 4, kData + 0x40});
    test::require(rig.r3() == static_cast<uint32_t>(-11), "short buffer is refused");
    rig.call("nn_ac", "ConnectAsync__Q2_2nn2acFv");
    test::require(rig.r3() == 0, "ConnectAsync is accepted");
    rig.image.memory.write8(kData + 0x60, 1, 0);
    rig.call("nn_ac", "IsApplicationConnected__Q2_2nn2acFPb", {kData + 0x60});
    test::require(rig.image.memory.read8(kData + 0x60, 0) == 0, "never connected offline");
    rig.call("nn_ac", "GetStatus__Q2_2nn2acFPQ3_2nn2ac6Status", {kData + 0x64});
    test::require(rig.rd(kData + 0x64) == 0xFFFFFFFFu, "status reports failure");
    rig.call("nn_nfp", "Initialize__Q2_2nn3nfpFv");
    rig.call("nn_nfp", "Restore__Q2_2nn3nfpFv");
    test::require(rig.r3() != 0, "Restore without a tag fails like Mount");
    rig.call("nn_olv", "SetTopicTag__Q3_2nn3olv19UploadPostDataParamFPCw", {kData, kData});
    test::require(rig.r3() == 0, "topic tag accepted");
    rig.call("nn_olv", "GetMiiData__Q3_2nn3olv18DownloadedDataBaseCFP12FFLStoreData",
             {kData, kData + 0x80});
    test::require(rig.r3() == 0xC1106800u, "no Mii in a downloaded post");
}
} // namespace

// snd_core and sndcore2 are the same library to a title: handlers first
// written for sndcore2 imports serve snd_core imports too.
void test_snd_core_aliases() {
    Rig rig({{"snd_core", "AXCheckVoiceOffsets"}, {"sndcore2", "AXCheckVoiceOffsets"},
             {"snd_core", "AXVoiceIsProtected"}});
    rig.call("snd_core", "AXCheckVoiceOffsets", {kData});
    test::require(rig.r3() == 1, "snd_core AXCheckVoiceOffsets");
    rig.call("sndcore2", "AXCheckVoiceOffsets", {kData});
    test::require(rig.r3() == 1, "sndcore2 AXCheckVoiceOffsets");
}

int main() {
    test_snd_core_aliases();
    test_snd_user_fx();
    test_boot_setup_and_offline_stubs();
    return 0;
}
