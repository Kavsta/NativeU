// nxpicker: profile listing/sorting, description, .last, menu input/countdown, env layer order, run-dir name (host files).
#include "nx/profile_pick.h"
#include "nx/hid_setup.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace nwii::nx::profiles;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}
void put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    FILE* f = std::fopen(p.c_str(), "w");
    std::fputs(text.c_str(), f);
    std::fclose(f);
}
// the loop of nx_platform.cpp load_env_file
int load(const char* path) {
    FILE* f = std::fopen(path, "r");
    if (!f) return -1;
    int n = 0; char line[1024];
    while (std::fgets(line, sizeof line, f)) {
        std::string key, value;
        if (!nwii::nx::envov::parse_line(line, key, value)) continue;
        setenv(key.c_str(), value.c_str(), 1); ++n;
    }
    std::fclose(f);
    return n;
}
std::string env(const char* k) { const char* v = std::getenv(k); return v ? v : "-"; }
}  // namespace

int main() {
    // description: the first "# " comment line
    check(description_of("# best26 rs75\nA=1\n") == "best26 rs75", "first comment");
    check(description_of("A=1\r\n#nospace\r\n#   padded desc \r\n# second\r\n") == "padded desc", "first '# ' line, trimmed, CRLF");
    check(description_of("A=1 # inline\n#\n").empty(), "no '# ' line");
    check(description_of("# last line without newline") == "last line without newline", "no newline");

    const fs::path root = fs::temp_directory_path() / ("nxpick_" + std::to_string(std::rand()) + "_" + std::to_string(::getpid()));
    fs::remove_all(root);
    const fs::path title = root / "switch/nxport-yoshi", app = root / "switch/yoshi-test", dir = app / "profiles";

    // listing: *.txt only, no dot files (AppleDouble "._x.txt"), sorted case-insensitively
    put(dir / "rs75.txt", "# render 0.75\nP=rs75\n");
    put(dir / "Bob.txt", "P=bob\n");
    put(dir / "alpha.txt", "# first\nP=alpha\nO=profile\n");
    put(dir / "._alpha.txt", "junk");
    put(dir / ".last", "rs75\n");
    put(dir / "notes.md", "x");
    put(dir / ".txt", "x");
    fs::create_directories(dir / "folder.txt");
    auto list = scan(dir.string());
    check(list.size() == 3, "three profiles");
    if (list.size() == 3) {
        check(list[0].name == "alpha" && list[1].name == "Bob" && list[2].name == "rs75", "case-insensitive order");
        check(list[0].description == "first" && list[1].description.empty(), "descriptions");
        check(list[0].path == (dir / "alpha.txt").string(), "path");
        check(list[0].sha.size() == 8 && list[0].sha != list[1].sha, "short sha per file");
        check(index_of(list, "rs75") == 2 && index_of(list, "nope") == -1 && index_of(list, "") == -1, "index_of");
    }
    check(scan((root / "none").string()).empty(), "no dir");

    // .last
    check(read_last(dir.string()) == "rs75", "read .last");
    write_last(dir.string(), "Bob");
    check(read_last(dir.string()) == "Bob", "write replaces .last");
    check(!fs::exists(dir / ".last.new"), "no temp file left");
    check(read_last((root / "none").string()).empty(), "no .last");

    // menu: countdown on the last choice; input cancels it; held buttons at start do nothing
    {
        Menu m(3, 2);
        check(m.index == 2 && m.seconds_left() == 5, "starts on last with 5 s");
        check(m.step(0, 4000) == Act::stay && m.seconds_left() == 1, "counting");
        check(m.step(0, 1000) == Act::run && m.index == 2, "auto-start the last choice");
    }
    {
        // first launch (no .last): HW best27 waited for ever. The first entry auto-starts.
        Menu m(3, -1);
        check(m.index == 0 && m.seconds_left() == 5, "no last: countdown on the first entry");
        check(m.step(0, 4999) == Act::stay && m.step(0, 1) == Act::run && m.index == 0, "no last: auto-start entry 0");
    }
    {
        // scripted, no .last: Down, Up, A held over frames, one run
        Menu m(3, -1);
        m.step(0, 400);
        check(m.step(kDown, 16) == Act::stay && m.index == 1, "no last: down");
        check(m.step(0, 16) == Act::stay, "release");
        check(m.step(kUp, 16) == Act::stay && m.index == 0, "no last: up");
        check(m.step(0, 16) == Act::stay, "release");
        check(m.step(kA, 16) == Act::run && m.index == 0, "no last: A runs");
        check(m.step(kA, 16) == Act::stay, "A held: no second run");
    }
    {
        // A still down from hbmenu and never released: the timer still starts the entry
        Menu m(3, -1);
        Act a = Act::stay;
        for (int t = 0; t < 6000 && a == Act::stay; t += 16) a = m.step(kA, 16);
        check(a == Act::run && m.index == 0, "A held from launch: auto-start");
    }
    {
        Menu m(3, 0);
        check(m.step(kA, 16) == Act::stay, "A held since launch ignored");
        check(m.step(kA, 400) == Act::stay && m.seconds_left() == 5, "still held: ignored, no cancel");
        check(m.step(0, 16) == Act::stay, "release");
        check(m.step(kDown, 16) == Act::stay && m.index == 1 && m.seconds_left() < 0, "down moves, cancels countdown");
        check(m.step(kDown, 16) == Act::stay && m.index == 1, "held: no repeat");
        m.step(0, 16);
        check(m.step(kUp, 16) == Act::stay && m.index == 0, "up");
        m.step(0, 16);
        check(m.step(kUp, 16) == Act::stay && m.index == 2, "up wraps");
        m.step(0, 16);
        check(m.step(kDown, 16) == Act::stay && m.index == 0, "down wraps");
        check(m.step(0, 100000) == Act::stay, "no auto-start after input");
        check(m.step(kA, 16) == Act::run && m.index == 0, "A runs");
    }
    {
        Menu m(3, 0);
        m.step(0, 400);
        check(m.step(kB, 16) == Act::plain, "B = plain env.txt");
        Menu o(3, 0);
        o.step(0, 400);
        check(o.step(kOther, 16) == Act::stay && o.seconds_left() < 0, "any button cancels the countdown");
    }

    // raw libnx pad bits -> menu keys. HW best27: Up/Down arrived, A did not; other keys run the entry too.
    {
        for (int bit : {0 /*A*/, 2 /*X*/, 9 /*ZR*/, 10 /*Plus*/, 14 /*dpad Right*/})
            check(menu_bits(uint64_t{1} << bit) == kA, "run keys");
        check(menu_bits(1u << 1) == kB, "B");
        for (int bit : {13, 17, 21}) check(menu_bits(uint64_t{1} << bit) == kUp, "up: dpad and sticks");
        for (int bit : {15, 19, 23}) check(menu_bits(uint64_t{1} << bit) == kDown, "down: dpad and sticks");
        for (int bit : {18 /*stick right*/, 22, 3 /*Y*/, 6 /*L*/}) check(menu_bits(uint64_t{1} << bit) == kOther, "no run on drift");
        Menu m(3, -1);
        m.step(0, 400);
        check(m.step(menu_bits(1u << 10), 16) == Act::run, "Plus runs");
    }

    // run-dir names
    check(run_name("rs75") == "rs75", "plain name");
    check(run_name("a b.c") == "a_b_c", "safe characters");
    const std::string l1(40, 'x'), l2 = std::string(39, 'x') + "y";
    check(run_name(l1).size() <= 32 && run_name(l1) != run_name(l2), "long names stay distinct");

    // layers: base env.txt -> folder env.txt -> profile
    put(title / "env.txt", "B=base\nO=base\nF=base\nP=base\n");
    put(app / "env.txt", "O=folder\nF=folder\nP=folder\nNWIIU_NX_ENTRY=folderentry\n");
    const std::string argv0 = "sdmc:" + (app / "yoshi-test.nro").string();
    int menu_calls = 0, menu_last = -9, menu_pick = 0;
    const auto menu = [&](const std::vector<Profile>&, int last) { ++menu_calls; menu_last = last; return menu_pick; };
    const auto reset = [] { for (const char* k : {"B", "O", "F", "P", "NWIIU_NX_ENTRY", "NWIIU_NX_PROFILE"}) unsetenv(k); };

    reset();
    write_last(dir.string(), "rs75");
    auto r = apply_layers(argv0.c_str(), title.string(), load, menu);
    check(menu_calls == 1 && menu_last == 2, "menu shown with last choice");
    check(env("B") == "base" && env("F") == "folder" && env("O") == "profile" && env("P") == "alpha", "profile over folder over base");
    check(r.name == "alpha" && r.sha.size() == 8 && r.profile_keys == 2 && r.base_keys == 4 && r.overlay_keys == 4, "result");
    check(env("NWIIU_NX_ENTRY") == "alpha", "profile names the run dir (over folder env)");
    check(read_last(dir.string()) == "alpha", "choice remembered");

    reset();
    menu_pick = -1;
    r = apply_layers(argv0.c_str(), title.string(), load, menu);
    check(r.name.empty() && env("O") == "folder" && env("NWIIU_NX_ENTRY") == "folderentry", "B = old behaviour");
    check(read_last(dir.string()) == "alpha", "B keeps .last");

    reset();
    put(app / "env.txt", "O=folder\nP=folder\nNWIIU_NX_PROFILE=rs75\n");
    menu_calls = 0;
    r = apply_layers(argv0.c_str(), title.string(), load, menu);
    check(menu_calls == 0 && r.name == "rs75" && env("P") == "rs75", "override skips the menu");
    check(read_last(dir.string()) == "alpha", "override keeps .last");

    reset();
    put(app / "env.txt", "P=folder\nNWIIU_NX_PROFILE=missing\n");
    r = apply_layers(argv0.c_str(), title.string(), load, menu);
    check(menu_calls == 0 && r.name.empty() && env("P") == "folder" && r.missing == "missing", "unknown override = plain, no menu");

    // nxbench chain arm: its env replaces the folder env.txt
    reset();
    put(app / "arm.txt", "O=arm\n");
    put(app / "env.txt", "O=folder\n");
    r = apply_layers(argv0.c_str(), title.string(), load, [](const std::vector<Profile>&, int) { return -1; },
                     (app / "arm.txt").string());
    check(r.name.empty() && env("O") == "arm", "overlay override");

    reset();
    fs::remove_all(dir);
    put(app / "env.txt", "P=folder\n");
    r = apply_layers(argv0.c_str(), title.string(), load, menu);
    check(menu_calls == 0 && r.name.empty() && env("P") == "folder", "no profiles dir = old behaviour");

    // NRO in the title folder: env.txt once, its profiles still apply
    reset();
    menu_pick = 0;
    put(title / "profiles/t.txt", "P=t\n");
    r = apply_layers(("sdmc:" + (title / "x.nro").string()).c_str(), title.string(), load, menu);
    check(r.name == "t" && env("P") == "t" && r.overlay.empty(), "title folder");

    reset();
    r = apply_layers(nullptr, title.string(), load, menu);
    check(r.name.empty() && env("P") == "base", "no argv0: base only");

    // rig (Ryujinx passes no NRO path): NWIIU_NX_PROFILE_DIR names the folder that holds profiles/
    reset();
    put(title / "env.txt", "P=base\nNWIIU_NX_PROFILE_DIR=" + title.string() + "\n");
    menu_calls = 0;
    menu_pick = 0;
    r = apply_layers(nullptr, title.string(), load, menu);
    check(menu_calls == 1 && r.name == "t" && env("P") == "t", "no argv0 + PROFILE_DIR: menu");
    unsetenv("NWIIU_NX_PROFILE_DIR");

    fs::remove_all(root);
    if (failures == 0) std::puts("nx_profile_pick_test: PASS");
    // nxhandheldA: one npad configuration per process, whoever comes first (picker in ctor101, or the game's pad shim)
    {
        int configured = 0;
        nwii::nx::hidsetup::Once once;
        const bool picker = once.run([&] { ++configured; });  // menu shown: the picker configures
        const bool game = once.run([&] { ++configured; });    // game's first pad poll
        check(picker && !game && configured == 1 && once.runs == 1, "picker first: game does not configure again");
        nwii::nx::hidsetup::Once skip;
        int c2 = 0;
        check(skip.run([&] { ++c2; }) && c2 == 1, "no menu (NWIIU_NX_PROFILE / no profiles/): the game configures");
        check(!skip.run([&] { ++c2; }) && c2 == 1, "second poll: no reconfigure");
        nwii::nx::hidsetup::Once race;
        std::atomic<int> c3{0};
        std::thread a([&] { for (int i = 0; i < 1000; ++i) race.run([&] { ++c3; }); });
        std::thread b([&] { for (int i = 0; i < 1000; ++i) race.run([&] { ++c3; }); });
        a.join(); b.join();
        check(c3 == 1 && race.runs == 1, "render + pad threads: configured once");
    }
    // nxhandheldA: a tap runs (handheld without a working A); a tap on a line picks that line; a finger already down
    // at launch (hbmenu tap) does nothing until lifted
    {
        Menu m(3, 0);
        check(m.step(kTouch, 16) == Act::stay, "touch at launch ignored");
        check(m.step(kTouch, 400) == Act::stay && m.seconds_left() == 5, "still down: ignored");
        m.step(0, 16);
        check(m.step(kTouch, 16) == Act::run, "tap runs");
        check(menu_bits(0) == 0 && (kTouch & (kUp | kDown | kA | kB | kOther)) == 0, "touch bit is its own key");
        // 16 px cells; header + blank line; rows from y = 32
        check(touch_row(10, 0, 3, 36) == -1 && touch_row(31, 0, 3, 36) == -1, "header: no row");
        check(touch_row(32, 0, 3, 36) == 0 && touch_row(47, 0, 3, 36) == 0 && touch_row(48, 0, 3, 36) == 1, "row 0, 1");
        check(touch_row(32 + 2 * 16, 0, 3, 36) == 2 && touch_row(32 + 3 * 16, 0, 3, 36) == -1, "below the list: none");
        check(touch_row(32, 40, 50, 36) == 5 && first_row(40, 36) == 5, "scrolled list");
        check(touch_row(32 + 36 * 16, 40, 50, 36) == -1, "below the window: none");
    }

    return failures == 0 ? 0 : 1;
}
