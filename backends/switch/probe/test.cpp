#include "benchmark.hpp"
#include "synthetic.hpp"
#include <cassert>
#include <string>
using namespace nativeu::probe;

struct Fault {
    unsigned pass = 0;
    unsigned fail_reset = 0;
    unsigned fail_run = 0;
    unsigned bad_result = 0;
    bool reset() { return ++pass != fail_reset; }
    bool run(bool) const { return pass != fail_run; }
    unsigned fingerprint() const { return pass == bad_result ? 1 : 0; }
};

int main() {
    std::uint64_t t = 0;
    auto tick = [&] { return ++t; };
    auto ignore = [](Sample) {};
    Synthetic memory;
    std::string order;
    auto record = [&](Sample s) {
        assert(s.ticks == 1 && s.fingerprint == 0x53b61bdff84d3cd5ull);
        order += s.grouped ? 'B' : 'A';
    };
    assert(benchmark(memory, tick, record));
    assert(order == "ABBABAAB");
    for (unsigned i = 1; i <= 10; ++i) {
        Fault reset{0, i}, run{0, 0, i}, wrong{0, 0, 0, i};
        assert(!benchmark(reset, tick, ignore));
        assert(!benchmark(run, tick, ignore));
        assert(!benchmark(wrong, tick, ignore));
    }
    Fault valid{};
    assert(!benchmark(valid, [] { return 1ull; }, ignore));
}
