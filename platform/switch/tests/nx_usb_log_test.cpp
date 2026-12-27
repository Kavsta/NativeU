// nxperf: USB log queue: chunking, overflow drops the oldest, marker, blocking pop + stop.
#undef NDEBUG
#include "nx/usb_log.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using nwii::nx::UsbLogQueue;
    {
        UsbLogQueue q(1000);
        require(q.pop_chunk(100).empty(), "empty queue gives empty chunk");
        q.push("aaaa"); q.push("bbbb"); q.push("cccc");
        require(q.pop_chunk(10) == "aaaa\nbbbb\n", "whole lines up to the chunk size");
        require(q.pop_chunk(10) == "cccc\n", "rest");
        q.push(std::string(50, 'x'));
        require(q.pop_chunk(10).size() == 51, "a line longer than the chunk is returned whole");
    }
    {
        UsbLogQueue q(30);  // 3 lines of 10 bytes ("123456789\n")
        for (int i = 0; i < 5; ++i) q.push("12345678" + std::to_string(i));
        const std::string c = q.pop_chunk(1000);
        require(c.rfind("[usb] dropped 2 lines\n", 0) == 0, "drop marker first");
        require(c.find("123456780") == std::string::npos && c.find("123456781") == std::string::npos, "oldest dropped");
        require(c.find("123456782") != std::string::npos && c.find("123456784") != std::string::npos, "newest kept");
        require(q.dropped_total() == 2, "total");
        require(q.pop_chunk(1000).empty(), "marker once");
    }
    {
        UsbLogQueue q(100);
        std::string got;
        std::thread t([&] { got = q.wait_chunk(100); });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        q.push("hello");
        t.join();
        require(got == "hello\n", "blocking pop wakes on push");
        std::thread t2([&] { got = q.wait_chunk(100); });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        q.stop();
        t2.join();
        require(got.empty(), "stop releases the writer with an empty chunk");
    }
    return 0;
}
