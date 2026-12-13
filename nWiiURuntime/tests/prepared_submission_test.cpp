#include "runtime/prepared_submission.h"
#include "test_support.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
struct Packet {
    unsigned id{};
    std::vector<unsigned> transient;
    std::shared_ptr<const unsigned> owner;
};

using Queue = nwii::runtime::PreparedSubmission<Packet>;

void ordering(bool serial) {
    const auto producer = std::this_thread::get_id();
    std::thread::id worker;
    std::vector<unsigned> seen;
    bool closed = false;
    {
        Queue q([&](Packet& p) {
            if (seen.empty()) worker = std::this_thread::get_id();
            test::require(worker != producer && worker == std::this_thread::get_id(),
                          "one encoder owns every packet");
            test::require(p.id == seen.size() && *p.owner == p.id &&
                          p.transient.at(0) == p.id, "owned payloads survive reuse");
            seen.push_back(p.id);
        }, [&]() noexcept { closed = true; }, serial);
        std::vector<unsigned> scratch{0};
        for (unsigned i = 0; i < 2049; ++i) {
            scratch[0] = i;
            auto keep = std::make_shared<const unsigned>(i);
            q.submit([&](Packet& p) {
                p.id = i;
                p.transient = scratch;
                p.owner = keep;
            });
            scratch[0] = ~i;
            if (serial) test::require(seen.size() == i + 1, "serial waits for consumer");
            if (i == 316) {
                q.sync([&] {
                    test::require(seen.size() == 317 && worker == std::this_thread::get_id(),
                                  "partial batch before readback");
                });
            }
        }
    }
    test::require(closed && seen.size() == 2049, "shutdown drains the last partial batch");
}

void uploads(bool serial) {
    std::vector<unsigned> seen;
    Queue queue([&](Packet& p) { seen.push_back(p.id); }, []() noexcept {}, serial);
    for (unsigned n = 0; n < 64; ++n) {
        queue.submit([&](Packet& p) { p.id = 2*n; });
        std::vector<uint8_t> bytes(45, static_cast<uint8_t>(2*n+1));
        queue.upload(std::move(bytes), [&](std::span<const uint8_t> data) {
            test::require(data.size() == 45 && data.front() == data.back(),
                          "upload did not retain decoded bytes");
            seen.push_back(data.front());
        });
        bytes.assign(45, 0);
        if (serial) test::require(seen.size() == 2*n+2, "serial upload must retire");
    }
    queue.drain();
    test::require(seen.size() == 128, "missing draw or upload");
    for (unsigned i = 0; i < seen.size(); ++i)
        test::require(seen[i] == i, "upload reordered across draw");
    std::vector<uint8_t> large(4 * 1024 * 1024 + 1, 77);
    large.resize(1);
    bool ready = false;
    queue.upload(std::move(large), [&](std::span<const uint8_t> data) {
        ready = data.size() == 1 && data[0] == 77;
    });
    test::require(ready, "oversized allocation did not use synchronous handoff");
}

void upload_error() {
    Queue queue([](Packet&) {}, []() noexcept {});
    bool caught = false;
    try {
        queue.upload({1, 2}, [](std::span<const uint8_t>) {
            throw std::runtime_error("upload");
        });
        queue.drain();
    } catch (const std::runtime_error& e) {
        caught = e.what() == std::string("upload");
    }
    test::require(caught, "upload failure did not propagate");
}

void failure(bool barrier) {
    bool caught = false, closed = false;
    {
        Queue q([&](Packet&) {
            if (!barrier) throw std::runtime_error("encoding");
        }, [&]() noexcept { closed = true; });
        try {
            for (int i = 0; i < 512; ++i) q.submit([](Packet&) {});
            q.sync([] { throw std::runtime_error("barrier"); });
        } catch (const std::runtime_error& e) {
            caught = e.what() == std::string(barrier ? "barrier" : "encoding");
        }
    }
    test::require(caught && closed, "worker errors unblock producer and run cleanup");
}
} // namespace

int main() {
    uploads(false);
    uploads(true);
    upload_error();
    ordering(false);
    ordering(true);
    failure(false);
    failure(true);
}
