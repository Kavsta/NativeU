#pragma once

// macyoshi2p (2026-12-30): host controllers -> up to 4 Wii U players on the Mac
// (SDL) path, automatically, no set-up screen. The same rules as the Switch
// core nxplayers.h (swhd-base / NativeU nxinput-1230), for SDL devices:
//  - players in connection order with stable slots: a controller that leaves
//    keeps its slot; the same controller (key = serial / GUID + path, same
//    kind) coming back takes it again; player 1 is never left empty for a
//    newcomer; otherwise the lowest slot never used, then the lowest free one;
//    with every slot taken a newcomer waits and gets the next slot that frees.
//  - the keyboard always drives player 1 (fallback; SdlInputControls::read).
//  - Joy-Cons: SDL's own HIDAPI Switch driver. A pair is combined into one
//    full controller (SDL default); NWIIU_JOYCON_SPLIT=1 makes each Joy-Con
//    its own player. A single Joy-Con is read sideways (SDL default, its
//    VERTICAL_JOY_CONS hint off). Pro Controller / DualSense / Xbox = full pads.
// Guest side (cafe_padscore.cpp): player 1 stays the GamePad (VPAD); players
// 2-4 are Wii U Pro Controllers on KPAD / WPAD channels 0-2 (GamePad mode: a
// Wii U with a GamePad and one Pro Controller has it on channel 0), with
// connect callbacks on hot-plug. With NWIIU_KPAD_PRO on, channel 0 stays
// player 1 and players 2-4 are channels 1-3.
// Words: NWIIU_PLAYERS=1..4 (default 1 = the old single-controller path),
// NWIIU_JOYCON_SPLIT, NWIIU_P2_SYNTH=1..3 + NWIIU_P2_SYNTH_START_S (dev / smoke:
// scripted Pro Controllers as players 2.. (1..3 of them, one a second from the
// start time): walk right / left 1.8 s, A every 1 s; each later one 1.2 s later
// in its script, so the players move apart).
// Everything here is pure (no SDL, no guest memory); the SDL backend lives in
// sdl_input_controls.h, tests drive Players<> with a fake backend.

#include "runtime/vpad_input.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace nwii::runtime::mac_players {

inline constexpr int kMaxPlayers = 4;
inline constexpr int kChannels = 4;
// The scripted players' device ids (SDL joystick ids are small counters): kSynthId + 0..kMaxPlayers-2.
inline constexpr uint32_t kSynthId = 0x7FFFFFF0u;
inline bool is_synth(uint32_t id) { return id >= kSynthId && id < kSynthId + kMaxPlayers - 1; }

enum class Kind : uint8_t { full, joycon_left, joycon_right, joycon_pair };

inline bool is_joycon(Kind kind) { return kind != Kind::full; }

inline const char* kind_name(Kind kind) {
    switch (kind) {
        case Kind::joycon_left: return "single Joy-Con (L), sideways";
        case Kind::joycon_right: return "single Joy-Con (R), sideways";
        case Kind::joycon_pair: return "Joy-Con pair";
        default: return "full controller";
    }
}

struct DeviceInfo {
    uint32_t id{};
    std::string key;   // stable identity across reconnects
    Kind kind{Kind::full};
    std::string name;
    // USB vendor << 16 | product (0 = unknown) and the SDL driver that reports
    // it (GUID byte 14: 'h' HIDAPI, 'm' MFi / GameController framework, ...).
    // The same pad seen by two drivers at once is ONE player (playtest 12-30:
    // a virtual Xbox pad showed up twice, as P1 and P3).
    uint32_t vidpid{};
    char backend{};
};

inline bool same_pad_other_driver(const DeviceInfo& a, const DeviceInfo& b) {
    return a.vidpid != 0 && a.vidpid == b.vidpid && a.backend != b.backend && a.id != b.id;
}

inline std::string lower(std::string text) {
    for (char& c : text) c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    return text;
}

// NWIIU_PLAYERS: 1..4, anything else = 1.
inline int players_from(const char* value) {
    if (value == nullptr || value[0] < '1' || value[0] > '9' || value[1] != '\0') return 1;
    const int n = value[0] - '0';
    return n > kMaxPlayers ? kMaxPlayers : n;
}

// Host player (0 = player 1) of a KPAD / WPAD channel, -1 = none. GamePad mode:
// channel c = player c + 1; Pro mode (NWIIU_KPAD_PRO): channel c = player c.
inline int player_of_channel(uint32_t chan, bool pro_mode, int players) {
    if (chan >= static_cast<uint32_t>(kChannels)) return -1;
    const int p = pro_mode ? static_cast<int>(chan) : static_cast<int>(chan) + 1;
    return p < players ? p : -1;
}

// What a connect callback must be told (KPAD reasons): connected 0, gone -1.
inline constexpr int32_t kConnected = 0;
inline constexpr int32_t kDisconnected = -1;

struct Notifier {
    std::array<bool, kChannels> reported{};  // what the game was last told
    std::array<bool, kChannels> unknown{};   // after a state load: tell the state, whatever it is
    bool force(uint32_t chan, bool connected, int32_t* reason) {
        if (chan >= static_cast<uint32_t>(kChannels)) return false;
        unknown[chan] = false;
        reported[chan] = connected;
        *reason = connected ? kConnected : kDisconnected;
        return true;
    }
    bool change(uint32_t chan, bool connected, int32_t* reason) {
        if (chan >= static_cast<uint32_t>(kChannels) || reported[chan] == connected) return false;
        reported[chan] = connected;
        *reason = connected ? kConnected : kDisconnected;
        return true;
    }
};

class Assigner {
public:
    struct Slot {
        uint32_t id{};
        std::string key;
        Kind kind{Kind::full};
        bool used{};
        bool live{};
        uint64_t left_ms{};  // when its device went
    };
    // A Joy-Con slot whose device went this recently is taken by the next
    // Joy-Con style newcomer (SDL swaps a pair <-> two singles as new devices).
    static constexpr uint64_t kJoyconSwapMs = 1500;
    // A slot whose device just went is held this long for its return (a pad
    // that flaps, a driver that re-enumerates): newcomers go elsewhere first,
    // and player 1 is not refilled by a newcomer meanwhile.
    static constexpr uint64_t kHoldMs = 2000;

    // NWIIU_P1_PAD=<name substring>: that pad is player 1; other pads never
    // take player 1 (the keyboard drives it until the pinned pad is there).
    void set_p1_pin(const char* pin) { pin_ = pin ? lower(pin) : std::string(); }

    explicit Assigner(int max_players)
        : max_(max_players < 1 ? 1 : (max_players > kMaxPlayers ? kMaxPlayers : max_players)) {}

    int max_players() const { return max_; }

    // A device arrived: its slot, or -1 (every slot taken: it waits).
    // allow_p1 false: never player 1 (the scripted player 2 on a machine with
    // no physical pad: player 1 stays the keyboard).
    int added(const DeviceInfo& device, bool allow_p1 = true, uint64_t now_ms = 0) {
        if (const int s = live_slot_of(device.id); s >= 0) return s;
        for (const auto& w : waiting_) {
            if (w.id == device.id) return -1;
        }
        if (!pin_.empty()) {
            const bool pinned = lower(device.name).find(pin_) != std::string::npos;
            if (pinned && allow_p1 && !slots_[0].live) {
                bind(0, device);
                return 0;
            }
            if (!pinned) allow_p1 = false;
        }
        // the same controller returns to its own slot
        for (int s = 0; s < max_; ++s) {
            const Slot& slot = slots_[s];
            if (slot.used && !slot.live && !device.key.empty() && slot.key == device.key &&
                slot.kind == device.kind) {
                bind(s, device);
                return s;
            }
        }
        // a Joy-Con pair joined / split by SDL: the new device takes the slot its
        // Joy-Cons just left (lowest such slot)
        if (is_joycon(device.kind)) {
            for (int j = 0; j < max_; ++j) {
                const Slot& slot = slots_[j];
                if (slot.used && !slot.live && is_joycon(slot.kind) && now_ms >= slot.left_ms &&
                    now_ms - slot.left_ms <= kJoyconSwapMs && (allow_p1 || j > 0)) {
                    bind(j, device);
                    return j;
                }
            }
        }
        const int s = newcomer_slot(allow_p1, now_ms);
        if (s < 0) {
            waiting_.push_back(device);
            return -1;
        }
        bind(s, device);
        return s;
    }

    // A device left: the slot it held (kept for its return), or -1.
    int removed(uint32_t id, uint64_t now_ms = 0) {
        for (size_t i = 0; i < waiting_.size(); ++i) {
            if (waiting_[i].id == id) {
                waiting_.erase(waiting_.begin() + static_cast<long>(i));
                return -1;
            }
        }
        const int s = live_slot_of(id);
        if (s >= 0) {
            slots_[s].live = false;
            slots_[s].left_ms = now_ms;
        }
        return s;
    }

    // After a removal: the first waiting device takes a free slot. Returns the
    // slot (and *device) or -1.
    int promote(DeviceInfo* device, uint64_t now_ms = 0) {
        if (waiting_.empty()) return -1;
        const bool allow_p1 = pin_.empty() || lower(waiting_.front().name).find(pin_) != std::string::npos;
        const int s = newcomer_slot(allow_p1, now_ms);
        if (s < 0) return -1;
        *device = waiting_.front();
        waiting_.erase(waiting_.begin());
        bind(s, *device);
        return s;
    }

    // The same pad through another driver takes over slot s (its first
    // device went, the alias is still there).
    void take_over(int s, const DeviceInfo& device) { bind(s, device); }

    // Device of a live slot, 0 = none.
    uint32_t device(int slot) const {
        return slot >= 0 && slot < max_ && slots_[slot].live ? slots_[slot].id : 0;
    }
    bool live(int slot) const { return slot >= 0 && slot < max_ && slots_[slot].live; }
    const Slot& slot(int s) const { return slots_[s]; }
    size_t waiting() const { return waiting_.size(); }
    const std::vector<DeviceInfo>& waiting_devices() const { return waiting_; }

private:
    int live_slot_of(uint32_t id) const {
        for (int s = 0; s < max_; ++s) {
            if (slots_[s].live && slots_[s].id == id) return s;
        }
        return -1;
    }
    bool held(int s, uint64_t now_ms) const {
        const Slot& slot = slots_[s];
        return slot.used && !slot.live && now_ms >= slot.left_ms && now_ms - slot.left_ms < kHoldMs;
    }
    int newcomer_slot(bool allow_p1, uint64_t now_ms) const {
        // player 1 is never left empty (unless its own pad just went: held)
        if (allow_p1 && !slots_[0].live && !held(0, now_ms)) return 0;
        for (int s = 1; s < max_; ++s) {
            if (!slots_[s].used) return s;
        }
        for (int s = 1; s < max_; ++s) {
            if (!slots_[s].live && !held(s, now_ms)) return s;
        }
        for (int s = 1; s < max_; ++s) {
            if (!slots_[s].live) return s;
        }
        if (allow_p1 && !slots_[0].live && !held(0, now_ms)) return 0;
        return -1;  // wait (P1 held for its own pad: tick() places it once the hold is over)
    }
    void bind(int s, const DeviceInfo& device) {
        Slot& slot = slots_[s];
        slot.id = device.id;
        slot.key = device.key;
        slot.kind = device.kind;
        slot.used = true;
        slot.live = true;
    }

    int max_;
    std::string pin_;
    std::array<Slot, kMaxPlayers> slots_{};
    std::vector<DeviceInfo> waiting_;
};

// The scripted player (NWIIU_P2_SYNTH): walk right 1.8 s, left 1.8 s, A held
// 150 ms at the start of every second (Co-op join / jump).
// input-lib2: scripted player `index` (0 = the first) runs the same script 1.2 s per index later.
inline VpadInput synth_input(uint64_t ms_since_start, int index = 0) {
    VpadInput in;
    const uint64_t t = ms_since_start + static_cast<uint64_t>(index < 0 ? 0 : index) * 1200u;
    const uint64_t phase = t % 3600;
    in.sticks[0] = phase < 1800 ? 1.0f : -1.0f;
    if (t % 1000 < 150) in.buttons |= vpad_button::a;
    return in;
}

// Glue over a host backend (SDL in the app, a fake in tests):
//   std::vector<uint32_t> list();          devices present now, connection order
//   DeviceInfo info(uint32_t id);
//   void* open(uint32_t id);  void close(void*);
//   VpadInput read(void*);                 the device through the bindings
//   void set_player(void*, int slot);      player LEDs (0 = P1)
//   bool present(uint32_t id);             still connected (an ADDED event can arrive late)
//   void log(const char* line);
// Player 1 (slot 0) is not opened here: the P1 controller (SdlController)
// follows p1_device(). Players 2-4 are opened and read here.
template <class Backend>
class Players {
public:
    Players(Backend& backend, int max_players, const char* p1_pin = nullptr)
        : backend_(backend), assigner_(max_players) {
        assigner_.set_p1_pin(p1_pin);
    }
    ~Players() {
        for (auto& h : handles_) {
            if (h != nullptr) backend_.close(h);
            h = nullptr;
        }
    }
    Players(const Players&) = delete;
    Players& operator=(const Players&) = delete;

    // synth_start_ms: when the first scripted player plugs in (host ms); <0 = none. synth_count: how many
    // (1..max-1; each next one a second later).
    void start(uint64_t now_ms, int64_t synth_start_ms = -1, int synth_count = 1) {
        synth_at_ = synth_start_ms;
        synth_count_ = synth_count < 1 ? 1 : (synth_count > kMaxPlayers - 1 ? kMaxPlayers - 1 : synth_count);
        now_ms_ = now_ms;
        for (uint32_t id : backend_.list()) on_added(id);
    }

    // Idempotent: SDL also sends ADDED for the devices start() already saw.
    void on_added(uint32_t id, uint64_t now_ms) {
        now_ms_ = now_ms;
        on_added(id);
    }
    void on_removed(uint32_t id, uint64_t now_ms) {
        now_ms_ = now_ms;
        on_removed(id);
    }
    void on_added(uint32_t id) {
        for (int s = 0; s < assigner_.max_players(); ++s) {
            if (assigner_.device(s) == id) return;
        }
        for (const auto& a : aliases_) {
            if (a.device.id == id) return;
        }
        if (!backend_.present(id)) return;  // gone again before we saw it (flapping)
        const DeviceInfo device = backend_.info(id);
        // the same pad through a second driver: one player, not two
        // (a playing pad, or one waiting for a slot)
        uint32_t primary = 0;
        int primary_slot = -1;
        for (int s = 0; s < assigner_.max_players() && primary == 0; ++s) {
            if (assigner_.live(s) && same_pad_other_driver(info_[s], device) && !has_alias(info_[s].id, device.backend)) {
                primary = info_[s].id;
                primary_slot = s;
            }
        }
        for (const auto& w : assigner_.waiting_devices()) {
            if (primary == 0 && same_pad_other_driver(w, device) && !has_alias(w.id, device.backend)) primary = w.id;
        }
        if (primary != 0) {
            aliases_.push_back({device, primary});
            char line[256];
            std::snprintf(line, sizeof line, "[players] %s (driver %c): the same pad as %s%d (driver %c), not a new player",
                          device.name.c_str(), device.backend ? device.backend : '?',
                          primary_slot >= 0 ? "P" : "waiting id ", primary_slot >= 0 ? primary_slot + 1 : int(primary),
                          primary_slot >= 0 && info_[primary_slot].backend ? info_[primary_slot].backend : '?');
            backend_.log(line);
            return;
        }
        const size_t waiting = assigner_.waiting();
        const int s = assigner_.added(device, true, now_ms_);
        if (s < 0 && assigner_.waiting() == waiting) return;  // already waiting
        place(device, s);
    }

    void on_removed(uint32_t id) {
        for (size_t i = 0; i < aliases_.size(); ++i) {
            if (aliases_[i].device.id == id) {
                aliases_.erase(aliases_.begin() + static_cast<long>(i));
                return;  // its pad's other driver still holds the player
            }
        }
        // a player's device went but the same pad is still there through the
        // other driver: that one takes over, the game sees no change
        for (int slot = 0; slot < assigner_.max_players(); ++slot) {
            if (assigner_.device(slot) != id) continue;
            for (size_t i = 0; i < aliases_.size(); ++i) {
                if (aliases_[i].primary != id) continue;
                const DeviceInfo alias = aliases_[i].device;
                aliases_.erase(aliases_.begin() + static_cast<long>(i));
                for (auto& a : aliases_) {
                    if (a.primary == id) a.primary = alias.id;  // the rest follow the new device
                }
                if (handles_[slot] != nullptr) backend_.close(handles_[slot]);
                handles_[slot] = nullptr;
                DeviceInfo keep = alias;
                keep.key = info_[slot].key;  // the pad's identity (with its serial) stays the slot's key
                assigner_.take_over(slot, keep);
                place(keep, slot);
                return;
            }
        }
        const int s = assigner_.removed(id, now_ms_);
        if (s >= 0) {
            if (handles_[s] != nullptr) backend_.close(handles_[s]);
            handles_[s] = nullptr;
            char line[128];
            std::snprintf(line, sizeof line, "[players] P%d: disconnected (slot kept)", s + 1);
            backend_.log(line);
        }
        // aliases of a device that is gone (e.g. a waiting one) become pads of their own
        std::vector<DeviceInfo> orphans;
        for (size_t i = 0; i < aliases_.size();) {
            if (aliases_[i].primary == id) {
                orphans.push_back(aliases_[i].device);
                aliases_.erase(aliases_.begin() + static_cast<long>(i));
            } else {
                ++i;
            }
        }
        for (const auto& o : orphans) on_added(o.id);
        promote_waiting();
    }

    // Once per host frame: the scripted player plugs in at its time.
    void tick(uint64_t now_ms) {
        now_ms_ = now_ms;
        while (synth_at_ >= 0 && synth_added_ < synth_count_ &&
               now_ms >= static_cast<uint64_t>(synth_at_) + static_cast<uint64_t>(synth_added_) * 1000u) {
            const int i = synth_added_++;
            DeviceInfo synth{kSynthId + static_cast<uint32_t>(i), i == 0 ? "synth" : "synth" + std::to_string(i + 1),
                             Kind::full, "scripted player (NWIIU_P2_SYNTH)"};
            const int s = assigner_.added(synth, false, now_ms_);
            place(synth, s);
        }
        promote_waiting();  // a held slot (2 s) freed for a waiting pad
    }

    // Player p (1..3 = players 2..4): false = no controller.
    bool read(int p, VpadInput& out) {
        if (p < 1 || p >= assigner_.max_players() || !assigner_.live(p)) return false;
        if (const uint32_t id = assigner_.device(p); is_synth(id)) {
            const int i = static_cast<int>(id - kSynthId);
            const uint64_t at = static_cast<uint64_t>(synth_at_) + static_cast<uint64_t>(i) * 1000u;
            out = synth_input(now_ms_ >= at ? now_ms_ - at : 0, i);
            return true;
        }
        out = handles_[p] != nullptr ? backend_.read(handles_[p]) : VpadInput{};
        return true;
    }

    uint32_t p1_device() const {
        const uint32_t id = assigner_.device(0);
        return is_synth(id) ? 0 : id;
    }
    const Assigner& assigner() const { return assigner_; }
    size_t aliases() const { return aliases_.size(); }

private:
    struct Alias {
        DeviceInfo device;
        uint32_t primary;  // the device id of the same pad that plays
    };
    bool has_alias(uint32_t primary, char backend) const {
        for (const auto& a : aliases_) {
            if (a.primary == primary && a.device.backend == backend) return true;
        }
        return false;
    }
    void promote_waiting() {
        DeviceInfo next;
        while (assigner_.waiting() != 0) {
            const int p = assigner_.promote(&next, now_ms_);
            if (p < 0) break;
            place(next, p);
        }
    }
    void place(const DeviceInfo& device, int s) {
        char line[256];
        if (s >= 0) info_[s] = device;
        if (s < 0) {
            std::snprintf(line, sizeof line, "[players] %s: waiting (all %d players taken)",
                          device.name.c_str(), assigner_.max_players());
            backend_.log(line);
            return;
        }
        if (s >= 1 && !is_synth(device.id) && handles_[s] == nullptr) {
            handles_[s] = backend_.open(device.id);
        }
        if (s >= 1 && handles_[s] != nullptr) backend_.set_player(handles_[s], s);  // the pad's player lights
        std::snprintf(line, sizeof line, "[players] P%d: %s, %s%s", s + 1, device.name.c_str(),
                      kind_name(device.kind), s == 0 ? " (GamePad)" : " (Wii U Pro Controller)");
        backend_.log(line);
    }

    Backend& backend_;
    Assigner assigner_;
    std::array<void*, kMaxPlayers> handles_{};
    std::array<DeviceInfo, kMaxPlayers> info_{};
    std::vector<Alias> aliases_;  // second-driver views of pads already playing / waiting
    int64_t synth_at_{-1};
    int synth_added_{};
    int synth_count_{1};
    uint64_t now_ms_{};
};

}  // namespace nwii::runtime::mac_players
