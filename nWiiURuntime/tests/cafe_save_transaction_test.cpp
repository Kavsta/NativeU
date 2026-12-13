#include "runtime/cafe_filesystem.h"
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "runtime/save_journal.h"
#include "test_support.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {
namespace fs = std::filesystem;
using nwii::runtime::CPUContext;
using nwii::runtime::CafeFilesystem;
using nwii::runtime::CafeRuntime;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::SaveJournal;
using nwii::runtime::StopCategory;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kImportBase = 0xC0010000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kClient = kData;
constexpr uint32_t kCommand = kData + 0x1000;
constexpr uint32_t kPath = kData + 0x2000;
constexpr uint32_t kMode = kData + 0x2400;
constexpr uint32_t kHandle = kData + 0x2500;
constexpr uint32_t kBuffer = kData + 0x2600;
constexpr uint32_t kAllErrors = 0xFFFFFFFF;
constexpr int32_t kOk = 0;
constexpr int32_t kAlreadyOpen = -4;
constexpr int32_t kStatusAccess = -9;
constexpr int32_t kStatusFull = -12;
constexpr int32_t kStatusUnsupported = -14;

constexpr std::array<std::pair<std::string_view, std::string_view>, 19>
    kImports{{
        {"coreinit", "FSAddClient"},
        {"coreinit", "FSCloseDir"},
        {"coreinit", "FSCloseFile"},
        {"coreinit", "FSFlushQuota"},
        {"coreinit", "FSInit"},
        {"coreinit", "FSInitCmdBlock"},
        {"coreinit", "FSGetStat"},
        {"coreinit", "FSGetStatFile"},
        {"coreinit", "FSOpenFile"},
        {"coreinit", "FSReadFile"},
        {"coreinit", "FSSetPosFile"},
        {"coreinit", "FSWriteFile"},
        {"nn_save", "SAVEFlushQuota"},
        {"nn_save", "SAVEInit"},
        {"nn_save", "SAVEInitSaveDir"},
        {"nn_save", "SAVEOpenDir"},
        {"nn_save", "SAVEOpenFile"},
        {"nn_save", "SAVERollbackQuota"},
        {"nn_save", "SAVEShutdown"},
    }};

void write_file(const fs::path& path, std::string_view value) {
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    test::require(output.is_open(), "open fixture file");
    output.write(value.data(), static_cast<std::streamsize>(value.size()));
    test::require(output.good(), "write fixture file");
}

std::string read_file(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{input},
            std::istreambuf_iterator<char>{}};
}

using Manifest = std::map<std::string, std::string>;

Manifest manifest(const fs::path& root) {
    Manifest result;
    std::error_code error;
    fs::recursive_directory_iterator iterator(root, error);
    const fs::recursive_directory_iterator end;
    test::require(!error, "open manifest root");
    while (iterator != end) {
        if (iterator->is_regular_file(error)) {
            test::require(!error, "stat manifest file");
            result.emplace(iterator->path().lexically_relative(root).generic_string(),
                           read_file(iterator->path()));
        }
        iterator.increment(error);
        test::require(!error, "enumerate manifest");
    }
    return result;
}

void require_no_staging_artifacts(const fs::path& quota_directory) {
    for (const auto& entry : fs::directory_iterator(quota_directory)) {
        const auto name = entry.path().filename().string();
        test::require(!name.starts_with(".gen-stage-") &&
                          !name.starts_with(".HEAD.tmp-"),
                      "recovery removes stale generation and HEAD staging paths");
    }
}

void test_journal_commit_rollback_recovery_and_quota_isolation() {
    test::TempDir temp;
    const auto root = temp.path() / "saves";
    const auto legacy_account_1 = root / "slot-1";
    const auto legacy_account_2 = root / "slot-2";
    const auto legacy_common = root / "common";
    write_file(legacy_account_1 / "profile.bin", "A");
    write_file(legacy_account_1 / "delete.bin", "delete");
    write_file(legacy_account_1 / "rename.bin", "rename");
    write_file(legacy_account_2 / "profile.bin", "account-2");
    write_file(legacy_common / "shared.bin", "common-A");

    fs::path workspace_1;
    fs::path workspace_common;
    {
        SaveJournal journal(root);
        const auto account_1 = journal.open_quota("account-1", legacy_account_1);
        const auto account_2 = journal.open_quota("account-2", legacy_account_2);
        const auto common = journal.open_quota("common", legacy_common);
        test::require(static_cast<bool>(account_1) &&
                          static_cast<bool>(account_2) &&
                          static_cast<bool>(common),
                      "initialize two account quotas and the common quota");
        workspace_1 = account_1.workspace;
        workspace_common = common.workspace;

        {
            SaveJournal competing_process(root);
            const auto denied = competing_process.open_quota(
                "account-1", legacy_account_1);
            test::require(!denied &&
                              denied.error ==
                                  std::errc::device_or_resource_busy,
                          "a second process cannot recover an active root");
        }

        write_file(workspace_1 / "profile.bin", "B");
        fs::remove(workspace_1 / "delete.bin");
        fs::rename(workspace_1 / "rename.bin", workspace_1 / "renamed.bin");
        write_file(workspace_1 / "new.bin", "new");
        const std::array open_writers{workspace_1 / "profile.bin"};
        test::require(!journal.commit(
                          "account-1",
                          std::span<const fs::path>{open_writers}),
                      "flush publishes a whole account generation");

        write_file(workspace_1 / "profile.bin", "uncommitted");
        test::require(!journal.rollback("account-1"),
                      "rollback restores the previous committed generation");
        const auto rolled_back = journal.workspace("account-1");
        test::require(rolled_back &&
                          read_file(*rolled_back / "profile.bin") == "B" &&
                          !fs::exists(*rolled_back / "delete.bin") &&
                          read_file(*rolled_back / "renamed.bin") == "rename" &&
                          read_file(*rolled_back / "new.bin") == "new",
                      "rollback restores bytes, deletion, rename and creation");

        write_file(workspace_common / "shared.bin", "common-B");
        test::require(!journal.commit("common"),
                      "common quota commits separately");
    }

    // Legacy roots remain intact: adoption copies into the journal and never
    // moves or rewrites the old files.
    test::require(read_file(legacy_account_1 / "profile.bin") == "A" &&
                      fs::exists(legacy_account_1 / "delete.bin") &&
                      read_file(legacy_account_2 / "profile.bin") == "account-2" &&
                      read_file(legacy_common / "shared.bin") == "common-A",
                  "journal adoption preserves the original user data");

    {
        SaveJournal reopened(root);
        const auto account_1 =
            reopened.open_quota("account-1", legacy_account_1);
        const auto account_2 =
            reopened.open_quota("account-2", legacy_account_2);
        const auto common = reopened.open_quota("common", legacy_common);
        test::require(static_cast<bool>(account_1) &&
                          static_cast<bool>(account_2) &&
                          static_cast<bool>(common),
                      "reopen all journaled quotas");
        test::require(manifest(account_1.workspace) ==
                          Manifest{{"new.bin", "new"},
                                   {"profile.bin", "B"},
                                   {"renamed.bin", "rename"}} &&
                          manifest(account_2.workspace) ==
                              Manifest{{"profile.bin", "account-2"}} &&
                          manifest(common.workspace) ==
                              Manifest{{"shared.bin", "common-B"}},
                      "relaunch sees complete commits and isolated quotas");
    }
}

struct SimulatedCrash {};

void test_journal_disk_full_and_interrupted_publication() {
    test::TempDir temp;
    const auto disk_root = temp.path() / "disk-full";
    const auto disk_legacy = disk_root / "slot-3";
    write_file(disk_legacy / "state.bin", "A");
    {
        SaveJournal journal(
            disk_root, [](SaveJournal::FaultPoint point) {
                if (point == SaveJournal::FaultPoint::after_generation_staged) {
                    throw std::system_error(
                        std::make_error_code(std::errc::no_space_on_device));
                }
            });
        const auto opened = journal.open_quota("account-3", disk_legacy);
        test::require(static_cast<bool>(opened), "open disk-full fixture");
        write_file(opened.workspace / "state.bin", "B");
        const auto error = journal.commit("account-3");
        test::require(error == std::errc::no_space_on_device,
                      "simulated disk-full commit returns an error");
        test::require(!journal.rollback("account-3"),
                      "disk-full failure leaves rollback available");
    }
    {
        SaveJournal recovered(disk_root);
        const auto opened = recovered.open_quota("account-3", disk_legacy);
        test::require(static_cast<bool>(opened) &&
                          read_file(opened.workspace / "state.bin") == "A",
                      "relaunch after disk-full sees the old complete commit");
    }

    const auto before_root = temp.path() / "before-head";
    const auto before_legacy = before_root / "slot-4";
    write_file(before_legacy / "state.bin", "A");
    try {
        SaveJournal journal(
            before_root, [](SaveJournal::FaultPoint point) {
                if (point == SaveJournal::FaultPoint::before_head_publish) {
                    throw SimulatedCrash{};
                }
            });
        const auto opened = journal.open_quota("account-4", before_legacy);
        test::require(static_cast<bool>(opened), "open pre-publish fixture");
        write_file(opened.workspace / "state.bin", "B");
        (void)journal.commit("account-4");
        test::require(false, "pre-publish interruption was injected");
    } catch (const SimulatedCrash&) {
    }
    {
        SaveJournal recovered(before_root);
        const auto opened = recovered.open_quota("account-4", before_legacy);
        test::require(static_cast<bool>(opened) &&
                          read_file(opened.workspace / "state.bin") == "A",
                      "interruption before HEAD keeps the old generation");
        require_no_staging_artifacts(
            before_root / ".nwiiu-save-journal" / "account-4");
    }

    const auto staged_root = temp.path() / "staged-generation";
    const auto staged_legacy = staged_root / "slot-6";
    write_file(staged_legacy / "state.bin", "A");
    try {
        SaveJournal journal(
            staged_root, [](SaveJournal::FaultPoint point) {
                if (point == SaveJournal::FaultPoint::after_generation_staged) {
                    throw SimulatedCrash{};
                }
            });
        const auto opened = journal.open_quota("account-6", staged_legacy);
        test::require(static_cast<bool>(opened), "open staged-crash fixture");
        write_file(opened.workspace / "state.bin", "B");
        (void)journal.commit("account-6");
        test::require(false, "staged-generation interruption was injected");
    } catch (const SimulatedCrash&) {
    }
    {
        SaveJournal recovered(staged_root);
        const auto opened = recovered.open_quota("account-6", staged_legacy);
        test::require(static_cast<bool>(opened) &&
                          read_file(opened.workspace / "state.bin") == "A",
                      "interruption before generation rename keeps the old generation");
        require_no_staging_artifacts(
            staged_root / ".nwiiu-save-journal" / "account-6");
    }

    const auto sync_failure_root = temp.path() / "head-sync-failure";
    const auto sync_failure_legacy = sync_failure_root / "slot-7";
    write_file(sync_failure_legacy / "state.bin", "A");
    {
        SaveJournal journal(
            sync_failure_root, [](SaveJournal::FaultPoint point) {
                if (point ==
                    SaveJournal::FaultPoint::before_head_directory_sync) {
                    throw std::system_error(
                        std::make_error_code(std::errc::io_error));
                }
            });
        const auto opened =
            journal.open_quota("account-7", sync_failure_legacy);
        test::require(static_cast<bool>(opened), "open HEAD sync fixture");
        write_file(opened.workspace / "state.bin", "B");
        test::require(journal.commit("account-7") == std::errc::io_error,
                      "post-rename directory-sync failure is reported");
        test::require(journal.rollback("account-7") ==
                          std::errc::state_not_recoverable &&
                          journal.commit("account-7") ==
                              std::errc::state_not_recoverable,
                      "indeterminate HEAD cannot be rolled back or recommitted in-process");
    }
    {
        SaveJournal recovered(sync_failure_root);
        const auto opened = recovered.open_quota("account-7",
                                                  sync_failure_legacy);
        test::require(static_cast<bool>(opened) &&
                          read_file(opened.workspace / "state.bin") == "B",
                      "recovery reads the complete generation selected by the published HEAD");
    }

    const auto after_root = temp.path() / "after-head";
    const auto after_legacy = after_root / "slot-5";
    write_file(after_legacy / "state.bin", "A");
    {
        SaveJournal journal(
            after_root, [](SaveJournal::FaultPoint point) {
                if (point == SaveJournal::FaultPoint::after_head_publish) {
                    throw SimulatedCrash{};
                }
            });
        const auto opened = journal.open_quota("account-5", after_legacy);
        test::require(static_cast<bool>(opened), "open post-publish fixture");
        write_file(opened.workspace / "state.bin", "B");
        try {
            (void)journal.commit("account-5");
            test::require(false, "post-publish interruption was injected");
        } catch (const SimulatedCrash&) {
            test::require(journal.rollback("account-5") ==
                              std::errc::state_not_recoverable &&
                              journal.commit("account-5") ==
                              std::errc::state_not_recoverable,
                          "post-publication exception requires a fresh open");
        }
    }
    {
        SaveJournal recovered(after_root);
        const auto opened = recovered.open_quota("account-5", after_legacy);
        test::require(static_cast<bool>(opened) &&
                          read_file(opened.workspace / "state.bin") == "B",
                      "interruption after HEAD sees the new whole generation");
    }
}

ExecutionImage make_image() {
    ExecutionImage image;
    constexpr std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
    image.memory.map(kReturn, branch.size(), {true, false, true}, branch);
    image.memory.map(kData, 0x10000, {true, true, false});
    for (size_t index = 0; index < kImports.size(); ++index) {
        image.imports.emplace(
            kImportBase + static_cast<uint32_t>(index * 4),
            nwii::runtime::ImportTarget{std::string{kImports[index].first},
                                        std::string{kImports[index].second}});
    }
    return image;
}

struct SaveHarness {
    SaveHarness(const fs::path& title_root, const fs::path& save_root)
        : image(make_image()), filesystem(image, title_root, save_root),
          runtime(image), executor(image) {
        filesystem.register_handlers(runtime);
        runtime.register_imports(executor);
    }

    uint32_t address(std::string_view symbol) const {
        for (size_t index = 0; index < kImports.size(); ++index) {
            if (kImports[index].second == symbol) {
                return kImportBase + static_cast<uint32_t>(index * 4);
            }
        }
        throw std::runtime_error("unknown save test import");
    }

    int32_t call(std::string_view symbol,
                 std::initializer_list<uint32_t> arguments = {}) {
        CPUContext cpu{};
        cpu.pc = address(symbol);
        cpu.lr = kReturn;
        size_t register_index = 3;
        for (const auto argument : arguments) {
            cpu.gpr[register_index++] = argument;
        }
        const auto stop = executor.run(cpu, 1);
        test::require(stop.category == StopCategory::instruction_budget,
                      std::string{symbol} + " is bound and returns");
        return static_cast<int32_t>(cpu.gpr[3]);
    }

    int32_t flush_quota(uint8_t slot) {
        const auto path = "/vol/save/slot-" + std::to_string(slot);
        guest_string(kPath, path);
        return call("FSFlushQuota", {kClient, kCommand, kPath, kAllErrors});
    }

    void guest_string(uint32_t address, std::string_view value) {
        for (size_t index = 0; index < value.size(); ++index) {
            image.memory.write8(address + static_cast<uint32_t>(index),
                                static_cast<uint8_t>(value[index]), 0);
        }
        image.memory.write8(address + static_cast<uint32_t>(value.size()), 0,
                            0);
    }

    uint32_t guest_word(uint32_t address) const {
        return image.memory.read32(address, 0);
    }

    uint32_t open_file(uint8_t slot, std::string_view path,
                       std::string_view mode) {
        guest_string(kPath, path);
        guest_string(kMode, mode);
        test::require(call("SAVEOpenFile", {kClient, kCommand, slot, kPath,
                                            kMode, kHandle, kAllErrors}) == kOk,
                      "save file opens");
        return guest_word(kHandle);
    }

    int32_t close_file(uint32_t handle) {
        return call("FSCloseFile", {kClient, kCommand, handle, kAllErrors});
    }

    void write_byte(uint32_t handle, char value) {
        image.memory.write8(kBuffer, static_cast<uint8_t>(value), 0);
        test::require(call("FSWriteFile", {kClient, kCommand, kBuffer, 1, 1,
                                            handle, 0, kAllErrors}) == 1,
                      "save write returns one byte");
    }

    char read_byte(uint32_t handle) {
        test::require(call("FSSetPosFile", {kClient, kCommand, handle, 0,
                                            kAllErrors}) == kOk,
                      "seek save file");
        test::require(call("FSReadFile", {kClient, kCommand, kBuffer, 1, 1,
                                           handle, kAllErrors}) == 1,
                      "read one save byte");
        return static_cast<char>(image.memory.read8(kBuffer, 0));
    }

    uint32_t open_directory(uint8_t slot) {
        guest_string(kPath, "");
        test::require(call("SAVEOpenDir", {kClient, kCommand, slot, kPath,
                                            kHandle, kAllErrors}) == kOk,
                      "save directory opens");
        return guest_word(kHandle);
    }

    ExecutionImage image;
    CafeFilesystem filesystem;
    CafeRuntime runtime;
    Executor executor;
};

void initialize_services(SaveHarness& harness) {
    test::require(harness.call("FSInit") == kOk, "filesystem initializes");
    test::require(harness.call("FSAddClient", {kClient, kAllErrors}) == kOk,
                  "save client registers");
    test::require(harness.call("FSInitCmdBlock", {kCommand}) == kOk,
                  "save command block initializes");
    test::require(harness.call("SAVEInit") == kOk, "save service initializes");
}

void initialize(SaveHarness& harness, std::initializer_list<uint8_t> slots) {
    initialize_services(harness);
    for (const auto slot : slots) {
        test::require(harness.call("SAVEInitSaveDir", {slot}) == kOk,
                      "account quota initializes");
    }
}

char read_slot(SaveHarness& harness, uint8_t slot) {
    const auto handle = harness.open_file(slot, "state.bin", "r");
    const auto value = harness.read_byte(handle);
    test::require(harness.close_file(handle) == kOk,
                  "read handle closes");
    return value;
}

fs::path find_workspace(const fs::path& save_root, std::string_view quota) {
    const auto base = save_root / ".nwiiu-save-journal" / std::string{quota};
    for (const auto& entry : fs::directory_iterator(base)) {
        const auto name = entry.path().filename().string();
        if (name.starts_with("work-")) {
            return entry.path();
        }
    }
    throw std::runtime_error("journal workspace was not created");
}

void disable_journal_for_runtime_fixture() {
#ifdef _WIN32
    _putenv_s("NWIIU_SAVE_JOURNAL", "");
#else
    unsetenv("NWIIU_SAVE_JOURNAL");
#endif
}

void test_runtime_private_mounts() {
#ifndef _WIN32
    disable_journal_for_runtime_fixture();
    unsetenv("NWIIU_PRIVATE_SHARED_DATA");
    unsetenv("NWIIU_SYSTEM_TITLES");
    test::TempDir temp;
    const auto title = temp.path() / "title";
    const auto saves = temp.path() / "saves";
    const auto system = temp.path() / "system";
    const auto data = saves / ".nwiiu-private-shared/00050010/00000002/user/common";
    fs::create_directories(title / "content");
    fs::create_directories(data);
    write_file(system / "0005001b/00000001/content/item", "A");
    SaveHarness harness(title, saves);
    initialize_services(harness);
    const auto open = [&](std::string_view name, std::string_view mode) {
        harness.guest_string(kPath, name);
        harness.guest_string(kMode, mode);
        return harness.call("FSOpenFile", {kClient, kCommand, kPath, kMode,
                                           kHandle, kAllErrors});
    };
    constexpr auto item = "/vol/storage_mlc01/sys/title/0005001b/00000001/content/item";
    constexpr auto db = "/vol/storage_mlc01/usr/save/00050010/00000002/user/common/db";
    test::require(open(item, "r") != kOk && open(db, "w") != kOk,
                  "no default system or shared file access");
    setenv("NWIIU_SYSTEM_TITLES", system.c_str(), 1);
    setenv("NWIIU_PRIVATE_SHARED_DATA", "1", 1);
    test::require(open(item, "w") != kOk && open(item, "r") == kOk,
                  "system resource stays read-only");
    const auto reader = harness.guest_word(kHandle);
    test::require(harness.read_byte(reader) == 'A' && harness.close_file(reader) == kOk,
                  "read system data through guest handle");
    test::require(open(db, "w") == kOk, "create private shared file");
    const auto writer = harness.guest_word(kHandle);
    harness.write_byte(writer, 'B');
    test::require(harness.call("FSGetStat", {kClient, kCommand, kPath, kBuffer,
                                             kAllErrors}) == kOk &&
                      harness.guest_word(kBuffer + 4) == 0666 &&
                      harness.call("FSGetStatFile", {kClient, kCommand, writer, kBuffer,
                                                     kAllErrors}) == kOk &&
                      harness.guest_word(kBuffer + 4) == 0666,
                  "private path and handle agree on writable permissions");
    test::require(harness.close_file(writer) == kOk && read_file(data / "db") == "B",
                  "guest created only an isolated shared file");
    unsetenv("NWIIU_SYSTEM_TITLES");
    unsetenv("NWIIU_PRIVATE_SHARED_DATA");
#endif
}

void test_runtime_default_keeps_legacy_save_behavior() {
    disable_journal_for_runtime_fixture();
    test::TempDir temp;
    const auto title = temp.path() / "title";
    const auto saves = temp.path() / "saves";
    fs::create_directories(title / "content");
    write_file(saves / "slot-3" / "state.bin", "A");

    SaveHarness harness(title, saves);
    initialize(harness, {3});
    const auto writer = harness.open_file(3, "state.bin", "r+");
    harness.write_byte(writer, 'B');
    test::require(harness.close_file(writer) == kOk,
                  "legacy writer closes");
    test::require(harness.flush_quota(3) == kOk,
                  "legacy FSFlushQuota keeps its existing success behavior");
    test::require(harness.call("SAVEFlushQuota", {kClient, kCommand, 3,
                                                   kAllErrors}) == kOk,
                  "legacy quota flush keeps its existing success behavior");
    test::require(read_file(saves / "slot-3" / "state.bin") == "B",
                  "legacy writes stay in the original slot directory");
    test::require(harness.call("SAVERollbackQuota", {kClient, kCommand, 3,
                                                      kAllErrors}) ==
                      kStatusUnsupported,
                  "legacy storage reports rollback as unsupported");
    test::require(!fs::exists(saves / ".nwiiu-save-journal"),
                  "default launch does not create a journal or migrate data");
}

void test_runtime_failed_flush_and_relaunch() {
    test::TempDir temp;
    const auto title = temp.path() / "title";
    const auto saves = temp.path() / "saves";
    const auto reference = title / "content" / "reference.bin";
    fs::create_directories(reference.parent_path());
    write_file(reference, "reference");
    write_file(saves / "slot-3" / "state.bin", "A");

    {
        SaveHarness harness(title, saves);
        initialize(harness, {3});
        const auto writer = harness.open_file(3, "state.bin", "r+");
        harness.write_byte(writer, 'B');
        fs::create_symlink(reference,
                           find_workspace(saves, "account-3") / "injected-link");
        test::require(harness.flush_quota(3) ==
                          kStatusAccess,
                      "FSFlushQuota reports failure before publishing a tree with a symlink");
        test::require(harness.call("SAVERollbackQuota", {kClient, kCommand, 3,
                                                          kAllErrors}) ==
                          kAlreadyOpen,
                      "failed flush leaves its open save handle registered");
        test::require(harness.close_file(writer) == kOk,
                      "failed-flush writer closes");
    }

    {
        SaveHarness relaunched(title, saves);
        initialize(relaunched, {3});
        test::require(read_slot(relaunched, 3) == 'A',
                      "relaunch after failed flush recovers the prior generation");
    }
}

void test_runtime_flush_rollback_open_handles_and_relaunch() {
    test::TempDir temp;
    const auto title = temp.path() / "title";
    const auto saves = temp.path() / "saves";
    fs::create_directories(title / "content");
    write_file(saves / "slot-3" / "state.bin", "A");
    write_file(saves / "slot-4" / "state.bin", "Z");

    {
        SaveHarness harness(title, saves);
        initialize(harness, {3, 4});
        const auto uncommitted_other_slot =
            harness.open_file(4, "state.bin", "r+");
        harness.write_byte(uncommitted_other_slot, 'Y');
        test::require(harness.close_file(uncommitted_other_slot) == kOk,
                      "other quota writer closes without flushing");

        {
            SaveHarness competing(title, saves);
            initialize_services(competing);
            test::require(competing.call("SAVEInitSaveDir", {3}) == kStatusFull,
                          "guest SAVE initialization rejects a competing root lock");
        }

        const auto writer = harness.open_file(3, "state.bin", "r+");
        harness.write_byte(writer, 'B');
        test::require(harness.read_byte(writer) == 'B',
                      "save reads observe unflushed writes");
        test::require(harness.flush_quota(3) == kOk,
                      "FSFlushQuota commits while the file is open");

        harness.write_byte(writer, 'C');
        test::require(harness.close_file(writer) == kOk,
                      "writer closes after uncommitted update");
        const auto reader = harness.open_file(3, "state.bin", "r");
        test::require(harness.call("SAVERollbackQuota", {kClient, kCommand, 3,
                                                          kAllErrors}) ==
                          kAlreadyOpen,
                      "rollback rejects an open file handle");
        test::require(harness.close_file(reader) == kOk,
                      "reader closes before rollback");

        const auto directory = harness.open_directory(3);
        test::require(harness.call("SAVERollbackQuota", {kClient, kCommand, 3,
                                                          kAllErrors}) ==
                          kAlreadyOpen,
                      "rollback rejects an open directory handle");
        test::require(harness.call("FSCloseDir", {kClient, kCommand,
                                                  directory, kAllErrors}) == kOk,
                      "save directory handle closes");
        test::require(harness.call("SAVERollbackQuota", {kClient, kCommand, 3,
                                                          kAllErrors}) == kOk,
                      "rollback restores the last flushed generation");
        test::require(read_slot(harness, 3) == 'B' &&
                          read_slot(harness, 4) == 'Y',
                      "rollback affects only its account quota and preserves other read-your-writes");

        const auto final_writer = harness.open_file(3, "state.bin", "r+");
        harness.write_byte(final_writer, 'D');
        test::require(harness.close_file(final_writer) == kOk,
                      "final writer closes");
        test::require(harness.call("SAVEFlushQuota", {kClient, kCommand, 3,
                                                       kAllErrors}) == kOk,
                      "second quota generation commits");
        test::require(read_file(saves / "slot-3" / "state.bin") == "A",
                      "journal transaction leaves legacy source untouched");
    }

    {
        SaveHarness relaunched(title, saves);
        initialize(relaunched, {3, 4});
        test::require(read_slot(relaunched, 3) == 'D' &&
                          read_slot(relaunched, 4) == 'Z',
                      "relaunch reads committed account data");

        const auto uncommitted = relaunched.open_file(3, "state.bin", "r+");
        relaunched.write_byte(uncommitted, 'E');
        test::require(relaunched.close_file(uncommitted) == kOk,
                      "uncommitted writer closes before exit");
    }
    {
        SaveHarness recovered(title, saves);
        initialize(recovered, {3});
        test::require(read_slot(recovered, 3) == 'D',
                      "relaunch discards an unflushed workspace");
    }
}

void enable_journal_for_runtime_fixture() {
#ifdef _WIN32
    _putenv_s("NWIIU_SAVE_JOURNAL", "1");
#else
    setenv("NWIIU_SAVE_JOURNAL", "1", 1);
#endif
}

} // namespace

int main() {
    test_journal_commit_rollback_recovery_and_quota_isolation();
    test_journal_disk_full_and_interrupted_publication();
    test_runtime_private_mounts();
    test_runtime_default_keeps_legacy_save_behavior();
    enable_journal_for_runtime_fixture();
    test_runtime_failed_flush_and_relaunch();
    test_runtime_flush_rollback_open_handles_and_relaunch();
}
