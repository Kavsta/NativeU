#include "runtime/cafe_filesystem.h"
#include "runtime/cafe_runtime.h"
#include "runtime/executor.h"
#include "test_support.h"
#include "wua_test_util.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <string_view>

namespace {
using namespace nwii::runtime;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kImportBase = 0xC0007000;
constexpr uint32_t kClient = 0x10000000;
constexpr uint32_t kCmd = kClient + 0x2000;
constexpr uint32_t kPath = kClient + 0x4000;
constexpr uint32_t kMode = kClient + 0x4400;
constexpr uint32_t kHandle = kClient + 0x4500;
constexpr uint32_t kStat = kClient + 0x4600;
constexpr uint32_t kBuffer = kClient + 0x7000;
constexpr uint32_t kStack = kClient + 0x1F000;
constexpr uint32_t kAllErrors = 0xFFFFFFFF;
constexpr std::array<std::string_view, 14> kImports{
    "FSInit", "FSInitCmdBlock", "FSAddClient", "FSOpenFile", "FSReadFile",
    "FSReadFileWithPos", "FSCloseFile", "FSGetStat", "FSGetStatFile",
    "FSOpenDir", "FSReadDir", "FSCloseDir", "FSChangeDir", "FSGetCwd",
};
constexpr char kBfresLz[] = {
    4, 0, 0, 0, 4, 0, 0, 0, 0x13, 4, 0, 0, 0x11, 4, 0, 0,
    0, 'F', 'R', 'E', 'S',
};

struct TempTree {
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("nwiiu-mp10-wua-fs-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));

    TempTree() { std::filesystem::create_directories(root); }
    ~TempTree() {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }
};

struct Fixture {
    explicit Fixture(const std::filesystem::path& title)
        : filesystem(image, title, std::nullopt), runtime(image), executor(image) {
        constexpr std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
        image.memory.map(kReturn, branch.size(), {true, false, true}, branch);
        image.memory.map(kClient, 0x20000, {true, true, false});
        image.memory.write32(kStack + 8, kAllErrors, 0);
        for (size_t i = 0; i < kImports.size(); ++i) {
            image.imports.emplace(kImportBase + static_cast<uint32_t>(i * 4),
                                  ImportTarget{"coreinit", std::string{kImports[i]}});
        }
        filesystem.register_handlers(runtime);
        runtime.register_imports(executor);
        call("FSInit");
        call("FSInitCmdBlock", {kCmd});
        test::require(call("FSAddClient", {kClient, kAllErrors}) == 0, "initialize FS client");
        put_string(kMode, "rb");
    }

    int32_t call(std::string_view name, std::initializer_list<uint32_t> args = {}) {
        const auto index = std::find(kImports.begin(), kImports.end(), name) - kImports.begin();
        CPUContext cpu{};
        cpu.pc = kImportBase + static_cast<uint32_t>(index * 4);
        cpu.lr = kReturn;
        cpu.gpr[1] = kStack;
        std::copy(args.begin(), args.end(), cpu.gpr.begin() + 3);
        const auto stop = executor.run(cpu, 1);
        test::require(stop.category == StopCategory::instruction_budget,
                      std::string(name) + " returns");
        return static_cast<int32_t>(cpu.gpr[3]);
    }

    void put_string(uint32_t address, std::string_view text) {
        for (const char byte : text) {
            image.memory.write8(address++, static_cast<uint8_t>(byte), 0);
        }
        image.memory.write8(address, 0, 0);
    }

    std::string read_string(uint32_t address, size_t size) {
        std::string text(size, '\0');
        for (char& byte : text) {
            byte = static_cast<char>(image.memory.read8(address++, 0));
        }
        return text;
    }

    uint32_t open(std::string_view path) {
        put_string(kPath, path);
        test::require(call("FSOpenFile", {kClient, kCmd, kPath, kMode, kHandle, kAllErrors}) == 0,
                      "open content file");
        return image.memory.read32(kHandle, 0);
    }

    int32_t stat(std::string_view path) {
        put_string(kPath, path);
        return call("FSGetStat", {kClient, kCmd, kPath, kStat, kAllErrors});
    }

    ExecutionImage image;
    CafeFilesystem filesystem;
    CafeRuntime runtime;
    Executor executor;
};

void check_title(const std::filesystem::path& title, bool archived, const std::string& big) {
    Fixture fs(title);
    test::require(fs.filesystem.wua_backed() == archived, "select title filesystem backend");
    const auto handle = fs.open("/vol/content/COMMON/BIG.BIN");
    test::require(fs.call("FSGetStatFile", {kClient, kCmd, handle, kStat, kAllErrors}) == 0 &&
                      fs.image.memory.read32(kStat + 0x10, 0) == big.size(),
                  "stat an open file");
    test::require(fs.call("FSReadFile", {kClient, kCmd, kBuffer, 1, 70000, handle, 0, kAllErrors}) ==
                      static_cast<int32_t>(big.size()) &&
                      fs.read_string(kBuffer, big.size()) == big,
                  "read across an archive buffer boundary and reach EOF");
    test::require(fs.call("FSReadFileWithPos", {kClient, kCmd, kBuffer, 1, 12, 65530, handle}) == 12 &&
                      fs.read_string(kBuffer, 12) == big.substr(65530, 12),
                  "seek backwards across an archive buffer boundary");
    test::require(fs.call("FSCloseFile", {kClient, kCmd, handle, kAllErrors}) == 0,
                  "close content file");

    test::require(fs.stat("/vol/content/Graphics/BootBg.EUR_en.bfres.lz") == 0 &&
                      fs.image.memory.read32(kStat + 0x10, 0) == sizeof(kBfresLz),
                  "explicit compressed paths expose raw bytes in stat");
    test::require(fs.stat("/vol/content/Graphics/BootBg.EUR_") == 0 &&
                      fs.image.memory.read32(kStat + 0x10, 0) == 4,
                  "localized alias exposes decoded size");
    const auto localized = fs.open("/vol/content/Graphics/BootBg.EUR_");
    test::require(fs.call("FSReadFile", {kClient, kCmd, kBuffer, 1, 8, localized, 0, kAllErrors}) == 4 &&
                      fs.read_string(kBuffer, 4) == "FRES",
                  "localized alias reads decoded content");
    test::require(fs.call("FSCloseFile", {kClient, kCmd, localized, kAllErrors}) == 0,
                  "close localized alias");

    test::require(fs.stat("/vol/content/Common/big.bin/missing") == -8,
                  "lookup through a file is NotDir");
    test::require(!fs.filesystem.resolve_content_path("/vol/content/../outside"),
                  "parent traversal is rejected");
    fs.put_string(kPath, "/vol/content/Common");
    test::require(fs.call("FSChangeDir", {kClient, kCmd, kPath, kAllErrors}) == 0 &&
                      fs.call("FSGetCwd", {kClient, kCmd, kBuffer, 64, kAllErrors}) == 0 &&
                      fs.read_string(kBuffer, 19) == "/vol/content/Common",
                  "change into a content directory");
    test::require(fs.call("FSOpenDir", {kClient, kCmd, kPath, kHandle, kAllErrors}) == 0,
                  "open content directory");
    const auto directory = fs.image.memory.read32(kHandle, 0);
    for (const std::string_view name : {"base.bin", "big.bin", "update.bin"}) {
        test::require(fs.call("FSReadDir", {kClient, kCmd, directory, kBuffer, kAllErrors}) == 0 &&
                          fs.read_string(kBuffer + 0x64, name.size()) == name &&
                          fs.image.memory.read8(kBuffer + 0x64 + static_cast<uint32_t>(name.size()), 0) == 0,
                      "list entries from the base and update");
    }
    test::require(fs.call("FSReadDir", {kClient, kCmd, directory, kBuffer, kAllErrors}) == -2 &&
                      fs.call("FSCloseDir", {kClient, kCmd, directory, kAllErrors}) == 0,
                  "end and close the directory listing");
    fs.put_string(kMode, "wb");
    fs.put_string(kPath, "/vol/content/Common/big.bin");
    test::require(fs.call("FSOpenFile", {kClient, kCmd, kPath, kMode, kHandle, kAllErrors}) == -10,
                  "content remains read-only");
}
} // namespace

int main() {
    TempTree tree;
    const auto folder = tree.root / "folder";
    const auto archive = tree.root / "title.wua";
    const auto big = wua_test::pattern(66000, 7);
    std::filesystem::create_directories(folder / "content/Common");
    std::filesystem::create_directories(folder / "content/Graphics");
    std::ofstream(folder / "content/Common/base.bin", std::ios::binary) << "base";
    std::ofstream(folder / "content/Common/big.bin", std::ios::binary) << big;
    std::ofstream(folder / "content/Common/update.bin", std::ios::binary) << "update";
    std::ofstream(folder / "content/Graphics/BootBg.EUR_en.bfres.lz", std::ios::binary)
        .write(kBfresLz, sizeof(kBfresLz));
    std::filesystem::create_directories(folder / "meta");
    const std::string metadata = "<menu><region>4</region><title_id>000500001F600B00</title_id></menu>";
    std::ofstream(folder / "meta/meta.xml") << metadata;
    wua_test::build(archive, {
        {"000500001f600b00_v0/meta/meta.xml", metadata},
        {"000500001f600b00_v0/content/Graphics/BootBg.EUR_en.bfres.lz", {kBfresLz, sizeof(kBfresLz)}},
        {"000500001f600b00_v0/content/Common/base.bin", "base"},
        {"000500001f600b00_v0/content/Common/big.bin", "superseded"},
        {"0005000e1f600b00_v1/content/Common/big.bin", big},
        {"0005000e1f600b00_v1/content/Common/update.bin", "update"},
    });
    unsetenv("NWIIU_SYSTEM_LANGUAGE");
    check_title(folder, false, big);
    check_title(archive, true, big);
}
