#undef NDEBUG
#include "runtime/native_edges.h"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <unistd.h>

namespace {
using namespace nwii::runtime::edges;

void test_bounded_table() {
    detail::Table<8> t;
    for (int i = 0; i < 10; ++i)
        t.hit(0x1000, i * 4, Kind::indirect);
    t.hit(0x1000, 0, Kind::indirect);
    assert(t.dropped == 2);
    uint64_t hits{};
    for (auto& e : t.entries) hits += e.hits;
    assert(hits == 9);
    for (auto& e : t.entries)
        if (e.to == 0) e.hits = UINT64_MAX;
    t.hit(0x1000, 0, Kind::indirect);
    assert(t.dropped == 3);
}

void test_concurrent_snapshot() {
    auto profile = std::make_unique<detail::Profile>();
    std::atomic<bool> ready{}, done{};
    std::thread guest([&] {
        auto* table = profile->attach();
        uint32_t i = 0;
        do {
            const uint32_t pc = 0x1000 + 4 * (i++ % 256);
            table->hit(pc, pc + 4, Kind::fallthrough);
            if (i == 1) ready = true;
        } while (!done.load(std::memory_order_relaxed));
    });
    while (!ready) std::this_thread::yield();
    auto* out = std::tmpfile();
    assert(out && profile->write(out, "test"));
    done = true;
    guest.join();
    std::rewind(out);
    char line[128];
    assert(std::fgets(line, sizeof line, out));
    unsigned rows = 0;
    uint64_t hits = 0;
    while (std::fgets(line, sizeof line, out) && line[0] != 'E') {
        uint32_t from, to;
        uint64_t n;
        assert(std::sscanf(line, "0 %" SCNx32 " %" SCNx32 " 03 %" SCNu64,
                           &from, &to, &n) == 3);
        assert(from >= 0x1000 && from < 0x1400 && to == from + 4 && n > 0);
        ++rows;
        hits += n;
    }
    assert(rows > 0 && rows <= 256);
    assert(line == "END " + std::to_string(rows) + " " + std::to_string(hits) + " 0\n");
    std::fclose(out);
}

void test_graph() {
    // Four loop iterations per call. Each block emits exactly one row
    // per execution, even if the edge leaves the native chain.
    char directory[] = "/tmp/nwiiu-edges-XXXXXX";
    assert(mkdtemp(directory));
    auto path = std::filesystem::path(directory) / "capture";
    assert(setenv("NWIIU_NATIVE_EDGES", path.c_str(), 1) == 0);
    auto run = [] {
        for (int i = 0; i < 100; ++i) {
            hit(0x1000, 0x1004, Kind::direct);
            for (int j = 0; j < 3; ++j)
                hit(0x1004, 0x1004, Kind::taken);
            hit(0x1004, 0x1008, Kind::fallthrough);
            hit(0x1008, 0x1000, Kind::direct | Kind::guard);
        }
    };
    std::thread other(run);
    run();
    other.join();
    assert(!std::filesystem::exists(path));
    std::thread renderer(flush);
    renderer.join();
    std::ifstream file(path);
    std::string line;
    std::getline(file, line);
    assert(line == std::string("NWIIU-EDGES 1 ") + detail::token);
    for (unsigned i = 0; i < 2; ++i) {
        unsigned seen{};
        for (unsigned j = 0; j < 4; ++j) {
            std::getline(file, line);
            assert(line.starts_with(std::to_string(i) + " "));
            auto edge = line.substr(2);
            if (edge == "00001000 00001004 01 100") seen |= 1;
            if (edge == "00001004 00001004 02 300") seen |= 2;
            if (edge == "00001004 00001008 03 100") seen |= 4;
            if (edge == "00001008 00001000 11 100") seen |= 8;
        }
        assert(seen == 15);
    }
    std::getline(file, line);
    assert(line == "END 8 1200 0");
    assert(!std::getline(file, line));
    std::filesystem::remove(path);
    std::filesystem::remove(directory);
    unsetenv("NWIIU_NATIVE_EDGES");
}
}  // namespace

int main() {
    test_bounded_table();
    test_concurrent_snapshot();
    test_graph();
}
