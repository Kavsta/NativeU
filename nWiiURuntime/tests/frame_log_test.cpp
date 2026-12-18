#include "runtime/frame_log.h"
#include "test_support.h"

#include <future>

namespace logq = nwii::runtime::framelog;

int main() {
    using namespace std::chrono_literals;
    test::require(!logq::enabled(nullptr, nullptr, nullptr), "quiet launch");
    test::require(logq::enabled(nullptr, "2", nullptr), "per-frame tracing");
    test::require(logq::enabled(nullptr, "1", "1"), "scan tracing");
    test::require(!logq::enabled("0", "2", "1"), "synchronous override");
    test::require(logq::enabled("1", nullptr, nullptr), "async override");

    std::string output;
    std::promise<void> entered, release;
    auto gate = release.get_future();
    {
        logq::Writer writer([&](std::string_view s) {
            if (output.empty()) {
                entered.set_value();
                gate.wait();
            }
            output.append(s);
        });
        writer.append("CAPTURE-FOCUS focused=1\n");
        entered.get_future().wait();
        const std::string full(logq::Writer::kCapacity, 'x');
        auto producer = std::async(std::launch::async, [&] {
            writer.append("SHADER-LIVE pipeline\n");
            writer.append("FT swap=2\n");
            writer.append(full);
            writer.append("trailing\n");
        });
        const bool finished = producer.wait_for(2s) == std::future_status::ready;
        release.set_value();
        producer.get();
        test::require(finished, "producer blocked on output");
        writer.drain();
        test::require(output == "CAPTURE-FOCUS focused=1\nSHADER-LIVE pipeline\n"
                                "FT swap=2\nFRAME-LOG-DROPPED records=2\n",
                      "FIFO and whole-record drops");
        writer.append("FT swap=5\n");
    }
    test::require(output.ends_with("FT swap=5\n"), "destructor drains");
    return 0;
}
