#pragma once

// nx30 (2026-12-23): run a title in its OWN lower-rate frame mode everywhere, at full game speed.
//
//   NWIIU_NX_TARGET_FPS=30|20   default off (unset / 0 / 60). Any platform; meant for the Switch handheld.
//   NWIIU_FRAME_PIN_<fps>="ADDR:OLD>NEW;ADDR:OLD>NEW;..."   title row (env profile / env.txt), 32-bit words.
//
// Some engines carry a frame mode in data: a mode index, fps, 1/fps and a per-frame step (60/fps) that the game
// logic reads every frame, plus a GX2 swap interval to match (Yoshi's Woolly World: setFrameMode 0x02BD98FC, the
// world map runs mode 1 = 30 fps with step 2.0, levels mode 0 = 60 fps). Forcing only the swap interval runs the
// 60-fps step at 30 flips/s = slow motion; forcing the mode makes every frame advance twice the game time, so the
// game keeps real-time speed while host and guest do half the frames.
//
// The pin row lists those words as they read in the 60-fps mode (OLD) and in the target mode (NEW). At every GX2
// swap, before pacing: if EVERY word reads OLD or NEW, the OLD ones are rewritten to NEW (all-or-nothing). Any other
// value (not initialised yet, a third mode the game chose, another game version) leaves the swap untouched, and
// the swap interval stays the game's. While the words read NEW ("pinned"), the swap interval has the floor
// 60/fps (GX2SetSwapInterval(1) -> 2), so the flip rate and the game step agree. Without a pin row the word does
// nothing (an interval floor alone would be slow motion).
//
// Window: a mode switch the game makes mid-frame runs the rest of that frame with its own values; the next swap
// pins again (one frame at the 60-fps step).
//
// nxcadence: NWIIU_NX_CADENCE=auto|20|15 (default off; wins over NWIIU_NX_TARGET_FPS). The present interval
// N = 2 / 3 / 4 vblanks (30 / 20 / 15 fps) is chosen from the measured busy time (frame wall minus pace sleep)
// with hysteresis, or fixed. N sets the interval floor and the pin row NWIIU_FRAME_PIN_30 / _20 / _15, so the
// game step matches the interval. N=4 without a _15 row keeps the 20 step; without a _20 row N stays 2.
//
// nxbounce (12-26): a row may carry extra groups after '|': "MODE WORDS | GROUP | GROUP". The first group (the frame
// mode) decides pinned / foreign exactly as before. Each extra group is its own all-or-nothing set, applied only on a
// swap where the mode group is pinned; an extra group with a foreign word is skipped (stats.extra_foreign) and never
// blocks the mode pin. Extra groups hold per-frame constants the game never scales with its mode (Yoshi: the
// player's BLOW_START_* launch speeds, which are filled from a param file and may read 0 before it loads).
//
// Pure logic (no GuestMemory, no env): tested by frame_target_test with a synthetic word store.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::frametarget {

// 0 = off. Accepts 30 and 20 (the rates with an integer vblank interval below 60); anything else is off.
inline uint32_t parse_target_fps(const char* text) {
    if (text == nullptr || *text == '\0') return 0;
    char* end = nullptr;
    const unsigned long v = std::strtoul(text, &end, 10);
    if (end == text || *end != '\0') return 0;
    return (v == 30 || v == 20) ? static_cast<uint32_t>(v) : 0;
}

// Vblank interval of a target rate on the 60 Hz grid (30 -> 2, 20 -> 3); 1 when off.
inline uint32_t interval_floor(uint32_t target_fps) {
    return target_fps == 0 ? 1u : 60u / target_fps;
}

// The interval the host paces with. 0 (immediate flip) is the game's choice and stays; otherwise max(guest, floor)
// while pinned.
inline uint32_t effective_interval(uint32_t guest_interval, uint32_t floor, bool pinned) {
    if (!pinned || guest_interval == 0) return guest_interval;
    return guest_interval < floor ? floor : guest_interval;
}

struct Word {
    uint32_t address = 0;
    uint32_t old_value = 0;
    uint32_t new_value = 0;
    uint32_t group = 0;  // 0 = frame-mode words; 1.. = extra groups after '|'
};

namespace detail {
inline std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}
inline uint32_t hex32(std::string_view s, std::string_view row) {
    s = trim(s);
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s.remove_prefix(2);
    if (s.empty() || s.size() > 8) throw std::runtime_error("frame pin: bad hex in \"" + std::string(row) + "\"");
    uint32_t v = 0;
    for (char c : s) {
        uint32_t d;
        if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(c - 'A' + 10);
        else throw std::runtime_error("frame pin: bad hex in \"" + std::string(row) + "\"");
        v = (v << 4) | d;
    }
    return v;
}
}  // namespace detail

// "ADDR:OLD>NEW;..." (hex, optional 0x, ';' or ',' separated, spaces ignored; '|' starts an extra group). Throws
// std::runtime_error when malformed, a word is unaligned, OLD == NEW, an address repeats, or a group is empty.
inline std::vector<Word> parse_pin(std::string_view text) {
    std::vector<Word> out;
    uint32_t group = 0;
    size_t group_start = 0;
    while (!text.empty()) {
        const size_t cut = text.find_first_of(";,|");
        const bool new_group = cut != std::string_view::npos && text[cut] == '|';
        const std::string_view item = detail::trim(text.substr(0, cut));
        text = cut == std::string_view::npos ? std::string_view{} : text.substr(cut + 1);
        auto close_group = [&] {
            if (new_group) {
                if (out.size() == group_start) throw std::runtime_error("frame pin: empty group");
                ++group;
                group_start = out.size();
            }
        };
        if (item.empty()) {
            close_group();
            continue;
        }
        const size_t colon = item.find(':'), arrow = item.find('>');
        if (colon == std::string_view::npos || arrow == std::string_view::npos || arrow < colon)
            throw std::runtime_error("frame pin: want ADDR:OLD>NEW, got \"" + std::string(item) + "\"");
        Word w{detail::hex32(item.substr(0, colon), item),
               detail::hex32(item.substr(colon + 1, arrow - colon - 1), item),
               detail::hex32(item.substr(arrow + 1), item), group};
        if ((w.address & 3u) != 0) throw std::runtime_error("frame pin: unaligned word \"" + std::string(item) + "\"");
        if (w.old_value == w.new_value)
            throw std::runtime_error("frame pin: OLD == NEW in \"" + std::string(item) + "\"");
        for (const Word& o : out)
            if (o.address == w.address)
                throw std::runtime_error("frame pin: address repeats \"" + std::string(item) + "\"");
        out.push_back(w);
        close_group();
    }
    if (out.empty()) throw std::runtime_error("frame pin: empty row");
    if (out.size() == group_start && group > 0) throw std::runtime_error("frame pin: empty group");
    return out;
}

enum class Outcome : uint8_t {
    pinned,    // every word reads NEW now (some may just have been written)
    foreign,   // a word read neither OLD nor NEW (or was unreadable): nothing written
};

struct Stats {
    uint64_t swaps = 0;
    uint64_t pinned = 0;   // swaps that ended pinned
    uint64_t switched = 0; // swaps that had to rewrite at least one word (the game had switched to OLD)
    uint64_t writes = 0;   // words written
    uint64_t foreign = 0;
    uint64_t extra_writes = 0;   // words written by extra groups
    uint64_t extra_foreign = 0;  // extra-group checks skipped (a word read neither OLD nor NEW)
};

// Rows whose values are also acceptable for an address (the governor's loaded rows).
using KnownRows = std::vector<const std::vector<Word>*>;

inline bool known_value(const KnownRows& known, uint32_t address, uint32_t v) {
    for (const auto* row : known)
        for (const Word& w : *row)
            if (w.address == address && (v == w.old_value || v == w.new_value)) return true;
    return false;
}

// Read: bool(uint32_t address, uint32_t& value) (false = unreadable). Write: void(uint32_t address, uint32_t value).
template <class Read, class Write>
Outcome apply(const std::vector<Word>& words, Read&& read, Write&& write, Stats& stats,
              const KnownRows& known = {}) {
    ++stats.swaps;
    // check every word before writing any (all-or-nothing)
    uint64_t stale_mask = 0;
    for (size_t i = 0; i < words.size(); ++i) {
        if (words[i].group != 0) continue;
        uint32_t v = 0;
        if (!read(words[i].address, v) || (v != words[i].old_value && v != words[i].new_value &&
                                           !known_value(known, words[i].address, v))) {
            ++stats.foreign;
            return Outcome::foreign;
        }
        if (v != words[i].new_value && i < 64) stale_mask |= uint64_t{1} << i;
    }
    if (stale_mask != 0) {
        ++stats.switched;
        for (size_t i = 0; i < words.size() && i < 64; ++i)
            if (stale_mask & (uint64_t{1} << i)) {
                write(words[i].address, words[i].new_value);
                ++stats.writes;
            }
    }
    ++stats.pinned;
    // extra groups: each all-or-nothing on its own, only while the mode is pinned
    uint32_t max_group = 0;
    for (const Word& w : words) max_group = std::max(max_group, w.group);
    for (uint32_t g = 1; g <= max_group; ++g) {
        bool ok = true;
        for (const Word& w : words) {
            if (w.group != g) continue;
            uint32_t v = 0;
            if (!read(w.address, v) || (v != w.old_value && v != w.new_value && !known_value(known, w.address, v))) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            ++stats.extra_foreign;
            continue;
        }
        for (const Word& w : words) {
            if (w.group != g) continue;
            uint32_t v = 0;
            read(w.address, v);
            if (v != w.new_value) {
                write(w.address, w.new_value);
                ++stats.extra_writes;
            }
        }
    }
    return Outcome::pinned;
}

// Game-time pace: each swap advances the game by interval/60 s when the game's step matches its interval (true
// for a mode-driven engine in either mode). pace = game seconds / wall seconds (1.0 = real time).
struct Pace {
    double game_s = 0.0;
    void on_swap(uint32_t interval) { game_s += static_cast<double>(interval == 0 ? 1 : interval) / 60.0; }
    void on_step(double seconds) { game_s += seconds; }
    double pace(double wall_s) const { return wall_s > 0.0 ? game_s / wall_s : 0.0; }
};

// NWIIU_NX_CADENCE: mode 0 off, 1 auto, 2 fixed at interval n.
struct CadenceWord {
    int mode = 0;
    uint32_t n = 2;
};
inline CadenceWord parse_cadence(const char* text) {
    const std::string_view s = text == nullptr ? std::string_view{} : std::string_view{text};
    if (s == "auto") return {1, 2};
    if (s == "20") return {2, 3};
    if (s == "15") return {2, 4};
    return {};
}

// Interval governor. Slower by one step when 3 of the last 12 frames were busier than N vblanks - 1 ms; faster by
// one step after 180 frames in a row under (N-1) vblanks - 3 ms. At least 2 s between switches; frames over
// 250 ms (loads) are ignored. min == max = fixed.
class Cadence {
public:
    static constexpr double kVblankMs = 16.68335;
    Cadence() = default;
    Cadence(uint32_t min_n, uint32_t max_n, uint32_t start_n) : n_(start_n), min_(min_n), max_(max_n) {}
    uint32_t n() const { return n_; }
    // True when n() changed.
    bool on_frame(double busy_ms, double wall_ms) {
        if (wall_ms > 250.0) return false;
        since_ms_ += wall_ms;
        slow_ = ((slow_ << 1) | (busy_ms > n_ * kVblankMs - 1.0 ? 1u : 0u)) & 0xFFFu;
        fast_ = n_ > min_ && busy_ms < (n_ - 1) * kVblankMs - 3.0 ? fast_ + 1 : 0;
        if (since_ms_ < 2000.0) return false;
        unsigned slow = 0;
        for (uint32_t b = slow_; b != 0; b >>= 1) slow += b & 1u;
        if (slow >= 3 && n_ < max_)
            ++n_;
        else if (fast_ >= 180)
            --n_;
        else
            return false;
        slow_ = 0;
        fast_ = 0;
        since_ms_ = 0.0;
        return true;
    }

private:
    uint32_t n_ = 2, min_ = 2, max_ = 4;
    uint32_t slow_ = 0, fast_ = 0;
    double since_ms_ = 0.0;
};

// The "cadence:" line: how many flips landed on 2 / 3 / 4 / 5+ vblanks in a window, busy percentiles and pace.
class CadenceWindow {
public:
    void add(double wall_ms, double busy_ms, double game_s) {
        const long v = std::lround(wall_ms / Cadence::kVblankMs);
        ++flips_[v <= 2 ? 0 : v == 3 ? 1 : v == 4 ? 2 : 3];
        busy_.push_back(busy_ms);
        wall_s_ += wall_ms / 1000.0;
        game_s_ += game_s;
    }
    size_t frames() const { return busy_.size(); }
    // late_skip / up / down are counts inside the window ("up" = fps raised).
    std::string line(uint64_t swap, uint32_t n, uint64_t late_skip, uint64_t up, uint64_t down) const {
        std::vector<double> b = busy_;
        std::sort(b.begin(), b.end());
        const auto at = [&b](size_t pct) { return b.empty() ? 0.0 : b[(b.size() - 1) * pct / 100]; };
        char out[256];
        std::snprintf(out, sizeof out,
                      "cadence: swap=%llu N=%u flips@2=%llu @3=%llu @4=%llu @5+=%llu late_skip=%llu up=%llu "
                      "down=%llu busy_p50=%.1f busy_p95=%.1f pace=%.2f",
                      static_cast<unsigned long long>(swap), n, static_cast<unsigned long long>(flips_[0]),
                      static_cast<unsigned long long>(flips_[1]), static_cast<unsigned long long>(flips_[2]),
                      static_cast<unsigned long long>(flips_[3]), static_cast<unsigned long long>(late_skip),
                      static_cast<unsigned long long>(up), static_cast<unsigned long long>(down), at(50),
                      static_cast<double>(b.empty() ? 0.0 : b[(b.size() * 95 + 99) / 100 - 1]),
                      wall_s_ > 0.0 ? game_s_ / wall_s_ : 0.0);
        return out;
    }
    void reset() {
        busy_.clear();
        flips_[0] = flips_[1] = flips_[2] = flips_[3] = 0;
        wall_s_ = game_s_ = 0.0;
    }

private:
    std::vector<double> busy_;
    uint64_t flips_[4]{};
    double wall_s_ = 0.0, game_s_ = 0.0;
};

}  // namespace nwii::runtime::frametarget
