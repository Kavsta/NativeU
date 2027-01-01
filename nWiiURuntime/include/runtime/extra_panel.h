#pragma once

// Extra player panel (yoshi3p-ui 2026-12-31): a third panel on a game's
// two-panel "controller settings" screen, for the shadow player
// (runtime/shadow_player.h). Title-neutral: every address, offset and name
// comes from the spec; the defaults describe a Good-Feel task tree with NW4F
// layouts. Nothing of the game is shipped: the third panel is the game's own
// panel object, built by the game's own constructor at run time, then moved,
// scaled, tinted (a texture component swap) and retitled in guest memory.
//
//   NWIIU_SHADOW_PLAYERS=1       the 3-player gate (shadow_player.h)
//   NWIIU_EXTRA_PANEL=0          keeps the two-panel screen (default on with a spec)
//   NWIIU_EXTRA_PANEL_SPEC=...   the title's layout (set by its env profile):
//
//     root=102A55B4      pointer to the UI manager object; its first word is
//                        its task record, the screen and its panels are that
//                        record's children
//     screen=EnvPlayStyle      task name of the screen
//     panel=EnvPlayStyleInfo   task name of a panel
//     ctor=02A22F34      guest panel constructor (0, ctx, prio, index) -> panel
//     ctx_fn=02B379BC    guest ctx = ctx_fn([ctx_obj], ctx_arg), the
//     ctx_obj=1029AA20   constructor's second argument
//     claim_fn=02A22EC4  guest claim(panel, controller id): the panel now
//                        belongs to that controller
//     press_fn=0209BE00  guest press_fn(controller id, press_arg) & press_mask
//                        != 0 = the confirm button went down on it
//     ctx_args=6+7+7     optional: the screen modes a third panel is offered
//                        in and the ctx_arg of each (entry m = mode m, the
//                        same argument the game's own panels get in that
//                        mode). Without it only mode_is, with ctx_arg.
//     expect= expect_at= optional: the guest word at ctor + expect_at
//     tint=A+B           optional: window panes of the third panel whose
//                        textures get the component map `sel` (00020103 =
//                        green and blue swapped: a blue panel turns green)
//     tint1=A+B sel1=    optional: the same for the game's first / second
//     tint2=A+B sel2=    panel while the third panel is on offer (three
//                        panel colours of one's choice from the game's two:
//                        01000203 = red and green swapped, 02010003 = red
//                        and blue swapped); put back (00010203) with the
//                        two-panel layout
//     title=T_player_02  optional: text pane whose first character
//                        `title_from` becomes `title_to` ("Player 2" -> 3);
//                        the pane's byte at title_bits gets title_dirty set
//                        (the text box's "string changed" bit)
//     items=A+B          optional: the panes of the panel's cursor stops, in
//                        the order of its button list. The game keeps each
//                        stop's absolute position (panel position + the
//                        pane's offsets, unscaled) and puts the cursor there,
//                        so the stops are moved with the panel: stop = panel
//                        position + scale * pane offset. A cursor whose
//                        target sits on a stop that is moved goes with it
//                        (the game rewrites the stops now and then without
//                        touching the cursor: then the cursor stays), and
//                        the cursor's ring size (current and target, x y z)
//                        is scaled, with z as the "already scaled" mark
//     x2a= x2b=          panel x positions with two panels (decimal)
//     x3a= x3b= x3c=     and with three; scale= percent of the panel size
//     close_frames=0     frames the third panel plays its closing animation
//                        before it is destroyed (it must be gone before the
//                        screen frees the shared resources)
//   Layout defaults (hex offsets, each a key): screen state=24 (opening=1,
//   active=2), mode=38 (only mode_is=2, the co-op start), hold=34 (the
//   all-confirmed timer), panels=70 (two pointers); panel p_state=24
//   (p_open=1, p_close=2; +4 previous, +8 step, +C delay, +10 timer),
//   p_claim=38 (0 free, 1 claimed, 2 confirmed), p_dev=50 (byte), p_layout=70,
//   p_vt=20, p_dtor=C (destructor(panel, 3)), p_group=78 (button list:
//   g_items=5C first / +4 end of the stop pointers, a stop's position at
//   i_pos=38), p_cursor=7C (position at i_pos, target at c_target=F0, ring
//   size at c_size=104 and c_size_to=110); task record t_child=20,
//   t_next=1C, t_owner=24; layout l_pos=38, l_acc=58, l_lyt=4, l_group=7C,
//   l_root=C; pane n_kids=14, n_tr=1C, n_sc=34, n_name=80; window w_n=CD,
//   w_frames=D0, w_mat=D4, m_tex=C, tm_tex=18, tex_sel=84; text title_buf=A4,
//   title_bits=D0, title_dirty=20.
//
// Behaviour (one guest call per frame at most, from the title's pad read):
//   - The third panel exists only while the screen is open in an offered mode
//     (mode_is, or any mode of ctx_args: the co-op start and the screen opened
//     from a menu) and two extra controllers are connected (player 1 uses the
//     main pad), however they came: plugged before the screen or while it is up.
//     A controller unplugged: the panel goes and the two game panels return
//     to their own places.
//   - The game's rule stays: a confirm press claims the first free panel.
//     Once the game's two panels are claimed, a press on another connected
//     controller claims the third.
//   - While the third panel is claimed but not confirmed the screen's
//     all-confirmed timer is held at 0, so the game waits for player 3.
//   - The third panel shows the second player's settings (the shadow shares
//     that player's record); nothing it changes is stored.
//   - Closing: confirmed = player 3 joins; shown but not confirmed = declined
//     (the caller keeps the shadow away until the screen is used again).

#include "runtime/memory.h"

#include <bit>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::xpanel {

struct Spec {
    uint32_t root = 0, ctor = 0, ctx_fn = 0, ctx_obj = 0, claim_fn = 0, press_fn = 0;
    std::string screen, panel, title;
    std::vector<std::string> tint, tint1, tint2;
    uint32_t sel1 = 0x00010203, sel2 = 0x00010203;
    uint32_t state = 0x24, opening = 1, active = 2, mode = 0x38, mode_is = 2, hold = 0x34, panels = 0x70;
    uint32_t ctx_arg = 7, prio = 0x91, index = 1;
    uint32_t p_state = 0x24, p_open = 1, p_close = 2, p_claim = 0x38, p_dev = 0x50, p_layout = 0x70, p_vt = 0x20,
             p_dtor = 0xC;
    uint32_t press_arg = 1, press_mask = 0x20;
    uint32_t p_group = 0x78, g_items = 0x5C, i_pos = 0x38, p_cursor = 0x7C, c_target = 0xF0, c_size = 0x104,
             c_size_to = 0x110;
    std::vector<std::string> items;
    std::vector<uint32_t> ctx_args;  // [mode] = ctx arg; empty = mode_is + ctx_arg only
    uint32_t t_child = 0x20, t_next = 0x1C, t_owner = 0x24;
    uint32_t l_pos = 0x38, l_acc = 0x58, l_lyt = 4, l_group = 0x7C, l_root = 0xC;
    uint32_t n_kids = 0x14, n_tr = 0x1C, n_sc = 0x34, n_name = 0x80;
    uint32_t w_n = 0xCD, w_frames = 0xD0, w_mat = 0xD4, m_tex = 0xC, tm_tex = 0x18, tex_sel = 0x84, sel = 0x00020103;
    uint32_t title_buf = 0xA4, title_from = 0x32, title_to = 0x33, title_bits = 0xD0, title_dirty = 0x20;
    int32_t x2a = -296, x2b = 296, x3a = -416, x3b = 0, x3c = 416;
    uint32_t scale = 70, close_frames = 0;
    uint32_t expect = 0, expect_at = 0;
    bool has_expect = false;
};

// "k=v,k=v" (hex values; x*, scale and close_frames decimal; screen, panel,
// title and tint are names, tint a '+' list). Throws std::runtime_error
// naming the problem.
inline Spec parse_spec(std::string_view text) {
    Spec s;
    unsigned seen = 0;
    auto number = [](std::string_view key, std::string_view v, int base) -> long long {
        if (v.empty()) throw std::runtime_error("panel spec: empty value for " + std::string(key));
        std::string tmp(v);
        char* end = nullptr;
        const long long n = std::strtoll(tmp.c_str(), &end, base);
        if (end == nullptr || *end != '\0' || n > 0xFFFFFFFFll || n < -0x7FFFFFFFll)
            throw std::runtime_error("panel spec: bad value for " + std::string(key) + ": " + tmp);
        return n;
    };
    while (!text.empty()) {
        const size_t comma = text.find(',');
        std::string_view item = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
        while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
        if (item.empty()) continue;
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos) throw std::runtime_error("panel spec: no '=' in " + std::string(item));
        const std::string_view k = item.substr(0, eq), v = item.substr(eq + 1);
        struct Key { std::string_view name; uint32_t Spec::*field; unsigned bit; int base; };
        static constexpr Key keys[] = {
            {"root", &Spec::root, 1, 16},         {"ctor", &Spec::ctor, 2, 16},
            {"ctx_fn", &Spec::ctx_fn, 4, 16},     {"ctx_obj", &Spec::ctx_obj, 8, 16},
            {"claim_fn", &Spec::claim_fn, 16, 16}, {"press_fn", &Spec::press_fn, 32, 16},
            {"state", &Spec::state, 0, 16},       {"opening", &Spec::opening, 0, 16},
            {"active", &Spec::active, 0, 16},     {"mode", &Spec::mode, 0, 16},
            {"mode_is", &Spec::mode_is, 0, 16},   {"hold", &Spec::hold, 0, 16},
            {"panels", &Spec::panels, 0, 16},     {"ctx_arg", &Spec::ctx_arg, 0, 16},
            {"prio", &Spec::prio, 0, 16},         {"index", &Spec::index, 0, 16},
            {"p_state", &Spec::p_state, 0, 16},   {"p_open", &Spec::p_open, 0, 16},
            {"p_close", &Spec::p_close, 0, 16},   {"p_claim", &Spec::p_claim, 0, 16},
            {"p_dev", &Spec::p_dev, 0, 16},       {"p_layout", &Spec::p_layout, 0, 16},
            {"p_vt", &Spec::p_vt, 0, 16},         {"p_dtor", &Spec::p_dtor, 0, 16},
            {"press_arg", &Spec::press_arg, 0, 16}, {"press_mask", &Spec::press_mask, 0, 16},
            {"p_group", &Spec::p_group, 0, 16},   {"g_items", &Spec::g_items, 0, 16},
            {"i_pos", &Spec::i_pos, 0, 16},       {"p_cursor", &Spec::p_cursor, 0, 16},
            {"c_target", &Spec::c_target, 0, 16}, {"c_size", &Spec::c_size, 0, 16},
            {"c_size_to", &Spec::c_size_to, 0, 16},
            {"t_child", &Spec::t_child, 0, 16},   {"t_next", &Spec::t_next, 0, 16},
            {"t_owner", &Spec::t_owner, 0, 16},   {"l_pos", &Spec::l_pos, 0, 16},
            {"l_acc", &Spec::l_acc, 0, 16},       {"l_lyt", &Spec::l_lyt, 0, 16},
            {"l_group", &Spec::l_group, 0, 16},   {"l_root", &Spec::l_root, 0, 16},
            {"n_kids", &Spec::n_kids, 0, 16},     {"n_tr", &Spec::n_tr, 0, 16},
            {"n_sc", &Spec::n_sc, 0, 16},         {"n_name", &Spec::n_name, 0, 16},
            {"w_n", &Spec::w_n, 0, 16},           {"w_frames", &Spec::w_frames, 0, 16},
            {"w_mat", &Spec::w_mat, 0, 16},       {"m_tex", &Spec::m_tex, 0, 16},
            {"tm_tex", &Spec::tm_tex, 0, 16},     {"tex_sel", &Spec::tex_sel, 0, 16},
            {"sel1", &Spec::sel1, 0, 16},         {"sel2", &Spec::sel2, 0, 16},
            {"sel", &Spec::sel, 0, 16},           {"title_buf", &Spec::title_buf, 0, 16},
            {"title_from", &Spec::title_from, 0, 16}, {"title_to", &Spec::title_to, 0, 16},
            {"title_bits", &Spec::title_bits, 0, 16}, {"title_dirty", &Spec::title_dirty, 0, 16},
            {"scale", &Spec::scale, 0, 10},       {"close_frames", &Spec::close_frames, 0, 10},
            {"expect", &Spec::expect, 0, 16},     {"expect_at", &Spec::expect_at, 0, 16},
        };
        struct Pos { std::string_view name; int32_t Spec::*field; };
        static constexpr Pos positions[] = {{"x2a", &Spec::x2a}, {"x2b", &Spec::x2b}, {"x3a", &Spec::x3a},
                                            {"x3b", &Spec::x3b}, {"x3c", &Spec::x3c}};
        bool known = false;
        for (const Key& key : keys) {
            if (key.name != k) continue;
            const long long n = number(k, v, key.base);
            if (n < 0) throw std::runtime_error("panel spec: bad value for " + std::string(k));
            s.*key.field = static_cast<uint32_t>(n);
            seen |= key.bit;
            if (k == "expect") s.has_expect = true;
            known = true;
        }
        for (const Pos& pos : positions) {
            if (pos.name != k) continue;
            const long long n = number(k, v, 10);
            if (n < -100000 || n > 100000) throw std::runtime_error("panel spec: bad value for " + std::string(k));
            s.*pos.field = static_cast<int32_t>(n);
            known = true;
        }
        if (k == "screen" || k == "panel" || k == "title") {
            if (v.empty()) throw std::runtime_error("panel spec: empty value for " + std::string(k));
            (k == "screen" ? s.screen : k == "panel" ? s.panel : s.title) = std::string(v);
            known = true;
        }
        if (k == "ctx_args") {
            s.ctx_args.clear();
            std::string_view rest = v;
            while (!rest.empty()) {
                const size_t plus = rest.find('+');
                const long long n = number(k, rest.substr(0, plus), 16);
                if (n < 0) throw std::runtime_error("panel spec: bad value for ctx_args");
                s.ctx_args.push_back(static_cast<uint32_t>(n));
                rest = plus == std::string_view::npos ? std::string_view{} : rest.substr(plus + 1);
            }
            if (s.ctx_args.empty() || s.ctx_args.size() > 8) throw std::runtime_error("panel spec: ctx_args needs 1..8 modes");
            known = true;
        }
        if (k == "tint" || k == "tint1" || k == "tint2" || k == "items") {
            std::vector<std::string>& list = k == "tint" ? s.tint : k == "tint1" ? s.tint1 : k == "tint2" ? s.tint2 : s.items;
            std::string_view rest = v;
            while (!rest.empty()) {
                const size_t plus = rest.find('+');
                if (plus != 0) list.emplace_back(rest.substr(0, plus));
                rest = plus == std::string_view::npos ? std::string_view{} : rest.substr(plus + 1);
            }
            known = true;
        }
        if (!known) throw std::runtime_error("panel spec: unknown key " + std::string(k));
    }
    if (seen != 63 || s.screen.empty() || s.panel.empty())
        throw std::runtime_error("panel spec: needs root, screen, panel, ctor, ctx_fn, ctx_obj, claim_fn and press_fn");
    if (s.root == 0 || s.ctor == 0 || s.ctx_fn == 0 || s.ctx_obj == 0 || s.claim_fn == 0 || s.press_fn == 0)
        throw std::runtime_error("panel spec: root, ctor, ctx_fn, ctx_obj, claim_fn and press_fn must be addresses");
    if (s.scale < 10 || s.scale > 99) throw std::runtime_error("panel spec: scale must be 10..99 (percent)");
    if (s.close_frames > 600) throw std::runtime_error("panel spec: close_frames must be at most 600");
    if (s.items.size() == 1 || s.items.size() > 16) throw std::runtime_error("panel spec: items needs 2..16 panes");
    if (s.screen.size() > 19 || s.panel.size() > 19) throw std::runtime_error("panel spec: task names are at most 19 characters");
    return s;
}

// NWIIU_EXTRA_PANEL: unset = on (with a spec), "0" = off.
inline bool enabled_in(const char* env) { return env == nullptr || *env == '\0' || std::strtol(env, nullptr, 10) > 0; }

enum class Decision { unknown, joined, declined };

class Panel {
public:
    explicit Panel(Spec spec) : spec_(std::move(spec)) {}
    const Spec& spec() const { return spec_; }

    // The guest word at ctor + expect_at is the expected one (no expect = yes).
    bool check_version(const GuestMemory& memory) const {
        if (!spec_.has_expect) return true;
        try {
            return memory.read32(spec_.ctor + spec_.expect_at, 0) == spec_.expect;
        } catch (const GuestFault&) {
            return false;
        }
    }

    struct Frame {
        // one guest call now: fn(a0, a1, a2, a3); its result goes to after_call. fn 0 = none
        uint32_t fn = 0, a0 = 0, a1 = 0, a2 = 0, a3 = 0;
        const char* what = "";
        uint32_t screen = 0, third = 0;  // what was found (logs)
        uint32_t mode = 0, state = 0, p0 = 0, p1 = 0;  // the screen's words (logs)
        const char* why = "";  // with a screen and no third panel on offer: the reason (logs)
        uint32_t claims[3] = {0, 0, 0}, devs[3] = {0, 0, 0};  // claim word / controller of p0, p1, third (logs)
    };

    // Once per game frame, before the game's own update. `connected`: bit c =
    // KPAD channel c has a controller (controller id c + 1).
    Frame on_frame(GuestMemory& memory, uint32_t connected) {
        Frame f;
        step_ = Step::none;
        try {
            const uint32_t screen = find_screen(memory);
            f.screen = screen;
            if (screen != screen_) {  // another screen object: nothing of the last one carries over
                screen_ = screen;
                if (screen != 0) tries_ = 0;
            }
            if (screen == 0) {  // no screen: nothing of ours may stay
                closing_ = false;
                ctx_ = 0;
                claim_dev_ = 0;  // (the create count restarts with the next screen: screen_ above)
                return drop(memory, f);
            }
            f.mode = memory.read32(screen + spec_.mode, 0);
            f.state = memory.read32(screen + spec_.state, 0);
            f.p0 = memory.read32(screen + spec_.panels, 0);
            f.p1 = memory.read32(screen + spec_.panels + 4, 0);
            uint32_t ctx_arg = 0;
            if (!mode_offered(f.mode, &ctx_arg)) {
                ctx_ = 0;
                f.why = "mode not offered";
                return drop(memory, f);
            }
            if (ctx_ != 0 && ctx_mode_ != f.mode) ctx_ = 0;  // a context fetched for another mode is not used
            const uint32_t state = memory.read32(screen + spec_.state, 0);
            const uint32_t p0 = memory.read32(screen + spec_.panels, 0);
            const uint32_t p1 = memory.read32(screen + spec_.panels + 4, 0);
            if (p0 == 0 || p1 == 0) {
                ctx_ = 0;
                f.why = "the game's panels not built yet";
                return drop(memory, f);
            }
            uint32_t third = find_third(memory, p0, p1);
            // another panel that this code did not make (a screen before this one still closing) is the game's
            if (third != 0 && third != third_ && !fresh_) {
                f.third = third;
                f.why = "a panel this code did not make";
                return f;
            }
            fresh_ = false;
            third_ = third;
            f.third = third;
            const bool three = std::popcount(connected & 0xFu) >= 2;
            if (state != spec_.opening && state != spec_.active) {  // closing, done
                ctx_ = 0;
                claim_dev_ = 0;
                f.why = "closing";
                if (third == 0) {
                    if (!closing_) {  // the third panel was not on offer
                        decision_ = Decision::unknown;
                        joined_dev_ = 0;
                    }
                    closing_ = true;
                    return f;
                }
                if (!closing_) {
                    closing_ = true;
                    close_age_ = 0;
                    decision_ = memory.read32(third + spec_.p_claim, 0) == 2 ? Decision::joined : Decision::declined;
                    // nobody could have claimed it (the game's panels hold every connected controller, e.g. player 1
                    // confirmed on one): not a "no", the third player may still come on the GamePad (panelfix)
                    if (decision_ == Decision::declined && !claimable(memory, p0, p1, connected)) decision_ = Decision::unknown;
                    joined_dev_ = decision_ == Decision::joined ? memory.read8(third + spec_.p_dev, 0) : 0;
                    set_phase(memory, third, spec_.p_close);
                }
                if (close_age_++ >= spec_.close_frames) return destroy(memory, f, third);
                return f;
            }
            closing_ = false;
            if (!three) {
                ctx_ = 0;
                claim_dev_ = 0;
                f.why = "fewer than two extra controllers";
                if (third != 0) return destroy(memory, f, third);  // its controller left
                restore(memory, p0, spec_.x2a, spec_.tint1);
                restore(memory, p1, spec_.x2b, spec_.tint2);
                tinted_[0] = tinted_[1] = 0;
                return f;
            }
            place(memory, p0, spec_.x3a, spec_.scale);
            place(memory, p1, spec_.x3b, spec_.scale);
            if (!spec_.tint1.empty() && tinted_[0] != p0 && tint(memory, p0, spec_.tint1, spec_.sel1)) tinted_[0] = p0;
            if (!spec_.tint2.empty() && tinted_[1] != p1 && tint(memory, p1, spec_.tint2, spec_.sel2)) tinted_[1] = p1;
            if (third == 0) {
                dressed_ = 0;
                if (ctx_ == 0) {
                    f.fn = spec_.ctx_fn;
                    f.a0 = memory.read32(spec_.ctx_obj, 0);
                    f.a1 = ctx_arg;
                    f.what = "ctx";
                    ctx_mode_ = f.mode;
                    step_ = Step::ctx;
                    return f;
                }
                if (tries_ >= kMaxCreates) {  // the panels it made never showed up as tasks
                    f.why = "create cap";
                    return f;
                }
                ++tries_;
                f.fn = spec_.ctor;
                f.a0 = 0;
                f.a1 = ctx_;
                f.a2 = spec_.prio;
                f.a3 = spec_.index;
                f.what = "create";
                step_ = Step::create;
                return f;
            }
            place(memory, third, spec_.x3c, spec_.scale);
            level(memory, third, p0);
            if (dressed_ != third && dress(memory, third)) dressed_ = third;
            const uint32_t claim = memory.read32(third + spec_.p_claim, 0);
            {
                const uint32_t ids[3] = {p0, p1, third};
                for (int i = 0; i < 3; ++i) {
                    f.claims[i] = memory.read32(ids[i] + spec_.p_claim, 0);
                    f.devs[i] = memory.read8(ids[i] + spec_.p_dev, 0);
                }
            }
            // panelfix: a screen whose panels come claimed (the game's constructor hands each panel a controller,
            // USER save, mode 0): the third one got a controller a game panel holds, so the third player's presses
            // never reach it. It is given the free connected controller instead (one that left: replaced below).
            if (claim == 1 && state == spec_.active) {
                const uint32_t owner = f.devs[2];
                const bool taken = owner >= 1 && owner <= 4 && (owner == f.devs[0] || owner == f.devs[1]);
                if (taken) {
                    for (uint32_t dev = 1; dev <= 4; ++dev) {
                        if (((connected >> (dev - 1)) & 1u) == 0 || dev == f.devs[0] || dev == f.devs[1]) continue;
                        f.fn = spec_.claim_fn;
                        f.a0 = third;
                        f.a1 = dev;
                        f.what = "reclaim";
                        step_ = Step::claim;
                        return f;
                    }
                    // both KPAD controllers held by the game's panels (it gave them player 1 and 2): the GamePad
                    // (controller id 0) is the free one, unless a game panel holds it (0, or 5 = the main pad)
                    const auto gamepad_held = [](uint32_t d) { return d == 0 || d == 5; };
                    if (!gamepad_held(f.devs[0]) && !gamepad_held(f.devs[1])) {
                        f.fn = spec_.claim_fn;
                        f.a0 = third;
                        f.a1 = 0;
                        f.what = "reclaim";
                        step_ = Step::claim;
                        return f;
                    }
                }
            }
            if (claim != 0 && state == spec_.active) {  // its controller left (others still there): a fresh panel
                const uint32_t owner = memory.read8(third + spec_.p_dev, 0);
                const bool gamepad_ok = owner == 0 && f.devs[0] >= 1 && f.devs[0] <= 4 && f.devs[1] >= 1 && f.devs[1] <= 4;
                if (!gamepad_ok && (owner < 1 || owner > 4 || ((connected >> (owner - 1)) & 1u) == 0)) return destroy(memory, f, third);
            }
            // (a third panel held by the GamePad is confirmed by the game itself: its pad read 0209BE00 takes
            // controller id 0 = the GamePad, so the cursor and OK work as on the other panels, with their visuals)
            if (claim == 1) memory.write32(screen + spec_.hold, 0, 0);  // the game waits for player 3
            if (claim != 0 || state != spec_.active) {
                claim_dev_ = 0;
                return f;
            }
            const uint32_t c0 = memory.read32(p0 + spec_.p_claim, 0), c1 = memory.read32(p1 + spec_.p_claim, 0);
            if (c0 == 0 || c1 == 0) {  // the game's own panels first (its rule: first free panel)
                claim_dev_ = 0;
                return f;
            }
            const uint32_t d0 = memory.read8(p0 + spec_.p_dev, 0), d1 = memory.read8(p1 + spec_.p_dev, 0);
            if (claim_dev_ != 0) {
                const uint32_t dev = claim_dev_;
                claim_dev_ = 0;
                if (dev != d0 && dev != d1 && ((connected >> (dev - 1)) & 1u)) {
                    f.fn = spec_.claim_fn;
                    f.a0 = third;
                    f.a1 = dev;
                    f.what = "claim";
                    step_ = Step::claim;
                    return f;
                }
            }
            // one free connected controller a frame, in turn
            for (uint32_t i = 0; i < 4; ++i) {
                const uint32_t dev = (turn_ + i) % 4 + 1;
                if (((connected >> (dev - 1)) & 1u) == 0 || dev == d0 || dev == d1) continue;
                turn_ = dev % 4;
                press_dev_ = dev;
                f.fn = spec_.press_fn;
                f.a0 = dev;
                f.a1 = spec_.press_arg;
                f.what = "press";
                step_ = Step::press;
                return f;
            }
            // panelfix: the game gave both KPAD controllers to its own panels (mode 0, USER save): the GamePad is the
            // free one and the game's press poll does not cover it, so its confirm edge (the host's GamePad read)
            // claims the third panel for controller id 0
            const auto gamepad_held = [](uint32_t d) { return d == 0 || d == 5; };
            if (!gamepad_held(d0) && !gamepad_held(d1) && gamepad_edge_) {
                gamepad_edge_ = false;
                f.fn = spec_.claim_fn;
                f.a0 = third;
                f.a1 = 0;
                f.what = "claim";
                step_ = Step::claim;
                return f;
            }
        } catch (const GuestFault&) {
            step_ = Step::none;
            Frame g;
            g.screen = f.screen;
            g.why = "guest memory unreadable";
            return g;
        }
        return f;
    }

    // The host GamePad's buttons this frame (before on_frame); `confirm` = the button that confirms on a panel.
    void gamepad_buttons(uint32_t held, uint32_t confirm) {
        gamepad_edge_ = (held & confirm) != 0 && (gamepad_held_ & confirm) == 0;  // this frame only
        gamepad_held_ = held;
    }

    // The guest call of the last on_frame returned `result` (r3).
    void after_call(GuestMemory& memory, uint32_t result) {
        const Step step = step_;
        step_ = Step::none;
        try {
            switch (step) {
            case Step::ctx:
                ctx_ = result;
                break;
            case Step::create:
                ctx_ = 0;
                if (result == 0) break;
                third_ = result;
                ++creates_;
                place(memory, result, spec_.x3c, spec_.scale);
                set_phase(memory, result, spec_.p_open);
                break;
            case Step::press:
                if ((result & spec_.press_mask) != 0) claim_dev_ = press_dev_;
                break;
            case Step::claim:
                ++claims_;
                break;
            case Step::destroy:
                third_ = 0;
                dressed_ = 0;
                ++destroys_;
                break;
            case Step::none:
                break;
            }
        } catch (const GuestFault&) {
        }
    }
    // The guest call could not be made.
    void call_failed() {
        if (step_ == Step::destroy) third_ = 0;  // not ours to free any more
        step_ = Step::none;
        ctx_ = 0;
    }

    // After a savestate load: the guest world is another one (a third panel
    // in it is found again by the task walk).
    void reset() {
        const uint64_t creates = creates_, destroys = destroys_, claims = claims_, tints = tints_, fits = fits_;
        *this = Panel(std::move(spec_));
        creates_ = creates;
        destroys_ = destroys;
        claims_ = claims;
        tints_ = tints;
        fits_ = fits;
    }

    Decision decision() const { return decision_; }
    // The controller id (1..4) that confirmed the third panel; 0 unless joined.
    uint32_t joined_device() const { return joined_dev_; }
    // The third panel was confirmed on the GamePad (controller id 0).
    bool joined_gamepad() const { return decision_ == Decision::joined && joined_dev_ == 0; }
    uint32_t third() const { return third_; }
    uint64_t creates() const { return creates_; }
    uint64_t destroys() const { return destroys_; }
    uint64_t claims() const { return claims_; }
    uint64_t tints() const { return tints_; }
    uint64_t fits() const { return fits_; }

    static constexpr int kMaxTasks = 512;
    static constexpr uint32_t kMaxCreates = 8;  // per screen
    static constexpr uint32_t kPlain = 0x00010203;  // a texture's own component order
    static constexpr int kMaxPanes = 2048;
    static constexpr float kCursorDrop = 12.5f;  // a cursor target is at most this far below its stop

private:
    enum class Step { none, ctx, create, press, claim, destroy };

    static uint32_t float_bits(float v) {
        uint32_t w;
        std::memcpy(&w, &v, sizeof w);
        return w;
    }
    // A connected controller other than the ones holding the game's two panels exists.
    bool claimable(const GuestMemory& memory, uint32_t p0, uint32_t p1, uint32_t connected) const {
        const uint32_t d0 = memory.read8(p0 + spec_.p_dev, 0), d1 = memory.read8(p1 + spec_.p_dev, 0);
        for (uint32_t dev = 1; dev <= 4; ++dev) {
            if (((connected >> (dev - 1)) & 1u) && dev != d0 && dev != d1) return true;
        }
        return false;
    }
    // The screen mode offers a third panel; *ctx_arg = the context argument for it.
    bool mode_offered(uint32_t mode, uint32_t* ctx_arg) const {
        if (spec_.ctx_args.empty()) {
            *ctx_arg = spec_.ctx_arg;
            return mode == spec_.mode_is;
        }
        if (mode >= spec_.ctx_args.size()) return false;
        *ctx_arg = spec_.ctx_args[mode];
        return true;
    }
    bool name_is(const GuestMemory& memory, uint32_t at, const std::string& name) const {
        for (size_t i = 0; i < name.size(); ++i) {
            if (memory.read8(at + static_cast<uint32_t>(i), 0) != static_cast<uint8_t>(name[i])) return false;
        }
        return memory.read8(at + static_cast<uint32_t>(name.size()), 0) == 0;
    }
    // The screen: with several tasks of that name (one the game keeps from an earlier open, e.g. the screen of
    // the boot with controllers already connected, panelfix) the first one that is open in an offered mode with
    // both panels, else the one this code is working with (a third panel on it), else the first one.
    uint32_t find_screen(const GuestMemory& memory) const {
        const uint32_t root = memory.read32(spec_.root, 0);
        if (root == 0) return 0;
        const uint32_t record = memory.read32(root, 0);
        if (record == 0) return 0;
        uint32_t first = 0, mine = 0;
        uint32_t child = memory.read32(record + spec_.t_child, 0);
        for (int guard = 0; child != 0 && guard < kMaxTasks; ++guard) {
            const uint32_t owner = memory.read32(child + spec_.t_owner, 0);
            if (owner != 0 && name_is(memory, child, spec_.screen)) {
                if (first == 0) first = owner;
                uint32_t arg = 0;
                const uint32_t state = memory.read32(owner + spec_.state, 0);
                if (mode_offered(memory.read32(owner + spec_.mode, 0), &arg) &&
                    (state == spec_.opening || state == spec_.active) && memory.read32(owner + spec_.panels, 0) != 0 &&
                    memory.read32(owner + spec_.panels + 4, 0) != 0)
                    return owner;
                if (owner == screen_) mine = owner;
            }
            child = memory.read32(child + spec_.t_next, 0);
        }
        return mine != 0 ? mine : first;
    }
    // The third panel: a panel task that no screen task holds (reviewfix 01-01: a screen the game keeps from an
    // earlier open still holds its own two panels, and they are tasks too; taking one of them moved or destroyed
    // the game's panel, or refused the live screen as "a panel this code did not make").
    uint32_t find_third(const GuestMemory& memory, uint32_t p0, uint32_t p1) const {
        uint32_t held[16] = {};
        size_t n = 0;
        const uint32_t root = memory.read32(spec_.root, 0);
        if (root == 0) return 0;
        const uint32_t record = memory.read32(root, 0);
        if (record == 0) return 0;
        uint32_t child = memory.read32(record + spec_.t_child, 0);
        for (int guard = 0; child != 0 && guard < kMaxTasks; ++guard) {
            const uint32_t owner = memory.read32(child + spec_.t_owner, 0);
            if (owner != 0 && n + 2 <= 16 && name_is(memory, child, spec_.screen)) {
                held[n++] = memory.read32(owner + spec_.panels, 0);
                held[n++] = memory.read32(owner + spec_.panels + 4, 0);
            }
            child = memory.read32(child + spec_.t_next, 0);
        }
        child = memory.read32(record + spec_.t_child, 0);
        for (int guard = 0; child != 0 && guard < kMaxTasks; ++guard) {
            const uint32_t owner = memory.read32(child + spec_.t_owner, 0);
            bool skip = owner == 0 || owner == p0 || owner == p1;
            for (size_t i = 0; i < n && !skip && owner != third_; ++i) skip = owner == held[i];  // ours stays ours
            if (!skip && name_is(memory, child, spec_.panel)) return owner;
            child = memory.read32(child + spec_.t_next, 0);
        }
        return 0;
    }
    uint32_t root_pane(const GuestMemory& memory, uint32_t layout) const {
        const uint32_t acc = memory.read32(layout + spec_.l_acc, 0);
        if (acc == 0) return 0;
        const uint32_t lyt = memory.read32(acc + spec_.l_lyt, 0);
        if (lyt == 0) return 0;
        const uint32_t group = memory.read32(lyt + spec_.l_group, 0);
        if (group == 0) return 0;
        return memory.read32(group + spec_.l_root, 0);
    }
    // The remembered third panel is destroyed if it still is a task of the
    // root (a parent that went away took it along: then it is only forgotten).
    Frame drop(const GuestMemory& memory, Frame f) {
        if (third_ == 0) return f;
        if (!is_task(memory, third_)) {
            third_ = 0;
            dressed_ = 0;
            return f;
        }
        return destroy(memory, f, third_);
    }
    bool is_task(const GuestMemory& memory, uint32_t object) const {
        const uint32_t root = memory.read32(spec_.root, 0);
        if (root == 0) return false;
        const uint32_t record = memory.read32(root, 0);
        if (record == 0) return false;
        uint32_t child = memory.read32(record + spec_.t_child, 0);
        for (int guard = 0; child != 0 && guard < kMaxTasks; ++guard) {
            if (memory.read32(child + spec_.t_owner, 0) == object && name_is(memory, child, spec_.panel)) return true;
            child = memory.read32(child + spec_.t_next, 0);
        }
        return false;
    }
    // Back to the game's two-panel place and full size: only a panel that is
    // at this code's scale now (anything else is the game's own doing).
    void restore(GuestMemory& memory, uint32_t panel, int32_t x, const std::vector<std::string>& tinted) {
        const uint32_t layout = memory.read32(panel + spec_.p_layout, 0);
        if (layout == 0) return;
        const uint32_t root = root_pane(memory, layout);
        if (root == 0) return;
        if (memory.read32(root + spec_.n_sc, 0) != float_bits(static_cast<float>(spec_.scale) / 100.0f)) return;
        if (!tinted.empty()) tint(memory, panel, tinted, kPlain);
        place(memory, panel, x, 100);
    }
    // A panel's x position and size.
    void place(GuestMemory& memory, uint32_t panel, int32_t x, uint32_t percent) {
        const uint32_t layout = memory.read32(panel + spec_.p_layout, 0);
        if (layout == 0) return;
        const uint32_t root = root_pane(memory, layout);
        if (root == 0) return;
        const uint32_t scale = float_bits(static_cast<float>(percent) / 100.0f);
        const uint32_t xw = float_bits(static_cast<float>(x));
        if (memory.read32(layout + spec_.l_pos, 0) != xw) memory.write32(layout + spec_.l_pos, xw, 0);
        if (memory.read32(root + spec_.n_sc, 0) != scale) memory.write32(root + spec_.n_sc, scale, 0);
        if (memory.read32(root + spec_.n_sc + 4, 0) != scale) memory.write32(root + spec_.n_sc + 4, scale, 0);
        fit_stops(memory, panel, layout, root, static_cast<float>(x), static_cast<float>(percent) / 100.0f);
    }
    static float as_float(uint32_t w) {
        float v;
        std::memcpy(&v, &w, sizeof v);
        return v;
    }
    static bool near(float a, float b, float tolerance) { return a - b <= tolerance && b - a <= tolerance; }
    // The cursor stops and the cursor follow the panel (spec.items). The space
    // they are in now (origin + scale * pane offset) is read off two stops, so
    // nothing is remembered: stops the game just recomputed (unscaled, at its
    // own origin) and stops this code moved before are both handled, and a
    // panel already in place costs one pane walk and no write.
    void fit_stops(GuestMemory& memory, uint32_t panel, uint32_t layout, uint32_t root, float x, float scale) {
        const size_t count = spec_.items.size();
        if (count < 2) return;
        const uint32_t group = memory.read32(panel + spec_.p_group, 0);
        if (group == 0) return;
        const uint32_t first = memory.read32(group + spec_.g_items, 0), end = memory.read32(group + spec_.g_items + 4, 0);
        if (first == 0 || end < first || (end - first) / 4 < count) return;
        float lx[16], ly[16];
        if (!pane_offsets(memory, root, lx, ly)) return;
        size_t a = 0, b = 0;  // the two stops furthest apart in x
        for (size_t i = 1; i < count; ++i) {
            if (lx[i] < lx[a]) a = i;
            if (lx[i] > lx[b]) b = i;
        }
        if (!(lx[b] - lx[a] >= 1.0f)) return;
        const uint32_t stop_a = memory.read32(first + static_cast<uint32_t>(a) * 4, 0);
        const uint32_t stop_b = memory.read32(first + static_cast<uint32_t>(b) * 4, 0);
        if (stop_a == 0 || stop_b == 0) return;
        const float xa = as_float(memory.read32(stop_a + spec_.i_pos, 0));
        const float now = (as_float(memory.read32(stop_b + spec_.i_pos, 0)) - xa) / (lx[b] - lx[a]);
        if (!(now > 0.05f && now < 20.0f)) return;  // stops not laid out yet (all 0), or not numbers
        const float ox = xa - now * lx[a];
        const float oy = as_float(memory.read32(stop_a + spec_.i_pos + 4, 0)) - now * ly[a];
        const float y = as_float(memory.read32(layout + spec_.l_pos + 4, 0));
        const uint32_t cursor = memory.read32(panel + spec_.p_cursor, 0);
        if (cursor != 0) {
            ring(memory, cursor + spec_.c_size, scale);
            ring(memory, cursor + spec_.c_size_to, scale);
        }
        if (near(now, scale, 0.01f) && near(ox, x, 0.25f) && near(oy, y, 0.25f)) return;
        // the cursor goes along when its target is on (or the game's few units below) a stop as it is now
        if (cursor != 0) {
            const float tx = as_float(memory.read32(cursor + spec_.c_target, 0));
            const float ty = as_float(memory.read32(cursor + spec_.c_target + 4, 0));
            const float ratio = scale / now;
            for (size_t i = 0; i < count; ++i) {
                const uint32_t stop = memory.read32(first + static_cast<uint32_t>(i) * 4, 0);
                if (stop == 0) continue;
                const float sx = as_float(memory.read32(stop + spec_.i_pos, 0));
                const float sy = as_float(memory.read32(stop + spec_.i_pos + 4, 0));
                if (!near(tx, sx, 0.5f) || !(ty - sy <= 0.5f && ty - sy >= -kCursorDrop)) continue;
                memory.write32(cursor + spec_.c_target, float_bits(x + scale * lx[i] + ratio * (tx - sx)), 0);
                memory.write32(cursor + spec_.c_target + 4, float_bits(y + scale * ly[i] + ratio * (ty - sy)), 0);
                const float px = as_float(memory.read32(cursor + spec_.i_pos, 0));
                const float py = as_float(memory.read32(cursor + spec_.i_pos + 4, 0));
                memory.write32(cursor + spec_.i_pos, float_bits(x + ratio * (px - ox)), 0);
                memory.write32(cursor + spec_.i_pos + 4, float_bits(y + ratio * (py - oy)), 0);
                break;
            }
        }
        for (size_t i = 0; i < count; ++i) {
            const uint32_t stop = memory.read32(first + static_cast<uint32_t>(i) * 4, 0);
            if (stop == 0) continue;
            memory.write32(stop + spec_.i_pos, float_bits(x + scale * lx[i]), 0);
            memory.write32(stop + spec_.i_pos + 4, float_bits(y + scale * ly[i]), 0);
        }
        ++fits_;
    }
    // A cursor ring size (x, y, z): x and y at `scale`, z = the scale they are at.
    void ring(GuestMemory& memory, uint32_t at, float scale) {
        const float z = as_float(memory.read32(at + 8, 0));
        if (!(z > 0.05f && z < 20.0f) || near(z, scale, 0.0001f)) return;
        const float k = scale / z;
        memory.write32(at, float_bits(as_float(memory.read32(at, 0)) * k), 0);
        memory.write32(at + 4, float_bits(as_float(memory.read32(at + 4, 0)) * k), 0);
        memory.write32(at + 8, float_bits(scale), 0);
    }
    // The offset of every spec.items pane from the root pane: the sum of the
    // translations on its path (the root's own excluded). false = one missing.
    bool pane_offsets(const GuestMemory& memory, uint32_t root, float* lx, float* ly) const {
        struct Node { uint32_t pane; float x, y; };
        const size_t count = spec_.items.size();
        bool found[16] = {};
        size_t left = count;
        std::vector<Node> stack{{root, 0.0f, 0.0f}};
        for (int guard = 0; !stack.empty() && left != 0 && guard < kMaxPanes; ++guard) {
            const Node node = stack.back();
            stack.pop_back();
            for (size_t i = 0; i < count; ++i) {
                if (found[i] || !name_is(memory, node.pane + spec_.n_name, spec_.items[i])) continue;
                found[i] = true;
                lx[i] = node.x;
                ly[i] = node.y;
                --left;
            }
            const uint32_t head = node.pane + spec_.n_kids;
            uint32_t child = memory.read32(head, 0);
            for (int n = 0; child != head && child != 0 && n < 256; ++n) {
                stack.push_back({child, node.x + as_float(memory.read32(child + spec_.n_tr, 0)),
                                 node.y + as_float(memory.read32(child + spec_.n_tr + 4, 0))});
                child = memory.read32(child, 0);
            }
        }
        return left == 0;
    }
    // The third panel's y and z are the first panel's (the constructor leaves 0).
    void level(GuestMemory& memory, uint32_t panel, uint32_t like) {
        const uint32_t to = memory.read32(panel + spec_.p_layout, 0), from = memory.read32(like + spec_.p_layout, 0);
        if (to == 0 || from == 0) return;
        for (uint32_t o = 4; o <= 8; o += 4) {
            const uint32_t w = memory.read32(from + spec_.l_pos + o, 0);
            if (memory.read32(to + spec_.l_pos + o, 0) != w) memory.write32(to + spec_.l_pos + o, w, 0);
        }
    }
    // The panel's open / close phase: what the game's own open() and close()
    // store (previous phase, phase, step, delay and timer 0).
    void set_phase(GuestMemory& memory, uint32_t panel, uint32_t phase) {
        const uint32_t at = panel + spec_.p_state;
        memory.write32(at + 4, memory.read32(at, 0), 0);
        memory.write32(at, phase, 0);
        memory.write32(at + 8, 0, 0);
        memory.write32(at + 0xC, 0, 0);
        memory.write32(at + 0x10, 0, 0);
    }
    // Depth-first search of the pane tree under `root` (children ring at
    // n_kids, a child's first word is its ring link).
    uint32_t find_pane(const GuestMemory& memory, uint32_t root, const std::string& name) const {
        std::vector<uint32_t> stack{root};
        for (int guard = 0; !stack.empty() && guard < kMaxPanes; ++guard) {
            const uint32_t pane = stack.back();
            stack.pop_back();
            if (name_is(memory, pane + spec_.n_name, name)) return pane;
            const uint32_t head = pane + spec_.n_kids;
            uint32_t child = memory.read32(head, 0);
            for (int n = 0; child != head && child != 0 && n < 256; ++n) {
                stack.push_back(child);
                child = memory.read32(child, 0);
            }
        }
        return 0;
    }
    // Tint and title of the third panel. false = not all there yet (retry).
    // The textures of the window panes `names` of a panel get the component
    // map `sel`. false = a pane is not there (yet).
    bool tint(GuestMemory& memory, uint32_t panel, const std::vector<std::string>& names, uint32_t sel) {
        const uint32_t layout = memory.read32(panel + spec_.p_layout, 0);
        if (layout == 0) return false;
        const uint32_t root = root_pane(memory, layout);
        if (root == 0) return false;
        for (const std::string& name : names) {
            const uint32_t pane = find_pane(memory, root, name);
            if (pane == 0) return false;
            const uint32_t frames = memory.read8(pane + spec_.w_n, 0);
            const uint32_t list = memory.read32(pane + spec_.w_frames, 0);
            for (uint32_t i = 0; i <= frames && i <= 16; ++i) {
                const uint32_t material = i == 0 ? memory.read32(pane + spec_.w_mat, 0)
                                                 : (list != 0 ? memory.read32(list + (i - 1) * 8 + 4, 0) : 0);
                if (material == 0) continue;
                const uint32_t map = memory.read32(material + spec_.m_tex, 0);
                if (map == 0) continue;
                const uint32_t texture = memory.read32(map + spec_.tm_tex, 0);
                if (texture == 0) continue;
                if (memory.read32(texture + spec_.tex_sel, 0) != sel) {
                    memory.write32(texture + spec_.tex_sel, sel, 0);
                    ++tints_;
                }
            }
        }
        return true;
    }
    bool dress(GuestMemory& memory, uint32_t panel) {
        if (!tint(memory, panel, spec_.tint, spec_.sel)) return false;
        const uint32_t layout = memory.read32(panel + spec_.p_layout, 0);
        if (layout == 0) return false;
        const uint32_t root = root_pane(memory, layout);
        if (root == 0) return false;
        if (!spec_.title.empty()) {
            const uint32_t pane = find_pane(memory, root, spec_.title);
            if (pane == 0) return false;
            const uint32_t text = memory.read32(pane + spec_.title_buf, 0);
            if (text == 0) return false;
            for (uint32_t i = 0; i < 64; ++i) {
                const uint32_t c = memory.read16(text + i * 2, 0);
                if (c == 0) break;
                if (c == spec_.title_from) {
                    memory.write16(text + i * 2, static_cast<uint16_t>(spec_.title_to), 0);
                    memory.write8(pane + spec_.title_bits,
                                  static_cast<uint8_t>(memory.read8(pane + spec_.title_bits, 0) | spec_.title_dirty), 0);
                    break;
                }
            }
        }
        return true;
    }
    Frame destroy(const GuestMemory& memory, Frame f, uint32_t panel) {
        const uint32_t vtable = memory.read32(panel + spec_.p_vt, 0);
        const uint32_t fn = vtable != 0 ? memory.read32(vtable + spec_.p_dtor, 0) : 0;
        if (fn == 0) {  // not a live panel: forget it
            third_ = 0;
            return f;
        }
        f.fn = fn;
        f.a0 = panel;
        f.a1 = 3;
        f.what = "destroy";
        step_ = Step::destroy;
        return f;
    }

    Spec spec_;
    Step step_ = Step::none;
    uint32_t third_ = 0, ctx_ = 0, ctx_mode_ = 0, dressed_ = 0, screen_ = 0;
    uint32_t gamepad_held_ = 0;
    bool gamepad_edge_ = false;  // the GamePad's confirm went down this frame
    uint32_t press_dev_ = 0, claim_dev_ = 0, turn_ = 0, tries_ = 0, joined_dev_ = 0;
    uint32_t tinted_[2] = {0, 0};  // the game's panels whose textures are tinted (tint1, tint2)
    bool fresh_ = true;  // new or just reset: a third panel found by the task walk is taken over
    uint32_t close_age_ = 0;
    bool closing_ = false;
    Decision decision_ = Decision::unknown;
    uint64_t creates_ = 0, destroys_ = 0, claims_ = 0, tints_ = 0, fits_ = 0;
};

}  // namespace nwii::runtime::xpanel
