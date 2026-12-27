// nxcore3nsp: NWIIU_NX_CORE3 parsing, fallback without core 3, placement, live changes, boot line (nx/core3_words.h).
#undef NDEBUG
#include "nx/core3_words.h"
#include "nx/thread_plan.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::nx::core3;
    // parsing
    require(parse(nullptr).uses == 0 && parse(nullptr).ok, "unset = off");
    require(parse("").uses == 0 && parse("off").uses == 0 && parse("0").uses == 0 && parse("none").uses == 0, "off spellings");
    require(parse("worker").uses == kWorker && parse("audio").uses == kAudio && parse("helper").uses == kHelper &&
                parse("cafe2").uses == kCafe2, "single names");
    require(parse("audio,cafe2").uses == (kAudio | kCafe2) && parse(" audio , helper ").uses == (kAudio | kHelper),
            "comma list, spaces ignored");
    require(parse("all").uses == kAll, "all");
    {
        const Parse p = parse("audio,bogus,cafe2");
        require(!p.ok && p.uses == (kAudio | kCafe2) && std::strcmp(p.bad, "bogus") == 0, "unknown name kept aside, known ones count");
    }
    require(!parse("audiox").ok && parse("audiox").uses == 0, "prefix of a name is not the name");
    require(parse("off,audio").uses == kAudio, "off inside a list is a no-op");
    char nm[48];
    names(kAudio | kCafe2, nm, sizeof nm);
    require(std::strcmp(nm, "audio,cafe2") == 0, "names order");
    names(0, nm, sizeof nm);
    require(std::strcmp(nm, "off") == 0, "names of nothing");
    names(kAll, nm, 8);
    require(std::strlen(nm) < 8, "names truncates safely");

    // fallback: no core 3 -> nothing applied, reason given
    {
        const Choice c = resolve(parse("audio"), false);
        require(c.requested == kAudio && c.applied == 0 && std::strstr(c.why, "unavailable") != nullptr, "no core 3: fallback");
        const Choice d = resolve(parse("audio"), true);
        require(d.applied == kAudio && std::strcmp(d.why, "ok") == 0, "core 3: applied");
        const Choice e = resolve(parse("bogus"), true);
        require(e.applied == 0 && std::strstr(e.why, "unknown") != nullptr, "only unknown names: off");
        require(resolve(parse(nullptr), false).applied == 0 && std::strcmp(resolve(parse(nullptr), false).why, "off") == 0, "default off");
    }

    // probe -> usable mirrors thread_plan's CoreProbe (mask bit AND set ok)
    {
        using nwii::nx::threadplan::CoreProbe;
        require(!CoreProbe{0x7, false}.core3_usable(), "takeover: mask 0x7, rc 0xe201 -> unusable");
        require(!CoreProbe{0xF, false}.core3_usable(), "bit set but svc refused -> unusable");
        require(CoreProbe{0xF, true}.core3_usable(), "forwarder NSP: 0xF + ok -> usable");
    }

    // placement
    const Where base{2, 0x6};
    require(place(0, Who::audio, base).core == 2 && place(0, Who::audio, base).mask == 0x6, "off: unchanged");
    require(place(kAudio, Who::audio, base).core == 3 && place(kAudio, Who::audio, base).mask == 0x8, "audio -> core 3 only");
    require(place(kAudio, Who::pool_worker, base).core == 2, "audio word leaves pool workers alone");
    require(place(kWorker, Who::pool_worker, base).mask == 0x8, "worker -> core 3");
    require(place(kHelper, Who::helper, base).core == 3, "helper -> core 3");
    require(place(kCafe2, Who::cafe_worker, {2, 0x4}).core == 3, "cafe2 -> core 3");
    require(place(kAll, Who::other, base).core == 2, "guest/render/loader never move");

    // live changes
    {
        const char* why = "";
        require(live_change(0, parse("cafe2"), true, &why) == kCafe2, "live cafe2 on");
        require(live_change(kCafe2, parse("off"), true, &why) == 0, "live back off");
        require(live_change(0, parse("worker"), true, &why) == -1 && std::strstr(why, "boot only"), "worker not live");
        require(live_change(kWorker, parse("worker,audio"), true, &why) == (kWorker | kAudio), "worker kept as booted is fine");
        require(live_change(0, parse("audio"), false, &why) == -1 && std::strstr(why, "unavailable"), "no core 3: live refused");
        require(live_change(kAudio, parse("off"), false, &why) == 0, "off always allowed");
        require(live_change(0, parse("zzz"), true, &why) == -1, "unknown refused");
    }

    // boot line
    char line[200];
    format_line(false, 0xe201, 0x7, resolve(parse("audio"), false), line, sizeof line);
    require(std::strstr(line, "nxcore3: avail=0 rc=0xe201 mask=0x7 want=audio use=off (core 3 unavailable") != nullptr, "line, fallback");
    format_line(true, 0, 0xF, resolve(parse("cafe2,helper"), true), line, sizeof line);
    require(std::strstr(line, "nxcore3: avail=1 rc=0x0 mask=0xf want=helper,cafe2 use=helper,cafe2 (ok)") != nullptr, "line, applied");
    std::puts("nx_core3_test OK");
    return 0;
}
