#include "runtime/cafe_coreinit.h"
#include "runtime/dynamic_rpl.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using nwii::runtime::RplLoadLayout;
using nwii::runtime::RplLinkedModule;
using nwiiu::analyzer::Relocation;
using nwiiu::analyzer::RpxImage;
using nwiiu::analyzer::Section;
using nwiiu::analyzer::Symbol;

constexpr uint32_t kOldText = 0x02000000;
constexpr uint32_t kOldSyscall = 0x02001000;
constexpr uint32_t kOldData = 0x10000000;
constexpr uint32_t kOldBss = 0x10000100;
constexpr uint32_t kCodeBase = 0x00010000;
constexpr uint32_t kDataBase = 0x00200000;

RpxImage make_image() {
    namespace analyzer = nwiiu::analyzer;
    RpxImage image;
    image.entry_point = kOldText;
    image.sections.push_back(Section{});

    std::vector<uint8_t> text(16, 0xFF);
    text[4] = 0x48;
    text[5] = 0x00;
    text[6] = 0x00;
    text[7] = 0x01;
    image.sections.push_back(
        {1, ".text", analyzer::kShtProgbits,
         analyzer::kShfAlloc | analyzer::kShfExec, kOldText, 16, 16,
         0, 0, 4, 0, std::move(text)});
    image.sections.push_back(
        {2, ".rodata", analyzer::kShtProgbits,
         analyzer::kShfAlloc, kOldData, 8, 8, 0, 0, 4, 0,
         std::vector<uint8_t>(8)});
    image.sections.push_back(
        {3, ".bss", analyzer::kShtNobits,
         analyzer::kShfAlloc | analyzer::kShfWrite, kOldBss, 0, 8,
         0, 0, 4, 0, {}});
    image.sections.push_back(
        {4, ".syscall", analyzer::kShtProgbits,
         analyzer::kShfAlloc | analyzer::kShfExec, kOldSyscall, 8, 8,
         0, 0, 4, 0, std::vector<uint8_t>(8)});

    image.symbols.push_back({0, "$UNDEF", 0, 0, 0x11, 0, 0});
    image.symbols.push_back({1, "$DATA", kOldData, 0, 0x01, 0, 2});
    image.symbols.push_back({2, "$TEXT", kOldText, 0, 0x12, 0, 1});
    image.symbols.push_back({3, "optional_object", 0, 0, 0x21, 0, 0});

    image.relocations.push_back(
        {1, kOldText, analyzer::kRppcAddr32, 1, "$DATA", 0x100, kOldBss});
    image.relocations.push_back(
        {1, kOldText + 4, analyzer::kRppcRel24, 2, "$TEXT", 0x1000,
         kOldSyscall});
    image.relocations.push_back(
        {1, kOldText + 8, analyzer::kRppcAddr32, 0, "$UNDEF", 0, 0});
    image.relocations.push_back(
        {1, kOldText + 12, analyzer::kRppcAddr32, 3, "optional_object", 0,
         0});
    return image;
}

RplLoadLayout make_layout() {
    return {kCodeBase, 0x00120000, kDataBase, 0x00300000,
            0x00400000, 0x00500000, {}};
}

const nwii::runtime::RplMappedSegment& segment_at(
    const RplLinkedModule& module, uint32_t address) {
    const auto found = std::find_if(
        module.segments.begin(), module.segments.end(),
        [address](const auto& segment) { return segment.address == address; });
    if (found == module.segments.end()) {
        throw std::runtime_error("expected mapped RPL segment is missing");
    }
    return *found;
}

uint32_t read_be32(const std::vector<uint8_t>& data, size_t offset) {
    return static_cast<uint32_t>(data.at(offset)) << 24 |
           static_cast<uint32_t>(data.at(offset + 1)) << 16 |
           static_cast<uint32_t>(data.at(offset + 2)) << 8 |
           static_cast<uint32_t>(data.at(offset + 3));
}

void test_cross_section_anchors_and_undefined_zeros() {
    const RplLinkedModule linked = nwii::runtime::link_rpl_image(
        make_image(), "fixture", {}, make_layout());
    const auto& text = segment_at(linked, kCodeBase);
    const auto& syscall = segment_at(linked, kCodeBase + 0x1000);

    test::require(read_be32(text.initial_data, 0) == kDataBase + 0x100,
                  "$DATA addend resolves into the allocated .bss section");
    test::require(linked.branch_overrides.at(kCodeBase + 4) ==
                      kCodeBase + 0x1000 &&
                      syscall.permissions.executable,
                  "$TEXT branch resolves to executable .syscall across a gap");
    test::require(read_be32(text.initial_data, 8) == 0 &&
                      read_be32(text.initial_data, 12) == 0,
                  "the explicit null placeholder and unbound weak symbol resolve to zero");
}

void test_detached_target_and_unresolved_strong_symbol_are_rejected() {
    auto image = make_image();
    image.relocations[0].target_address = kOldData + 0x80;
    test::require_throws(
        [&] {
            (void)nwii::runtime::link_rpl_image(image, "gap", {},
                                                make_layout());
        },
        "outside its mapped segment sections",
        "local relocation targets in segment gaps are rejected");

    image = make_image();
    image.symbols[3].name = "required_object";
    image.symbols[3].info = 0x11;
    test::require_throws(
        [&] {
            (void)nwii::runtime::link_rpl_image(image, "unresolved", {},
                                                make_layout());
        },
        "target section is not mapped",
        "undefined strong symbols are not silently treated as null");
}

void test_compact_export_table_preserves_absolute_symbols() {
    namespace analyzer = nwiiu::analyzer;
    auto image = make_image();
    constexpr uint32_t kExports = 0xC0000000;
    constexpr uint32_t kAbsolute = 0x02475650;
    const std::vector<uint8_t> exports{
        0, 0, 0, 2, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 24,
        0, 0, 0, 0, 0, 0, 0, 33,
        'e', 'x', 't', 'e', 'r', 'n', 'a', 'l', 0, 'e', 'n', 't', 'r', 'y', 0,
    };
    image.sections.push_back(
        {5, ".fexports", analyzer::kShtRplExports,
         analyzer::kShfAlloc | analyzer::kShfExec, kExports,
         static_cast<uint32_t>(exports.size()), static_cast<uint32_t>(exports.size()),
         0, 0, 4, 0, exports});
    image.symbols.push_back({4, "external", kAbsolute, 0, 0x10, 0, 0xFFF1});
    image.relocations.push_back(
        {5, kExports + 8, analyzer::kRppcAddr32, 4, "external", 0, kAbsolute});
    image.relocations.push_back(
        {5, kExports + 16, analyzer::kRppcAddr32, 2, "$TEXT", 0, kOldText});
    const auto linked = nwii::runtime::link_rpl_image(
        image, "compact-exports", {}, make_layout());
    test::require(linked.exports.functions.at("external") == kAbsolute &&
                      linked.exports.functions.at("entry") == kCodeBase,
                  "WUT export table keeps absolute and rebases local addresses");
}

// asa: a Unity plugin RPL imports coreinit data (_iob, MEMAllocFromDefaultHeapEx). Such an import is bound
// to the RPX's own data-import slot (system_data_providers), so all modules share one variable.
void test_system_data_import_binds_to_the_rpx_slot() {
    namespace analyzer = nwiiu::analyzer;
    auto image = make_image();
    constexpr uint32_t kDimport = 0xC0001000;
    constexpr uint32_t kRpxSlot = 0x10203040;
    image.sections.push_back(
        {5, ".dimport_coreinit", analyzer::kShtRplImports, analyzer::kShfAlloc, kDimport, 16, 16,
         0, 0, 4, 0, std::vector<uint8_t>(16)});
    image.symbols.push_back({4, "_iob", kDimport + 8, 0, 0x11, 0, 5});
    image.imports.push_back({"coreinit", {}, {4}});
    image.relocations[2] = {1, kOldText + 8, analyzer::kRppcAddr32, 4, "_iob", 0, kDimport + 8};
    test::require_throws(
        [&] { (void)nwii::runtime::link_rpl_image(image, "plugin", {}, make_layout()); },
        "unresolved RPL data import coreinit::_iob",
        "without a provider the system data import is refused");

    nwii::runtime::ExecutionImage rpx;
    rpx.data_imports[{"coreinit", "_iob"}] = kRpxSlot;
    rpx.data_imports[{"nn_act", "other"}] = kRpxSlot + 0x40;
    const auto providers = nwii::runtime::system_data_providers(rpx);
    test::require(providers.at("coreinit").data.at("_iob") == kRpxSlot &&
                      providers.at("coreinit").functions.empty() &&
                      providers.at("nn_act").data.at("other") == kRpxSlot + 0x40,
                  "providers carry the RPX data slots per module, no functions");
    const auto linked = nwii::runtime::link_rpl_image(image, "plugin", providers, make_layout());
    test::require(read_be32(segment_at(linked, kCodeBase).initial_data, 8) == kRpxSlot,
                  "the plugin's reference resolves to the RPX's _iob slot");
    test::require(nwii::runtime::resolve_cafe_libs("code", "/t/Game/content") == "/t/Game/code" &&
                      nwii::runtime::resolve_cafe_libs("/abs/rpls", "/t/Game/content") == "/abs/rpls",
                  "NWIIU_CAFE_LIBS: relative = from the title folder, absolute as given");
}

void test_cafe_libs_lifecycle() {
    namespace runtime = nwii::runtime;
    test::TempDir dir;
    auto bytes = test::build_test_rpx();
    test::put_be32(bytes, 24, kOldText + 12); // Entry after the fixture's REL24 sites.
    test::write_bytes(dir.path() / "demo.rpl", bytes);
    test::require_throws(
        [&] { (void)runtime::resolve_rpl_path(dir.path(), "../demo.rpl"); },
        "invalid RPL module name", "module names cannot traverse directories");

    runtime::ExecutionImage image;
    image.entry_point = kOldText;
    image.stack_base = 0x4FFF0000;
    image.stack_top = 0x50000000;
    image.memory.map(image.stack_base, 0x10000, {true, true, false});
    image.memory.map(kOldText, 4, {true, false, true});
    image.memory.patch32(kOldText, 0x60000000); // nop after the guest call
    image.memory.map(kOldData, 16, {true, true, false});
    image.memory.write32(kOldData, 0x64656D6F, 0); // "demo"
    constexpr uint32_t acquire = 0xC0002000;
    constexpr uint32_t release = 0xC0002004;
    image.imports[acquire] = {"coreinit", "OSDynLoad_Acquire"};
    image.imports[release] = {"coreinit", "OSDynLoad_Release"};
    setenv("NWIIU_CAFE_LIBS", dir.path().c_str(), 1);
    runtime::Machine machine(image);
    unsetenv("NWIIU_CAFE_LIBS");

    // Keep the fixture's compressed text, relocations and HLE import. Give
    // the entry point a tiny body that records the reason and succeeds.
    const uint32_t entry = 0x04000000 + 12;
    image.memory.patch32(entry, 0x90870000);      // stw r4,0(r7)
    image.memory.patch32(entry + 4, 0x38600000);  // li r3,0
    image.memory.patch32(entry + 8, 0x4E800020);  // blr
    auto& cpu = machine.main_context();
    const auto invoke = [&](uint32_t pc, uint32_t argument, uint32_t reason) {
        cpu.pc = pc;
        cpu.lr = kOldText;
        cpu.gpr[3] = argument;
        cpu.gpr[4] = kOldData + 8;
        cpu.gpr[7] = kOldData + 12;
        image.memory.write32(kOldData + 12, 0, 0);
        const auto stop = machine.run(reason ? 4 : 1, 1);
        test::require(stop.category == runtime::StopCategory::instruction_budget &&
                          cpu.pc == kOldText + 4 &&
                          image.memory.read32(kOldData + 12, 0) == reason,
                      "module entry runs only on first acquire and final release");
    };
    invoke(acquire, kOldData, 1);
    const uint32_t handle = image.memory.read32(kOldData + 8, 0);
    test::require(handle != 0 && cpu.gpr[3] == 0, "acquire returns a module handle");
    invoke(acquire, kOldData, 0);
    test::require(handle == image.memory.read32(kOldData + 8, 0) && cpu.gpr[3] == 0,
                  "repeated acquire retains the same module");
    invoke(release, handle, 0);
    invoke(release, handle, 2);
    image.memory.patch32(entry + 4, 0x38600001); // li r3,1
    invoke(acquire, kOldData, 1);
    test::require(cpu.gpr[3] == 0xBAD10023 && image.memory.read32(kOldData + 8, 0) == 0,
                  "failed module entry leaves no acquired handle");
}
} // namespace

int main() {
    test_cross_section_anchors_and_undefined_zeros();
    test_detached_target_and_unresolved_strong_symbol_are_rejected();
    test_compact_export_table_preserves_absolute_symbols();
    test_system_data_import_binds_to_the_rpx_slot();
    test_cafe_libs_lifecycle();
}
