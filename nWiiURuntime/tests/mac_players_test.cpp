// Keep assert-style checks live in Release builds.
#undef NDEBUG
// macyoshi2p NWIIU_PLAYERS: host controllers -> Wii U players 1-4 on the Mac.
// (1) the pure slot rules (mac_players::Assigner), channel map, notifier,
// scripted player; (2) the Players<> glue on a fake SDL backend (hot-plug,
// P1 follow, open/close, reads); (3) the guest side on a Machine rig: players
// 2-4 as Pro Controllers on KPAD / WPAD channels with connect callbacks,
// WPADDisconnect + button reconnect, WPADGetInfoAsync, NWIIU_PLAYERS=1 and
// NWIIU_KPAD_PRO unchanged. Synthetic data only.
// -DMAC_PLAYERS_PURE: only the pure parts (1) + (2), no runtime library
// (tools: mutants of mac_players.h build in seconds).
#include "runtime/kpad_pro.h"
#include "runtime/mac_players.h"
#include "test_support.h"
#ifndef MAC_PLAYERS_PURE
#include "runtime/cafe_padscore.h"
#include "runtime/machine.h"
#endif

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace mp = nwii::runtime::mac_players;
namespace kp = nwii::runtime::kpad_pro;
using nwii::runtime::VpadInput;

mp::DeviceInfo dev(uint32_t id, std::string key, mp::Kind kind = mp::Kind::full) {
    return {id, std::move(key), kind, "pad" + std::to_string(id)};
}

void test_parse_and_channels() {
    test::require(mp::players_from(nullptr) == 1 && mp::players_from("") == 1 && mp::players_from("0") == 1 &&
                      mp::players_from("x") == 1 && mp::players_from("12") == 1,
                  "NWIIU_PLAYERS unset / 0 / junk = 1");
    test::require(mp::players_from("1") == 1 && mp::players_from("2") == 2 && mp::players_from("4") == 4 &&
                      mp::players_from("9") == 4,
                  "NWIIU_PLAYERS 1..4, above 4 clamps to 4");
    // GamePad mode: channel c = player c + 1
    test::require(mp::player_of_channel(0, false, 4) == 1 && mp::player_of_channel(2, false, 4) == 3 &&
                      mp::player_of_channel(3, false, 4) == -1,
                  "GamePad mode: channel 0-2 = players 2-4, channel 3 none");
    test::require(mp::player_of_channel(0, false, 2) == 1 && mp::player_of_channel(1, false, 2) == -1,
                  "2 players: only channel 0");
    test::require(mp::player_of_channel(0, true, 4) == 0 && mp::player_of_channel(3, true, 4) == 3 &&
                      mp::player_of_channel(1, true, 1) == -1 && mp::player_of_channel(4, false, 4) == -1,
                  "Pro mode: channel c = player c; out of range = none");
    mp::Notifier n;
    int32_t reason = 99;
    test::require(!n.change(0, false, &reason), "nothing connected: nothing to tell");
    test::require(n.change(0, true, &reason) && reason == mp::kConnected, "connect told once");
    test::require(!n.change(0, true, &reason), "not twice");
    test::require(n.change(0, false, &reason) && reason == mp::kDisconnected, "disconnect told");
    test::require(!n.change(7, true, &reason), "bad channel ignored");
    n.unknown[1] = true;
    test::require(n.force(1, false, &reason) && reason == mp::kDisconnected && !n.unknown[1],
                  "after a state load the state is told even when unchanged");
}

void test_assigner_rules() {
    mp::Assigner a(4);
    test::require(a.added(dev(10, "pro")) == 0, "first controller = P1");
    test::require(a.added(dev(11, "ds")) == 1 && a.added(dev(12, "xb")) == 2, "connection order");
    test::require(a.added(dev(11, "ds")) == 1, "the same live id again: same slot (idempotent)");
    test::require(a.removed(11) == 1 && !a.live(1) && a.device(1) == 0, "P2 leaves: slot 1 empty, kept");
    test::require(a.added(dev(13, "joy", mp::Kind::joycon_left)) == 3, "a newcomer takes a never-used slot first");
    test::require(a.added(dev(21, "ds")) == 1, "P2's controller returns (new SDL id, same key): its own slot");
    test::require(a.removed(10) == 0, "P1 leaves");
    test::require(a.added(dev(30, "new"), true, 2000) == 0,
                  "P1 is never left empty for a newcomer (once its own pad's 2 s hold is over)");
    test::require(a.added(dev(31, "fifth")) == -1 && a.waiting() == 1, "all 4 taken: the fifth waits");
    test::require(a.removed(12) == 2, "P3 leaves");
    mp::DeviceInfo next;
    test::require(a.promote(&next) == 2 && next.id == 31 && a.waiting() == 0, "the waiting one takes the freed slot");
    test::require(a.removed(31) == 2 && a.added(dev(32, "fifth")) == 2, "and keeps it across a reconnect");
    test::require(a.removed(999) == -1, "unknown id: nothing");

    mp::Assigner back(4);
    back.added(dev(1, "a"));
    back.added(dev(2, "b"));
    back.added(dev(3, "c"));
    back.removed(2);
    back.removed(3);
    test::require(back.added(dev(9, "c")) == 2, "P3's pad returns to P3 although P2 is free");

    mp::Assigner kind(4);
    kind.added(dev(1, "a"));
    kind.added(dev(2, "joy", mp::Kind::joycon_left));
    kind.removed(2);
    test::require(kind.added(dev(3, "joy", mp::Kind::full)) == 2,
                  "same key but another kind (pair now combined) is a newcomer, not slot 1");

    // SDL replaces Joy-Con devices when a pair joins or splits
    mp::Assigner joy(4);
    joy.added(dev(1, "pro"), true, 0);
    test::require(joy.added(dev(2, "jl", mp::Kind::joycon_left), true, 100) == 1, "single L = P2");
    test::require(joy.added(dev(3, "jr", mp::Kind::joycon_right), true, 200) == 2, "single R = P3 for now");
    joy.removed(2, 300);
    joy.removed(3, 300);
    test::require(joy.added(dev(4, "pair", mp::Kind::joycon_pair), true, 400) == 1,
                  "the combined pair takes the slot its Joy-Cons just left (P2)");
    joy.removed(4, 5000);
    test::require(joy.added(dev(5, "jl", mp::Kind::joycon_left), true, 5100) == 1,
                  "split again: the first single takes the pair's slot");
    test::require(joy.added(dev(6, "other", mp::Kind::joycon_left), true, 9000) == 3,
                  "a Joy-Con long after: an ordinary newcomer (never-used slot first)");
    mp::Assigner late(4);
    late.added(dev(1, "pro"), true, 0);
    late.added(dev(2, "jl", mp::Kind::joycon_left), true, 0);
    late.removed(2, 0);
    test::require(late.added(dev(3, "pair", mp::Kind::joycon_pair), true, 1501) == 2,
                  "outside the 1.5 s window the old slot is not taken");
    mp::Assigner fullpad(4);
    fullpad.added(dev(1, "pro"), true, 0);
    fullpad.added(dev(2, "jl", mp::Kind::joycon_left), true, 0);
    fullpad.removed(2, 0);
    test::require(fullpad.added(dev(3, "xbox"), true, 10) == 2, "a non-Joy-Con never takes a Joy-Con's slot");

    mp::Assigner two(2);
    test::require(two.max_players() == 2 && two.added(dev(1, "a")) == 0 && two.added(dev(2, "b")) == 1 &&
                      two.added(dev(3, "c")) == -1,
                  "NWIIU_PLAYERS=2: two slots only");
    test::require(two.removed(3) == -1 && two.waiting() == 0, "a waiting device that leaves is dropped");
    test::require(mp::Assigner(0).max_players() == 1 && mp::Assigner(9).max_players() == 4, "clamped");

    mp::Assigner synth(4);
    test::require(synth.added(dev(mp::kSynthId, "synth"), false) == 1, "allow_p1=false: never player 1");
    test::require(synth.added(dev(5, "pad")) == 0, "a real pad then takes P1");
}

void test_synth_script() {
    const VpadInput a = mp::synth_input(0);
    test::require((a.buttons & nwii::runtime::vpad_button::a) != 0 && a.sticks[0] == 1.0f, "t=0: A + walk right");
    const VpadInput b = mp::synth_input(500);
    test::require(b.buttons == 0 && b.sticks[0] == 1.0f, "t=0.5 s: no A, still right");
    const VpadInput c = mp::synth_input(2000);
    test::require((c.buttons & nwii::runtime::vpad_button::a) != 0 && c.sticks[0] == -1.0f, "t=2 s: A + walk left");
    test::require(mp::synth_input(3600).sticks[0] == 1.0f, "repeats every 3.6 s");
}

// ---- fake SDL backend
struct FakeBackend {
    struct Pad {
        mp::DeviceInfo info;
        VpadInput input;
    };
    std::vector<Pad> pads;  // connected, connection order
    std::map<uint32_t, int> open_count;
    std::vector<std::string> lines;

    std::vector<uint32_t> list() const {
        std::vector<uint32_t> ids;
        for (const auto& p : pads) ids.push_back(p.info.id);
        return ids;
    }
    mp::DeviceInfo info(uint32_t id) const {
        for (const auto& p : pads)
            if (p.info.id == id) return p.info;
        return {id, "", mp::Kind::full, "gone"};
    }
    bool present(uint32_t id) const {
        for (const auto& p : pads)
            if (p.info.id == id) return true;
        return false;
    }
    void* open(uint32_t id) {
        ++open_count[id];
        return reinterpret_cast<void*>(static_cast<uintptr_t>(id));
    }
    void close(void* h) { --open_count[static_cast<uint32_t>(reinterpret_cast<uintptr_t>(h))]; }
    VpadInput read(void* h) const {
        const auto id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(h));
        for (const auto& p : pads)
            if (p.info.id == id) return p.input;
        return {};
    }
    void log(const char* line) { lines.emplace_back(line); }
    std::map<uint32_t, int> player_led;
    void set_player(void* h, int slot) { player_led[static_cast<uint32_t>(reinterpret_cast<uintptr_t>(h))] = slot; }
    void plug(uint32_t id, std::string key, mp::Kind kind = mp::Kind::full) { pads.push_back({dev(id, key, kind), {}}); }
    void plug_as(uint32_t id, std::string name, uint32_t vidpid, char driver) {
        mp::DeviceInfo d{id, "vp" + std::to_string(vidpid), mp::Kind::full, std::move(name), vidpid, driver};
        pads.push_back({d, {}});
    }
    void unplug(uint32_t id) {
        for (size_t i = 0; i < pads.size(); ++i)
            if (pads[i].info.id == id) pads.erase(pads.begin() + static_cast<long>(i));
    }
    Pad& pad(uint32_t id) {
        for (auto& p : pads)
            if (p.info.id == id) return p;
        test::require(false, "no such fake pad");
        return pads.front();
    }
    bool logged(const std::string& needle) const {
        for (const auto& l : lines)
            if (l.find(needle) != std::string::npos) return true;
        return false;
    }
};

void test_glue_fake_sdl() {
    FakeBackend be;
    be.plug(1, "pro");
    be.plug(2, "joyL", mp::Kind::joycon_left);
    {
        mp::Players<FakeBackend> players(be, 4);
        players.start(0);
        test::require(players.p1_device() == 1, "start: the first present pad is P1 (SdlController follows it)");
        test::require(be.open_count[1] == 0 && be.open_count[2] == 1, "P1 is not opened by the glue; P2 is");
        test::require(be.player_led[2] == 1 && be.player_led.count(1) == 0, "P2's lights show player 2");
        test::require(be.logged("[players] P2: pad2, single Joy-Con (L), sideways (Wii U Pro Controller)"),
                      "the run log names P2 and its kind");
        const size_t lines = be.lines.size();
        players.on_added(2);  // SDL also sends ADDED for devices present at start
        players.on_added(1);
        test::require(be.open_count[2] == 1 && be.lines.size() == lines,
                      "a repeated ADDED is ignored (no second open, no second log line)");
        VpadInput in;
        be.pad(2).input.buttons = nwii::runtime::vpad_button::a;
        be.pad(2).input.sticks[0] = -0.5f;
        test::require(players.read(1, in) && in.buttons == nwii::runtime::vpad_button::a && in.sticks[0] == -0.5f,
                      "player 2 reads its own pad");
        test::require(!players.read(2, in) && !players.read(0, in) && !players.read(9, in),
                      "no P3; P1 / out of range are not read here");
        be.unplug(2);
        players.on_removed(2);
        test::require(be.open_count[2] == 0 && !players.read(1, in), "P2 unplugged: closed, not connected");
        be.plug(7, "joyL", mp::Kind::joycon_left);
        players.on_added(7);
        test::require(players.assigner().device(1) == 7 && be.open_count[7] == 1, "the same Joy-Con returns as P2");
        be.unplug(1);
        players.on_removed(1, 10000);
        test::require(players.p1_device() == 0, "P1 unplugged: no P1 pad (keyboard only), P2 stays P2");
        be.plug(8, "xbox");
        players.on_added(8, 12500);
        test::require(players.p1_device() == 8 && be.open_count[8] == 0, "a newcomer fills P1 (followed, not opened)");
    }
    test::require(be.open_count[7] == 0, "destruction closes every open pad");

    FakeBackend none;
    mp::Players<FakeBackend> synth(none, 2);
    synth.start(1000, 3000);
    VpadInput in;
    synth.tick(2999);
    test::require(!synth.read(1, in), "scripted P2 not before its start time");
    synth.tick(3000);
    test::require(synth.read(1, in) && (in.buttons & nwii::runtime::vpad_button::a) != 0 && in.sticks[0] == 1.0f,
                  "scripted P2 plugs in at its time and presses A");
    test::require(synth.p1_device() == 0 && synth.assigner().device(1) == mp::kSynthId,
                  "scripted P2 never takes P1 (keyboard stays P1)");
    synth.tick(3500);
    test::require(synth.read(1, in) && in.buttons == 0, "A released between presses");
    test::require(none.open_count.empty(), "the scripted player opens no device");

    // input-lib2: NWIIU_P2_SYNTH=2: two scripted players (P2, P3; ASA's pilot + navigator), one a second apart,
    // each its own phase; never P1; a third would wait with 3 players max
    {
        FakeBackend none3;
        mp::Players<FakeBackend> two(none3, 3);
        two.start(1000, 3000, 2);
        two.tick(3000);
        VpadInput p2, p3;
        test::require(two.read(1, p2) && !two.read(2, p3), "P2 at its time, P3 not yet");
        two.tick(3999);
        test::require(!two.read(2, p3), "P3 not before a second later");
        two.tick(4000);
        test::require(two.read(1, p2) && two.read(2, p3), "P3 a second later");
        test::require(two.assigner().device(1) == mp::kSynthId && two.assigner().device(2) == mp::kSynthId + 1 &&
                          two.p1_device() == 0,
                      "P2 = synth 1, P3 = synth 2, P1 stays the keyboard");
        test::require((p3.buttons & nwii::runtime::vpad_button::a) == 0 && p3.sticks[0] == 1.0f,
                      "P3 starts 1.2 s into the script (walking right, between A presses)");
        two.tick(4400);  // P2 1.4 s (right), P3 0.4 + 1.2 = 1.6 s (right)
        two.read(1, p2), two.read(2, p3);
        test::require(p2.sticks[0] == 1.0f && p3.sticks[0] == 1.0f, "both walk right early on");
        two.tick(5000);  // P2 2.0 s (left), P3 1.0 + 1.2 = 2.2 s (left)
        two.read(1, p2), two.read(2, p3);
        test::require(p2.sticks[0] == -1.0f && p3.sticks[0] == -1.0f, "then left");
        two.tick(7000);  // P2 4.0 s -> 0.4 (right), P3 3.0 + 1.2 = 4.2 -> 0.6 (right); A: P2 at 4000 % 1000 = 0 (down)
        two.read(1, p2), two.read(2, p3);
        test::require((p2.buttons & nwii::runtime::vpad_button::a) != 0 && (p3.buttons & nwii::runtime::vpad_button::a) == 0,
                      "their A presses differ (1.2 s apart)");
        test::require(none3.open_count.empty(), "scripted players open no device");
        mp::Players<FakeBackend> many(none3, 2);
        many.start(0, 0, 3);
        many.tick(5000);
        VpadInput extra;
        test::require(many.assigner().device(1) == mp::kSynthId && many.p1_device() == 0 && !many.read(2, extra),
                      "3 scripted with 2 players max: one plays as P2, none takes P1, no P3");
        mp::Players<FakeBackend> clamp(none3, 4);
        clamp.start(0, 0, 9);
        clamp.tick(9000);
        test::require(clamp.assigner().device(3) == mp::kSynthId + 2 && clamp.p1_device() == 0,
                      "the count is clamped to 3 (P2-P4)");
        test::require(mp::is_synth(mp::kSynthId + 2) && !mp::is_synth(mp::kSynthId + 3) && !mp::is_synth(5),
                      "synth ids");
        test::require(mp::synth_input(1200, 0).sticks[0] == mp::synth_input(0, 1).sticks[0] &&
                          mp::synth_input(1200, 0).buttons == mp::synth_input(0, 1).buttons,
                      "index 1 = the same script 1.2 s on");
    }
}

// Playtest 12-30 (log of the USER's TV session): a virtual "Xbox Series X
// Controller" (a Switch 2 Pro Controller behind a driver app) showed up twice
// at once (P1 + P3), flapped, landed in new slots and took P1 from the USER's
// Pro Controller. The exact sequences, fixed.
void test_playtest_xbox_duplicate_and_flap() {
    constexpr uint32_t kXbox = 0x045E0B13u;
    FakeBackend be;
    be.plug_as(1, "Nintendo Switch Pro Controller", 0x057E2009u, 'h');
    mp::Players<FakeBackend> players(be, 4);
    players.start(0);
    be.plug_as(2, "Xbox Series X Controller", kXbox, 'h');
    players.on_added(2, 1000);
    test::require(players.assigner().device(1) == 2, "the Xbox pad = P2");
    be.plug_as(3, "Xbox Series X Controller", kXbox, 'm');
    players.on_added(3, 1010);
    test::require(players.aliases() == 1 && !players.assigner().live(2) && be.open_count[3] == 0,
                  "the same pad through a second driver is not a new player (no P3, not opened)");
    test::require(be.logged("the same pad as P2"), "and the log says so");
    // the driver the player uses goes, the other stays: the player continues
    be.unplug(2);
    players.on_removed(2, 2000);
    test::require(players.assigner().device(1) == 3 && be.open_count[3] == 1 && be.open_count[2] == 0 &&
                      players.aliases() == 0,
                  "the other driver's device takes over P2 (opened), the game sees P2 stay");
    be.unplug(3);
    players.on_removed(3, 2100);
    test::require(!players.assigner().live(1), "both gone: P2 disconnected (slot kept)");
    // flap: the USER's P1 pad goes at the same moment, the Xbox comes back
    be.unplug(1);
    players.on_removed(1, 2100);
    be.plug_as(4, "Xbox Series X Controller", kXbox, 'm');
    players.on_added(4, 2600);
    test::require(players.assigner().device(1) == 4 && players.p1_device() == 0,
                  "the Xbox pad returns to P2 (vendor:product key), does NOT take the P1 that just went");
    be.plug_as(5, "Xbox Series X Controller", kXbox, 'h');
    players.on_added(5, 2610);
    test::require(players.aliases() == 1 && !players.assigner().live(2), "its second driver again: merged");
    be.plug_as(6, "Nintendo Switch Pro Controller", 0x057E2009u, 'h');
    players.on_added(6, 3000);
    test::require(players.p1_device() == 6, "the USER's Pro Controller returns to P1");
    // remove the alias: nothing changes
    be.unplug(5);
    players.on_removed(5, 3100);
    test::require(players.assigner().device(1) == 4 && players.aliases() == 0, "alias gone: P2 unchanged");
}

void test_review_alias_cases() {
    constexpr uint32_t kXbox = 0x045E0B13u;
    // two real pads of the same model on one driver: two players
    FakeBackend be;
    be.plug_as(1, "Xbox", kXbox, 'h');
    be.plug_as(2, "Xbox", kXbox, 'h');
    mp::Players<FakeBackend> two(be, 4);
    two.start(0);
    test::require(two.assigner().device(0) == 1 && two.assigner().device(1) == 2 && two.aliases() == 0,
                  "same model, same driver: not merged");
    // each has its own second-driver view; each view belongs to its own pad
    be.plug_as(3, "Xbox", kXbox, 'm');
    two.on_added(3, 100);
    be.plug_as(4, "Xbox", kXbox, 'm');
    two.on_added(4, 110);
    test::require(two.aliases() == 2 && !two.assigner().live(2), "one alias per pad and driver");
    be.unplug(2);
    two.on_removed(2, 200);
    test::require(two.assigner().device(1) == 4 && two.assigner().device(0) == 1,
                  "P2's own second view takes P2 (not P1's view)");
    // the first pad's 'h' device goes: its own 'm' view (id 3) takes P1
    be.unplug(1);
    two.on_removed(1, 300);
    test::require(two.assigner().device(0) == 3 && two.aliases() == 0, "P1's view takes P1");

    // a late ADDED for a device already gone is ignored
    FakeBackend late;
    mp::Players<FakeBackend> lp(late, 4);
    lp.start(0);
    lp.on_added(42, 10);
    test::require(!lp.assigner().live(0) && lp.assigner().waiting() == 0, "late ADDED of a vanished device: ignored");

    // the duplicate of a waiting pad is not queued as a second player; it
    // becomes the pad when the waiting device goes
    FakeBackend full;
    full.plug_as(1, "A", 0x1, 'h');
    full.plug_as(2, "B", 0x2, 'h');
    mp::Players<FakeBackend> fp(full, 2);
    fp.start(0);
    full.plug_as(3, "Xbox", kXbox, 'h');
    fp.on_added(3, 10);
    full.plug_as(4, "Xbox", kXbox, 'm');
    fp.on_added(4, 20);
    test::require(fp.assigner().waiting() == 1 && fp.aliases() == 1, "duplicate of a waiting pad: merged");
    full.unplug(3);
    fp.on_removed(3, 30);
    test::require(fp.assigner().waiting() == 1 && fp.aliases() == 0, "its other view waits in its place");
    full.unplug(2);
    fp.on_removed(2, 40);
    fp.tick(2100);
    test::require(fp.assigner().device(1) == 4, "and gets the slot once one frees (after the hold)");
}

void test_hold_and_pin() {
    mp::Assigner a(4);
    a.added(dev(1, "p1"), true, 0);
    a.added(dev(2, "p2"), true, 0);
    a.removed(1, 1000);
    test::require(a.added(dev(3, "new"), true, 1500) == 2, "P1 held 2 s for its own pad: a newcomer goes to P3");
    test::require(a.added(dev(4, "new2"), true, 3000) == 0, "after 2 s a newcomer fills P1");
    a.removed(3, 4000);
    test::require(a.added(dev(5, "x"), true, 4100) == 3, "a just-freed slot is held too: never-used first");
    test::require(a.added(dev(6, "y"), true, 4200) == 2, "full otherwise: the held slot is used rather than wait");

    // NWIIU_PLAYERS=2, P2 playing, P1's pad just went: a newcomer waits for the hold, then gets P1
    FakeBackend be;
    be.plug_as(1, "P1 pad", 0x1, 'h');
    be.plug_as(2, "P2 pad", 0x2, 'h');
    mp::Players<FakeBackend> two(be, 2);
    two.start(0);
    be.unplug(1);
    two.on_removed(1, 1000);
    be.plug_as(3, "other", 0x3, 'h');
    two.on_added(3, 1200);
    test::require(two.p1_device() == 0 && two.assigner().waiting() == 1, "P1 held: the newcomer waits");
    two.tick(2500);
    test::require(two.p1_device() == 0, "still held at 1.5 s");
    two.tick(3001);
    test::require(two.p1_device() == 3 && two.assigner().waiting() == 0, "hold over: the waiting pad is P1");

    mp::Assigner pin(4);
    pin.set_p1_pin("Xbox");
    mp::DeviceInfo pro{1, "pro", mp::Kind::full, "Nintendo Switch Pro Controller"};
    mp::DeviceInfo xbox{2, "xb", mp::Kind::full, "Xbox Series X Controller"};
    test::require(pin.added(pro, true, 0) == 1, "NWIIU_P1_PAD=Xbox: another pad never takes P1");
    test::require(pin.added(xbox, true, 10) == 0, "the pinned pad is P1 (case-insensitive)");
    pin.removed(2, 100);
    mp::DeviceInfo ds{3, "ds", mp::Kind::full, "DualSense Wireless Controller"};
    test::require(pin.added(ds, true, 5000) == 2, "pinned pad gone: still no other pad on P1");
}

// ---- guest side
#ifndef MAC_PLAYERS_PURE
constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kDataSize = 0x40000;
constexpr uint32_t kImportBase = 0xC0001000;
constexpr uint32_t kCb0 = 0x02000010;
constexpr uint32_t kCb1 = 0x02000014;
constexpr uint32_t kInfoCb = 0x02000018;
constexpr uint32_t kStatus = kData + 0x1000;
constexpr uint32_t kErr = kData + 0x2000;
constexpr uint32_t kType = kData + 0x2010;
constexpr uint32_t kInfo = kData + 0x2100;
constexpr uint32_t kVpad = kData + 0x3000;

struct Rig {
    nwii::runtime::ExecutionImage image;
    std::map<std::string, uint32_t> address;
    std::unique_ptr<nwii::runtime::Machine> machine;

    Rig() {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        image.memory.map(kReturn, 0x20, {true, false, true},
                         {reinterpret_cast<const uint8_t*>(
                              "\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"
                              "\x60\0\0\0\x60\0\0\0\x60\0\0\0\x60\0\0\0"),
                          0x20});
        image.memory.map(kData, kDataSize, {true, true, false});
        uint32_t next = kImportBase;
        for (const auto& [module, symbol] : std::vector<std::pair<std::string, std::string>>{
                 {"padscore", "KPADSetConnectCallback"}, {"padscore", "KPADReadEx"}, {"padscore", "KPADRead"},
                 {"padscore", "WPADProbe"}, {"padscore", "WPADDisconnect"}, {"padscore", "WPADGetInfoAsync"}, {"padscore", "WPADGetBatteryLevel"},
                 {"vpad", "VPADRead"}, {"coreinit", "OSExitThread"}}) {
            address[symbol] = next;
            image.imports.emplace(next, nwii::runtime::ImportTarget{module, symbol});
            next += 4;
        }
        machine = std::make_unique<nwii::runtime::Machine>(image);
    }
    void call(const std::string& name, std::array<uint32_t, 8> args = {}) {
        auto& cpu = machine->main_context();
        cpu.running = true;
        cpu.pc = address.at(name);
        cpu.lr = kReturn;
        for (size_t i = 0; i < args.size(); ++i) cpu.gpr[i + 3] = args[i];
        machine->run(1, 1);
    }
    uint32_t r3() { return machine->main_context().gpr[3]; }
    uint32_t rd(uint32_t a) { return image.memory.read32(a, 0); }
    uint8_t rd8(uint32_t a) { return image.memory.read8(a, 0); }
    void wait_ms() { machine->advance_idle_to(machine->current_time_ticks() + kp::kMinReadTicks); }
    void players(std::optional<VpadInput> p2, std::optional<VpadInput> p3 = std::nullopt) {
        machine->cafe_runtime().set_player_inputs({p2, p3, std::nullopt});
    }
    void tick() { call("VPADRead", {0, kVpad, 1, kErr}); }
    uint64_t queued(uint32_t cb) { return machine->cancel_pending_callbacks(cb); }
};

VpadInput pressed(uint32_t buttons, float lx = 0) {
    VpadInput in;
    in.buttons = buttons;
    in.sticks[0] = lx;
    return in;
}

void test_guest_two_players() {
    nwii::runtime::kpad_pro_set_mode_for_test(0);
    nwii::runtime::players_set_count_for_test(2);
    Rig rig;
    rig.call("WPADProbe", {0, kType});
    test::require(rig.r3() == 0xFFFFFFFFu, "no P2 controller yet: channel 0 empty");
    rig.call("KPADReadEx", {0, kStatus, 1, kErr});
    test::require(rig.r3() == 0 && rig.rd(kErr) == 0xFFFFFFFEu, "no P2: KPADReadEx no controller (-2)");
    rig.call("KPADSetConnectCallback", {0, kCb0});
    rig.tick();
    test::require(rig.queued(kCb0) == 0, "no controller: no connect callback");

    rig.players(pressed(nwii::runtime::vpad_button::a, 0.5f));
    rig.machine->cafe_runtime().set_vpad_buttons(nwii::runtime::vpad_button::b);
    rig.tick();
    test::require(rig.queued(kCb0) == 1, "P2 plugs in: channel 0's callback hears it on the next read");
    test::require(rig.r3() == 1 && rig.rd(kVpad) == nwii::runtime::vpad_button::b,
                  "the GamePad (P1) keeps its own input; P2's A does not leak into it");
    rig.tick();
    test::require(rig.queued(kCb0) == 0, "told once");
    rig.call("WPADProbe", {0, kType});
    test::require(rig.r3() == 0 && rig.rd(kType) == kp::kDeviceUrcc, "WPADProbe: a Pro Controller (URCC) on 0");
    rig.call("KPADReadEx", {0, kStatus, 1, kErr});
    test::require(rig.r3() == 1 && rig.rd(kErr) == 0 && rig.rd8(kStatus + 0x5C) == kp::kDeviceUrcc &&
                      rig.rd(kStatus + 0x60) == kp::button::a && rig.rd(kStatus + 0x64) == kp::button::a &&
                      rig.rd(kStatus + 0x6C) == 0x3F000000u,
                  "KPADReadEx channel 0 = P2: Pro hold / trigger A, left stick 0.5");
    rig.call("KPADReadEx", {0, kStatus, 1, kErr});
    test::require(rig.r3() == 0 && rig.rd(kErr) == static_cast<uint32_t>(kp::kErrNoSampleData),
                  "second read within 1 ms: no sample (-1), still connected");
    rig.wait_ms();
    rig.call("KPADRead", {0, kStatus, 1});
    test::require(rig.r3() == 1 && rig.rd(kStatus + 0x64) == 0, "KPADRead works too; A held = no new trigger");
    rig.call("KPADReadEx", {1, kStatus, 1, kErr});
    test::require(rig.r3() == 0 && rig.rd(kErr) == 0xFFFFFFFEu, "NWIIU_PLAYERS=2: channel 1 is never connected");
    rig.players(std::nullopt, pressed(nwii::runtime::vpad_button::a));
    rig.call("WPADProbe", {1, kType});
    test::require(rig.r3() == 0xFFFFFFFFu, "NWIIU_PLAYERS=2: a P3 sample is ignored");

    rig.players(std::nullopt);
    rig.tick();
    test::require(rig.queued(kCb0) == 1, "P2 unplugged: the callback hears the disconnect");
    rig.call("WPADProbe", {0, kType});
    test::require(rig.r3() == 0xFFFFFFFFu, "and WPADProbe says no controller");
    rig.players(pressed(0));
    rig.call("KPADReadEx", {0, kStatus, 1, kErr});  // KPAD reads tick too
    test::require(rig.queued(kCb0) == 1, "back again: told on the next KPAD read");

    // the game drops the controller (WPADDisconnect): until a button on it
    rig.call("WPADDisconnect", {0});
    rig.tick();
    test::require(rig.queued(kCb0) == 1, "WPADDisconnect: the callback hears the disconnect");
    rig.wait_ms();
    rig.call("KPADReadEx", {0, kStatus, 1, kErr});
    test::require(rig.r3() == 0 && rig.rd(kErr) == 0xFFFFFFFEu, "dropped: no controller");
    rig.call("WPADProbe", {0, kType});
    test::require(rig.r3() == 0xFFFFFFFFu, "dropped: WPADProbe says no controller too");
    rig.tick();
    test::require(rig.queued(kCb0) == 0, "no button: stays dropped");
    rig.players(pressed(nwii::runtime::vpad_button::plus));
    rig.tick();
    test::require(rig.queued(kCb0) == 1, "a button on it reconnects it (connect callback)");
    rig.wait_ms();
    rig.call("KPADReadEx", {0, kStatus, 1, kErr});
    test::require(rig.r3() == 1 && rig.rd(kStatus + 0x60) == kp::button::plus, "and it reads again");

    // a callback registered later still hears the connected P2 once
    rig.call("KPADSetConnectCallback", {0, kCb1});
    test::require(rig.r3() == kCb0, "KPADSetConnectCallback returns the previous callback");
    test::require(rig.queued(kCb1) == 0, "not inside the registration call");
    rig.tick();
    test::require(rig.queued(kCb1) == 1 && rig.queued(kCb0) == 0, "the new callback hears P2 on the next read");

    rig.call("KPADSetConnectCallback", {0, kCb1});
    rig.tick();
    test::require(rig.queued(kCb1) == 0, "the same callback registered again: not told again");
    // savestate load: the game's view is unknown -> told the current state, also a disconnect
    rig.machine->cafe_runtime().padscore().players_state_loaded();
    rig.tick();
    test::require(rig.queued(kCb1) == 1, "after a state load: P2 (still there) is told again");
    rig.machine->cafe_runtime().padscore().players_state_loaded();
    rig.players(std::nullopt);
    rig.tick();
    test::require(rig.queued(kCb1) == 1, "after a state load with P2 gone: the disconnect is told");
    rig.tick();
    test::require(rig.queued(kCb1) == 0, "once");
    rig.players(pressed(0));
    rig.tick();
    test::require(rig.queued(kCb1) == 1, "P2 back");
    rig.call("WPADGetBatteryLevel", {0});
    test::require(rig.r3() == 4, "WPADGetBatteryLevel: full for P2");
    rig.call("WPADGetBatteryLevel", {1});
    test::require(rig.r3() == 0, "empty channel: 0 as before");

    // WPADGetInfoAsync
    rig.call("WPADGetInfoAsync", {0, kInfo, kInfoCb});
    test::require(rig.r3() == 0 && rig.rd8(kInfo + 0x14) == 4 && rig.rd8(kInfo + 0x0D) == 0 && rig.queued(kInfoCb) == 1,
                  "WPADGetInfoAsync on P2: batteryLevel (0x14) full, lowBattery (0x0D) false, callback queued");
    rig.call("WPADGetInfoAsync", {1, kInfo, kInfoCb});
    test::require(rig.r3() == 0xFFFFFFFFu && rig.queued(kInfoCb) == 0, "empty channel: no controller, no callback");
    nwii::runtime::players_set_count_for_test(0);
    nwii::runtime::kpad_pro_set_mode_for_test(-1);
}

void test_guest_four_players() {
    nwii::runtime::kpad_pro_set_mode_for_test(0);
    nwii::runtime::players_set_count_for_test(4);
    Rig rig;
    rig.machine->cafe_runtime().set_player_inputs(
        {pressed(nwii::runtime::vpad_button::a), pressed(nwii::runtime::vpad_button::b),
         pressed(nwii::runtime::vpad_button::x)});
    const uint32_t want[] = {kp::button::a, kp::button::b, kp::button::x};
    for (uint32_t chan = 0; chan < 3; ++chan) {
        rig.call("KPADReadEx", {chan, kStatus, 1, kErr});
        test::require(rig.r3() == 1 && rig.rd(kStatus + 0x60) == want[chan], "players 2-4 on channels 0-2, own input");
    }
    rig.call("KPADReadEx", {3, kStatus, 1, kErr});
    test::require(rig.r3() == 0 && rig.rd(kErr) == 0xFFFFFFFEu, "channel 3: never (the GamePad is player 1)");
    rig.tick();
    test::require(rig.queued(0) == 0, "no callback registered: nothing is queued (the change waits)");
    rig.call("KPADSetConnectCallback", {1, kCb1});
    rig.tick();
    test::require(rig.queued(kCb1) == 1, "a callback registered later hears player 3 once");
    nwii::runtime::players_set_count_for_test(0);
    nwii::runtime::kpad_pro_set_mode_for_test(-1);
}

void test_guest_one_player_unchanged() {
    nwii::runtime::kpad_pro_set_mode_for_test(0);
    nwii::runtime::players_set_count_for_test(1);
    Rig rig;
    rig.players(pressed(nwii::runtime::vpad_button::a));
    rig.call("KPADSetConnectCallback", {0, kCb0});
    rig.tick();
    test::require(rig.queued(kCb0) == 0, "NWIIU_PLAYERS=1: no connect callback");
    rig.call("WPADProbe", {0, kType});
    test::require(rig.r3() == 0xFFFFFFFFu && rig.rd(kType) == 0xFF, "NWIIU_PLAYERS=1: channel 0 empty as before");
    rig.call("KPADReadEx", {0, kStatus, 1, kErr});
    test::require(rig.r3() == 0 && rig.rd(kErr) == 0xFFFFFFFEu, "NWIIU_PLAYERS=1: KPADReadEx -2 as before");
    rig.call("WPADGetInfoAsync", {0, kInfo, kInfoCb});
    test::require(rig.r3() == 0xFFFFFFFFu && rig.queued(kInfoCb) == 0, "NWIIU_PLAYERS=1: no info");
    nwii::runtime::players_set_count_for_test(0);
    nwii::runtime::kpad_pro_set_mode_for_test(-1);
}

void test_guest_pro_mode_players() {
    nwii::runtime::kpad_pro_set_mode_for_test(static_cast<int>(kp::Mode::pro));
    nwii::runtime::players_set_count_for_test(4);
    Rig rig;
    rig.machine->cafe_runtime().set_vpad_buttons(nwii::runtime::vpad_button::x);
    rig.players(pressed(nwii::runtime::vpad_button::y));
    rig.call("KPADReadEx", {0, kStatus, 1, kErr});
    test::require(rig.r3() == 1 && rig.rd(kStatus + 0x60) == kp::button::x,
                  "NWIIU_KPAD_PRO: channel 0 stays player 1 (host pad)");
    rig.wait_ms();
    rig.call("KPADReadEx", {1, kStatus, 1, kErr});
    test::require(rig.r3() == 1 && rig.rd(kStatus + 0x60) == kp::button::y, "and player 2 is channel 1");
    rig.call("KPADReadEx", {2, kStatus, 1, kErr});
    test::require(rig.r3() == 0 && rig.rd(kErr) == 0xFFFFFFFEu, "no P3 controller: channel 2 empty");
    nwii::runtime::players_set_count_for_test(0);
    nwii::runtime::kpad_pro_set_mode_for_test(-1);
}
#endif  // MAC_PLAYERS_PURE
}  // namespace

int main() {
    test_parse_and_channels();
    test_assigner_rules();
    test_synth_script();
    test_glue_fake_sdl();
    test_playtest_xbox_duplicate_and_flap();
    test_hold_and_pin();
    test_review_alias_cases();
#ifndef MAC_PLAYERS_PURE
    test_guest_two_players();
    test_guest_four_players();
    test_guest_one_player_unchanged();
    test_guest_pro_mode_players();
#endif
    return 0;
}
