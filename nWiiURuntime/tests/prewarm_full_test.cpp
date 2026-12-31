// macyoshi-prewarm-start: NWIIU_PREWARM_FULL decision, fingerprint and marker (runtime/prewarm_full.h).
#include "runtime/prewarm_full.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <unistd.h>

int main() {
    using namespace nwii::runtime::prewarmfull;
    int bad = 0;
    const auto check = [&](bool ok, const char* m) {
        if (!ok) {
            std::printf("FAIL %s\n", m);
            ++bad;
        }
    };
    // mode words
    check(mode_from_env(nullptr) == Mode::off, "unset is off");
    check(mode_from_env("") == Mode::off, "empty is off");
    check(mode_from_env("0") == Mode::off, "0 is off");
    check(mode_from_env("1") == Mode::always, "1 is always");
    check(mode_from_env("always") == Mode::always, "always");
    check(mode_from_env("stale") == Mode::stale, "stale");
    check(mode_from_env("00") == Mode::stale, "other words are stale (never silently off)");
    // cap
    check(max_ms_from_env(nullptr) == 0, "cap default none (hold until the whole list is built)");
    check(max_ms_from_env("0") == 0, "cap 0 = none");
    check(max_ms_from_env("300") == 300000, "cap 300 s");
    check(max_ms_from_env("x") == 0, "unparsable cap = none");

    Inputs a{"uuid-AAAA", "stampA-B", "yoshi-4k", 0x1234, 0x77};
    const std::string fa = fingerprint(a);
    check(field(fa, "exe") == "uuid-AAAA", "field exe");
    check(field(fa, "stamp") == "stampA-B", "field stamp");
    check(field(fa, "profile") == "yoshi-4k", "field profile");
    check(field(fa, "config") == "0000000000001234", "field config");
    check(field(fa, "list") == "0000000000000077", "field list");
    check(field(fa, "nwfm") == "1", "format field");
    check(field(fa, "ex").empty(), "prefix of a key is not the key");
    Inputs nl = a;
    nl.profile = "a\nexe evil";
    check(field(fingerprint(nl), "exe") == "uuid-AAAA", "newline in a value cannot inject a field");
    check(field(fingerprint(nl), "profile") == "a exe evil", "newline in a value is flattened to a space");

    // decisions
    check(!decide(Mode::off, std::nullopt, fa).full, "off never holds");
    check(!decide(Mode::off, std::string("junk"), fa).full, "off ignores the marker");
    check(decide(Mode::always, fa, fa).full, "always holds even when fresh");
    auto d = decide(Mode::stale, std::nullopt, fa);
    check(d.full && std::string(d.why) == "no_marker", "no marker = full (first start / cold cache)");
    d = decide(Mode::stale, fa, fa);
    check(!d.full && std::string(d.why) == "fresh", "same fingerprint = old path (warm start unchanged)");
    Inputs b = a;
    b.exe = "uuid-BBBB";
    d = decide(Mode::stale, fa, fingerprint(b));
    check(d.full && std::string(d.why) == "exe", "relinked runner = full (same stamp)");
    b = a;
    b.stamp = "stampC-D";
    d = decide(Mode::stale, fa, fingerprint(b));
    check(d.full && std::string(d.why) == "stamp", "translator change = full");
    b = a;
    b.profile = "yoshi-direct";
    d = decide(Mode::stale, fa, fingerprint(b));
    check(d.full && std::string(d.why) == "profile", "profile change = full");
    b = a;
    b.config = 0x9999;
    d = decide(Mode::stale, fa, fingerprint(b));
    check(d.full && std::string(d.why) == "config", "config change = full");
    b = a;
    b.list = 0x78;
    d = decide(Mode::stale, fa, fingerprint(b));
    check(d.full && std::string(d.why) == "list", "shipped list change = full");
    d = decide(Mode::stale, std::nullopt, fa, false, true);
    check(!d.full && std::string(d.why) == "no_hold", "no card hold = no full hold (no 900 s blind wait)");
    d = decide(Mode::always, std::nullopt, fa, true, false);
    check(!d.full && std::string(d.why) == "read_only", "read-only cache = no full hold (could never be fresh)");
    d = decide(Mode::stale, std::string("nwfm 0\n") + fa.substr(7), fa);
    check(d.full && std::string(d.why) == "format", "other format = full");
    d = decide(Mode::stale, fa + "extra\n", fa);
    check(d.full && std::string(d.why) == "format", "damaged marker = full");
    d = decide(Mode::stale, std::string(""), fa);
    check(d.full, "empty marker = full");

    // commit rule
    check(should_commit({true, "exe"}, true), "full + complete commits");
    check(!should_commit({true, "exe"}, false), "full but cut short does not commit");
    check(!should_commit({false, "fresh"}, true), "fresh start writes nothing");
    check(!should_commit({true, "exe"}, true, 0, true), "empty record set does not commit");
    check(!should_commit({true, "exe"}, true, 100, false), "refused / interrupted scan does not commit");
    check(should_commit({true, "exe"}, true, 100, true), "complete + scan ok commits");
    check(!should_commit({true, "exe"}, true, 100, true, 3), "translate-only records cut (quit) do not commit");
    check(should_commit({true, "exe"}, true, 100, true, 0), "no translate-only cut commits");

    // marker round trip in a temp dir
    char tmpl[] = "/tmp/prewarm_full_test.XXXXXX";
    const char* dir = mkdtemp(tmpl);
    check(dir != nullptr, "mkdtemp");
    if (dir != nullptr) {
        const std::filesystem::path p = std::filesystem::path(dir) / "sub";
        check(!read_file(marker_path(p)).has_value(), "no marker before write");
        check(write_marker(p, fa), "write marker (creates the dir)");
        auto back = read_file(marker_path(p));
        check(back && *back == fa, "marker round trip");
        check(!decide(Mode::stale, back, fa).full, "written marker makes the next start fresh");
        check(!std::filesystem::exists(std::filesystem::path(marker_path(p)).concat(".new")), "no .new left");
        check(file_hash(marker_path(p)) == fnv1a(fa.data(), fa.size()), "file_hash = fnv1a of bytes");
        check(file_hash(p / "missing") == 0, "missing file hash 0");
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    if (bad) return 1;
    std::puts("prewarm_full_test ok");
    return 0;
}
