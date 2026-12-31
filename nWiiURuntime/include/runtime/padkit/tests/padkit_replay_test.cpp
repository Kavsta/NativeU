// SPDX-License-Identifier: MPL-2.0
// padkit (input-lib): the golden input replays (tests/replays/*.txt) through a Session, plus the harness's own
// checks (a wrong expectation must fail, a bad stream must be refused). Usage: padkit_replay_test <replays dir>.
// The same file and the same streams in NativeU and the SWHD fork: the Mac and Switch paths share this test set.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "../replay.h"

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); ++fails; } } while (0)

int main(int argc, char** argv) {
    using padkit::replay::play;
    // the harness itself
    {
        const char* good = "words popup=X:300\nat 0 buttons=X\nat 400 buttons=none\nexpect popped=1 toggles=1 buttons=none\n";
        CHECK(play(good).ok());
        auto r = play("words popup=X:300\nat 0 buttons=X\nat 400 buttons=none\nexpect popped=0\n");
        CHECK(!r.ok() && r.failures.size() == 1 && r.failures[0].find("line 4") == 0 && r.failures[0].find("popped=1 (want 0)") != std::string::npos);
        CHECK(!play("words popup=X:300\nat 0 buttons=X\nat 400\nexpect toggles=2\n").ok());
        CHECK(!play("words popup=X:300\nat 0 buttons=X\nat 400\nexpect buttons=A\n").ok());
        CHECK(!play("words popup=X:300\nat 0 buttons=X\nat 400\n").ok());                     // no expectation at all
        CHECK(!play("words popup=X:300\nat 0 buttons=Q\nexpect toggles=0\n").ok());            // unknown button
        CHECK(!play("words popup=X:300\nat 100\nat 50\nexpect toggles=0\n").ok());             // time goes back
        CHECK(!play("words popup=X:300\nfly 3\nexpect toggles=0\n").ok());                     // unknown statement
        CHECK(!play("words popup=X:300\nat 0 colour=red\nexpect toggles=0\n").ok());           // unknown input
        CHECK(!play("words popup=X:300\nat 0\nexpect height=3\n").ok());                       // unknown expectation
        CHECK(!play("expect toggles=0\n").ok());                                               // expect before any poll
        CHECK(!play("words popup=X:300\nat 0\nexpect\n").ok());                              // nothing to check
        CHECK(!play("words popup=X:300\nat 0\nexpect touch=yes\n").ok() && !play("words popup=X:300\nat 0\nexpect toggles=\n").ok());
        // an `at` between two polls is seen by the next poll, and the expect after it checks that one
        CHECK(play("words popup=- pointer=-\nat 0\nat 50 buttons=A\nexpect buttons=A\n").ok());
        // never= / touched=: every poll since the last expect, not only the last
        CHECK(play("words popup=X:300\nat 0 buttons=X\nat 100 buttons=none\nrun 300\nexpect buttons=none never=A\n").ok());
        CHECK(!play("words popup=X:300\nat 0 buttons=X\nat 100 buttons=none\nrun 300\nexpect buttons=none never=X\n").ok());
        CHECK(play("words popup=X:300\nat 0 buttons=X\nat 100 buttons=none\nrun 300\nexpect buttons=none\nrun 400\nexpect never=X\n").ok());
        CHECK(!play("words popup=X:300\nat 0\nexpect never=Q\n").ok());
        CHECK(!play("words popup=X:300\nat 0\nexpect never=none\n").ok() && !play("words popup=X:300\nat 0\nexpect tol=1\n").ok());
        CHECK(!play("at 0\nrun 100\nwords popup=X:300\nexpect toggles=0\n").ok());             // words after polls
        CHECK(!play("at 0\nrun 100\nrate 30\nexpect toggles=0\n").ok());
        CHECK(!play("rate 0\nat 0\nexpect toggles=0\n").ok() && !play("window 0 720\nat 0\nexpect toggles=0\n").ok());
        CHECK(play("# only a comment\nwords popup=- pointer=-\nat 0 buttons=A+B\nexpect buttons=A+B touch=0 cursor=0 # trailing\n").ok());
        // tolerances: u within tol, raw guest values within 1
        const std::string base = "words popup=X:300 pointer=auto\nscreen touch=1\nat 0 buttons=X\nat 400 buttons=none\nat 500 screen_touch=640,360\n";
        CHECK(play(base + "expect touch=1 u=0.5 v=0.5 gx=2048 gy=2048\n").ok());
        CHECK(!play(base + "expect touch=1 u=0.52\n").ok() && play(base + "expect touch=1 u=0.52 tol=0.05\n").ok());
        CHECK(!play(base + "expect gx=2050\n").ok() && play(base + "expect gx=2049\n").ok());
        CHECK(play(base + "expect touch=1\nat 600 screen_touch=up\nrun 700\nexpect touch=0 touched=1\nrun 800\nexpect touched=0\n").ok());
        CHECK(!play(base + "expect touch=1\nat 600 screen_touch=up\nrun 700\nexpect touch=0 touched=0\n").ok());
        // the poll rate is the stream's: 30 Hz polls land on 0, 33.3, 66.7 ms
        r = play("words popup=X:300\nrate 30\nat 0\nrun 100\nexpect toggles=0\n");
        CHECK(r.ok() && r.last.polls == 4);
        r = play("words popup=X:300\nat 0\nrun 100\nexpect toggles=0\n");
        CHECK(r.ok() && r.last.polls == 7);
    }
    if (argc < 2) {
        std::printf("usage: padkit_replay_test <replays dir>\n");
        return 2;
    }
    std::vector<std::filesystem::path> files;
    for (const auto& e : std::filesystem::directory_iterator(argv[1]))
        if (e.path().extension() == ".txt") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    unsigned checks = 0;
    for (const auto& f : files) {
        std::ifstream in(f);
        std::stringstream text;
        text << in.rdbuf();
        const auto r = play(text.str());
        checks += r.checks;
        if (!r.ok()) {
            ++fails;
            std::printf("FAIL %s (%u expectations)\n", f.filename().string().c_str(), r.checks);
            for (const auto& m : r.failures) std::printf("  %s\n", m.c_str());
        }
    }
    CHECK(files.size() >= 8);
    std::printf("padkit_replay_test: %zu streams, %u expectations, %d failures\n", files.size(), checks, fails);
    return fails ? 1 : 0;
}
