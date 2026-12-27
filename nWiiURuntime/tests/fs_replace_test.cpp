// pmnx: fsx::replace overwrites an existing destination (the contract every "write tmp, rename over" writer needs; on
// the Switch it removes the destination first because Horizon renames refuse an existing target).
#include "runtime/fs_replace.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

static void put(const std::filesystem::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static std::string get(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), {});
}

int main() {
    namespace fs = std::filesystem;
    using namespace nwii::runtime;
    const auto dir = fs::temp_directory_path() / ("fs_replace_test_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    const auto a = dir / "a.tmp", b = dir / "b";
    // first write: no destination yet
    put(a, "one");
    std::error_code ec;
    fsx::replace(a, b, ec);
    CHECK(!ec && get(b) == "one" && !fs::exists(a));
    // second write over an existing destination (failed silently on Horizon before)
    put(a, "two");
    fsx::replace(a, b, ec);
    CHECK(!ec && get(b) == "two" && !fs::exists(a));
    // throwing form and C form
    put(a, "three");
    fsx::replace(a, b);
    CHECK(get(b) == "three");
    put(a, "four");
    CHECK(fsx::replace_c(a.c_str(), b.c_str()) == 0 && get(b) == "four");
    // a missing source reports an error and keeps nothing half-done on the host
    fsx::replace(dir / "missing", b, ec);
    CHECK(static_cast<bool>(ec));
    CHECK(fsx::kRenameReplaces);  // host build
    fs::remove_all(dir, ec);
    if (g_failures == 0) std::printf("fs_replace_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
