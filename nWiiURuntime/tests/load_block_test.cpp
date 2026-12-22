#include "runtime/load_block.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>

using namespace nwii::runtime::loadblock;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static Config on() { Config c; c.enabled = true; return c; }

int main() {
    {  // off: never active
        Window w;
        w.step(0, true);
        w.step(500, true);
        CHECK(!w.active());
    }
    {  // fast swaps, no card: never opens
        Window w(on());
        for (uint64_t t = 0; t < 1000; t += 16) w.step(t, false);
        CHECK(!w.active());
        CHECK(w.episodes() == 0);
    }
    {  // slow swap opens, lingers, then closes
        Window w(on());
        w.step(0, false);
        w.step(16, false);
        w.step(400, false);  // 384 ms gap
        CHECK(w.active());
        CHECK(w.episodes() == 1);
        w.step(416, false);
        CHECK(w.active());
        w.step(1900, false);  // 1484 ms gap is slow again: stays open
        CHECK(w.active());
        w.step(1920, false);
        w.step(3500, false);  // gap slow, reopens
        w.step(3516, false);
        w.step(5100, false);  // slow again
        CHECK(w.active());
    }
    {  // linger closes after fast swaps
        Window w(on());
        w.step(0, false);
        w.step(300, false);
        CHECK(w.active());
        for (uint64_t t = 316; t < 2000; t += 16) w.step(t, false);
        CHECK(!w.active());
        CHECK(w.episodes() == 1);
    }
    {  // card showing keeps it open
        Window w(on());
        for (uint64_t t = 0; t < 3000; t += 16) w.step(t, true);
        CHECK(w.active());
        w.step(3016, false);
        CHECK(w.active());  // linger
        for (uint64_t t = 3032; t < 5000; t += 16) w.step(t, false);
        CHECK(!w.active());
    }
    {  // max_ms bounds one episode, then re-arms after a fast clean swap
        Config c = on();
        c.max_ms = 1000;
        Window w(c);
        for (uint64_t t = 0; t < 2000; t += 16) w.step(t, true);
        CHECK(!w.active());
        CHECK(w.expired() == 1);
        w.step(2016, false);  // fast, no card: re-arm
        CHECK(!w.active());
        w.step(2032, true);
        CHECK(w.active());
        CHECK(w.episodes() == 2);
    }
    {  // env parsing
        std::map<std::string, std::string> env{{"NWIIU_LOAD_BLOCK", "1"},
                                               {"NWIIU_LOAD_BLOCK_SLOW_MS", "250"},
                                               {"NWIIU_LOAD_BLOCK_LINGER_MS", "-5"},
                                               {"NWIIU_LOAD_BLOCK_MAX_MS", "junk"}};
        auto get = [&](const char* k) -> const char* {
            auto it = env.find(k);
            return it == env.end() ? nullptr : it->second.c_str();
        };
        Config c = config_from_env(get);
        CHECK(c.enabled);
        CHECK(c.slow_ms == 250);
        CHECK(c.linger_ms == 1500);
        CHECK(c.max_ms == 20000);
        env["NWIIU_LOAD_BLOCK"] = "0";
        CHECK(!config_from_env(get).enabled);
    }
    if (fails == 0) std::puts("load_block_test ok");
    return fails == 0 ? 0 : 1;
}
