#!/usr/bin/env python3
"""yoshi3p: mutants of runtime/shadow_player.h; each must make shadow_player_test fail.

  mutate_shadow_player.py BUILD_TOOLS_DIR [CXX]
  MUT_LIBS="memory.o ..." mutate_shadow_player.py - [CXX]   (link these instead of a build tree's libraries)

The header is mutated in a private copy of the include tree (the repo is never written); only the
test TU is compiled per mutant and linked against BUILD_TOOLS_DIR's existing libraries (the shadow
code is header-only, so the libraries hold no copy of it). The link line is read from
BUILD_TOOLS_DIR/build.ninja.
"""
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
RT = HERE.parent
REL = "runtime/shadow_player.h"

MUTANTS = [
    ("parse: required mask", "if (seen != 127)", "if (seen != 63)"),
    ("parse: channel bound", "if (s.channel > 3)", "if (s.channel > 4)"),
    ("parse: join needs slot", "if (s.join != 0 && (s.slot_bytes == 0 || s.slot == 0))", "if (false)"),
    ("parse: slot words", "(s.slot_bytes % 4) != 0", "false"),
    ("scan: active flag", "!= 1) continue;", "== 7) continue;"),
    ("pick: source's taken", "&& dev != source_device && dev != first_device;", "&& dev != first_device;"),
    ("pick: player 1's taken", "&& dev != source_device && dev != first_device;", "&& dev != source_device;"),
    ("device not re-asserted", "if (f.device != 0 && set_body_device(memory, f.bodies.shadow, f.device)) ++device_fixes_;",
     "(void)device_fixes_;"),
    ("no partner each frame", "                set_partner(memory, f.bodies.shadow, f.bodies.first);\n", ""),
    ("no start delay", " || (!fresh && source_age_ < spec_.start_delay)", ""),
    ("age not reset", "            source_age_ = 0;\n            last_held_", "            last_held_"),
    ("no delay", "if (!fresh && ++wait_ < need) return f;", "++wait_;"),
    ("no backoff", "spec_.delay << (fails_ < 5 ? fails_ : 5)", "spec_.delay"),
    ("call_failed keeps pending", "        pending_ = false;\n        ++fails_;\n    }", "        ++fails_;\n    }"),
    ("call_failed no restore", "        if (saved_.armed) {\n            finish_join(memory);\n        }", ""),
    ("reset keeps pending", "*this = Shadow(spec);", "(void)spec;"),
    ("away: source device forgotten", "f.bodies.source != 0 ? f.bodies.source_device : last_source_device_", "f.bodies.source_device"),
    ("refused join stays pending", "            if (saved_.count == 0) {\n                pending_ = false;", "            if (saved_.count == 0) {\n"),
    ("count guard", "<= spec_.source", "< spec_.source"),
    ("pending ignored", "if (pending_ || f.device == 0", "if (f.device == 0"),
    ("after_spawn keeps count", "if (n > 0) memory.write32(stage + spec_.count, n - 1, 0);", ""),
    ("after_spawn no device", "            set_body_device(memory, player, spawn_device_);\n            set_partner(memory, player, spawn_partner_);  // before",
     "            set_partner(memory, player, spawn_partner_);  // before"),
    ("after_spawn no partner", "set_partner(memory, player, spawn_partner_);", "(void)spawn_partner_;"),
    ("no place", "            place_due_ = player;\n", "            activate_due_ = player;\n"),
    ("place skips activate", "                        activate_due_ = f.bodies.shadow;\n                        return f;",
     "                        return f;"),
    ("place to the shadow", "f.call_a1 = f.bodies.first + spec_.pos;", "f.call_a1 = f.bodies.shadow + spec_.pos;"),
    ("leash x only", "for (uint32_t i = 0; i < 2; ++i) {\n            const float s", "for (uint32_t i = 0; i < 1; ++i) {\n            const float s"),
    ("leash one side", "&& d >= -static_cast<float>(spec_.leash)", ""),
    ("leash NaN ok", "if (!(d <= static_cast<float>(spec_.leash) && d >= -static_cast<float>(spec_.leash))) return true;",
     "if (d > static_cast<float>(spec_.leash) || d < -static_cast<float>(spec_.leash)) return true;"),
    ("no cooldown", "cooldown_ = 60;", "cooldown_ = 0;"),
    ("activate repeats", "                    activate_due_ = 0;\n                    f.call_fn = spec_.activate;", "                    f.call_fn = spec_.activate;"),
    ("join: number not hidden", "memory.write32(b.source + spec_.number, kHidden, 0);", ""),
    ("join: count not lowered", "memory.write32(stage + spec_.count, saved_.count - 1, 0);", ""),
    ("join: slot not restored", "                memory.write32(saved_.stage + spec_.slot + 4 * i, saved_.slot[i], 0);", "                (void)i;"),
    ("join: partners not restored", "                    memory.write32(saved_.source + spec_.partner + 4 * w, saved_.source_partner[w], 0);", "                    (void)w;"),
    # yoshi3p-ui: the input object's controller byte + colours
    ("parse: input_dev needs input", "if ((s.input_dev != 0) != (s.input != 0))", "if (s.input_dev == 0 && s.input != 0)"),
    ("parse: input needs input_dev", "if ((s.input_dev != 0) != (s.input != 0))", "if (s.input_dev != 0 && s.input == 0)"),
    ("pick: P1's controller allowed", " && dev != source_device && dev != first_device;", " && dev != source_device;"),
    ("pick: P2's controller allowed", " && dev != source_device && dev != first_device;", " && dev != first_device;"),
    ("pick: unconnected allowed", "return dev >= 1 && dev <= 4 && ((connected >> (dev - 1)) & 1u) && dev", "return dev >= 1 && dev <= 4 && dev"),
    ("pick: id 4 refused", "return dev >= 1 && dev <= 4 &&", "return dev >= 1 && dev < 4 &&"),
    ("pick: preference ignored", "        if (free(preferred_)) return preferred_;\n", ""),
    ("pick: spec channel ignored", "        if (free(spec_.channel + 1)) return spec_.channel + 1;\n", ""),
    ("pick: P1's controller not read", "if (f.bodies.first != 0) first_device = body_device(memory, f.bodies.first);", ""),
    ("reset drops the preference", "        preferred_ = preferred;\n", ""),
    ("parse: colours need setter", "if (s.colour_mask != 0 && (s.colour_fn == 0 || s.colour_at == 0))", "if (false)"),
    ("parse: colour3 not masked", "            if (k == \"colour3\") s.colour_mask |= 4u;\n", ""),
    ("parse: colour1 bit", "if (k == \"colour1\") s.colour_mask |= 1u;", "if (k == \"colour1\") s.colour_mask |= 2u;"),
    ("input: device read from the word", "        if (spec_.input == 0) return memory.read32(body + spec_.device, 0);\n        const uint32_t in = memory.read32(body + spec_.input, 0);\n        return in != 0 ? memory.read8(in + spec_.input_dev, 0) : 0;",
     "        return memory.read32(body + spec_.device, 0);"),
    ("input: byte not written", "                memory.write8(in + spec_.input_dev, static_cast<uint8_t>(device), 0);\n                changed = true;", "                changed = true;"),
    ("input: byte write not counted", "                memory.write8(in + spec_.input_dev, static_cast<uint8_t>(device), 0);\n                changed = true;",
     "                memory.write8(in + spec_.input_dev, static_cast<uint8_t>(device), 0);"),
    ("input: wrong byte", "memory.write8(in + spec_.input_dev, static_cast<uint8_t>(device), 0);", "memory.write8(in + spec_.input_dev + 1, static_cast<uint8_t>(device), 0);"),
    ("input: null object written", "if (in != 0 && memory.read8(in + spec_.input_dev, 0) != static_cast<uint8_t>(device)) {", "if (memory.read8(in + spec_.input_dev, 0) != static_cast<uint8_t>(device)) {"),
    ("input: null object read", "return in != 0 ? memory.read8(in + spec_.input_dev, 0) : 0;", "return memory.read8(in + spec_.input_dev, 0);"),
    ("input: word not written", "            memory.write32(body + spec_.device, device, 0);\n            changed = true;", "            changed = true;"),
    ("input: adoption by the word", "if (last_shadow_device_ != 0 && body_device(memory, b.source) == device_id(last_shadow_device_) &&", "if (last_shadow_device_ != 0 && memory.read32(b.source + spec_.device, 0) == device_id(last_shadow_device_) &&"),
    ("input: source device from the word", "if (b.source != 0) b.source_device = body_device(memory, b.source);", "if (b.source != 0) b.source_device = memory.read32(b.source + spec_.device, 0);"),
    ("join: no device", "            body = b.shadow;\n            set_body_device(memory, body, spawn_device_);", "            body = b.shadow;"),
    ("colour: without a shadow", "                if (colour_call(memory, f)) return f;\n                if (place_due_", "                if (place_due_"),
    ("colour: no backoff", "colour_wait_[i] = kColourWait;", "colour_wait_[i] = 0;"),
    ("colour: short backoff", "static constexpr uint32_t kColourWait = 30;", "static constexpr uint32_t kColourWait = 29;"),
    ("colour: mask ignored", "if (asked || ((spec_.colour_mask >> i) & 1u) == 0 || bodies[i] == 0) continue;", "if (asked || bodies[i] == 0) continue;"),
    ("colour: two calls a frame", "if (asked || ((spec_.colour_mask >> i) & 1u) == 0 || bodies[i] == 0) continue;", "if (((spec_.colour_mask >> i) & 1u) == 0 || bodies[i] == 0) continue;"),
    ("colour: always called", "if (memory.read32(bodies[i] + spec_.colour_at, 0) == want[i]) continue;", ""),
    ("colour: wrong order", "const uint32_t bodies[3] = {f.bodies.first, f.bodies.source, f.bodies.shadow};", "const uint32_t bodies[3] = {f.bodies.source, f.bodies.first, f.bodies.shadow};"),
    ("colour: not counted", "            ++colour_sets_;\n", ""),
    ("colour: reset drops the count", "        colour_sets_ = colours;\n", ""),
    ("join: finish twice", "        if (!saved_.armed) return 0;\n        saved_.armed = false;", "        saved_.armed = false;"),
    # yoshi3p-laneC: level start (fresh), intro steps, side place, fall + follow
    ("fresh: no priming", "if (spec_.fresh != 0 && primed_ && source_new", "if (spec_.fresh != 0 && source_new"),
    ("fresh: window short", "first_age_ <= spec_.fresh) {", "first_age_ < spec_.fresh) {"),
    ("fresh: P1 need not be new", "first_age_ <= spec_.fresh) {", "true) {"),
    ("fresh: never expires", "if (fresh_due_ && (f.bodies.source == 0 || source_age_ > spec_.fresh)) fresh_due_ = false;  // too late", ""),
    ("fresh: start_delay applies", "(!fresh && source_age_ < spec_.start_delay)", "source_age_ < spec_.start_delay"),
    ("fresh: delay applies", "if (!fresh && ++wait_ < need) return f;", "if (++wait_ < need) return f;"),
    ("fresh: intro without steps", "spawn_fresh_ = fresh && spec_.step_count != 0;", "spawn_fresh_ = fresh;"),
    ("fresh: after_spawn no intro", "        if (spawn_fresh_) {\n", "        if (false) {\n"),
    ("fresh: kept shadow no intro", "if (fresh_due_ && spec_.step_count != 0 && intro_body_ == 0) {", "if (false) {"),
    ("fresh: kept shadow intro repeats", "                    fresh_due_ = false;\n                    arm_intro", "                    arm_intro"),
    ("side: flag ignored", "if (spec_.side != 0 && intro_first_ != 0) off =", "if (intro_first_ != 0) off ="),
    ("side: z not set", "for (uint32_t i = 0; i < 3; ++i) {\n            const float src", "for (uint32_t i = 0; i < 2; ++i) {\n            const float src"),
    ("side: offset not doubled", "wrf(memory, intro_body_ + spec_.pos + 4 * i, src + off);", "wrf(memory, intro_body_ + spec_.pos + 4 * i, src);"),
    ("steps: copy skipped", "memory.write32(intro_body_ + st.fn, memory.read32(intro_src_ + st.fn, 0), 0);", ""),
    ("steps: virtual as address", "c.fn = st.virt ? memory.read32(memory.read32(intro_body_ + spec_.vtable, 0) + st.fn, 0) : st.fn;", "c.fn = st.fn;"),
    ("steps: 0 virtual called", "                if (c.fn == 0) {\n                    fault = true;", "                if (false) {\n                    fault = true;"),
    ("steps: ret lost", "case Spec::kRet: return ret;", "case Spec::kRet: return 0;"),
    ("steps: src word from me", "case Spec::kSrcWord: return memory.read32(intro_src_ + a.value, 0);", "case Spec::kSrcWord: return memory.read32(intro_body_ + a.value, 0);"),
    ("steps: me word from src", "case Spec::kMeWord: return memory.read32(intro_body_ + a.value, 0);", "case Spec::kMeWord: return memory.read32(intro_src_ + a.value, 0);"),
    ("steps: me address", "case Spec::kMeAddr: return intro_body_ + a.value;", "case Spec::kMeAddr: return a.value;"),
    ("steps: p1 is src", "case Spec::kP1: return intro_first_;", "case Spec::kP1: return intro_src_;"),
    ("steps: const lost", "case Spec::kConst: return a.value;", "case Spec::kConst: return 1;"),
    ("steps: A0 default none", "Arg a0{kMe, 0}, a1{kNone, 0};", "Arg a0{kNone, 0}, a1{kNone, 0};"),
    ("steps: done not counted", "        ++intros_;\n        fall_wait_ = spec_.fall;", "        fall_wait_ = spec_.fall;"),
    ("steps: fault not counted", "        if (fault) {\n            ++intro_faults_;", "        if (fault) {\n"),
    ("fall: never armed", "        ++intros_;\n        fall_wait_ = spec_.fall;", "        ++intros_;"),
    ("fall: one frame early", "--fall_wait_ != 0", "--fall_wait_ > 1"),
    ("fall: fallback is the side spot", "place_at_source(memory, f, -0.5f)", "place_at_source(memory, f, 1.0f)"),
    ("fall: y only", "for (uint32_t i = 0; i < 2; ++i) {\n            const float d", "for (uint32_t i = 1; i < 2; ++i) {\n            const float d"),
    ("fall: NaN ok", "            if (!(d <= lim && d >= -lim)) {\n                if (!place_at_source", "            if (d > lim || d < -lim) {\n                if (!place_at_source"),
    ("fall: not counted", "                ++fallbacks_;\n", ""),
    ("follow: new body follows", "if (spec_.follow == 0 || !same || in_egg_) return false;", "if (spec_.follow == 0 || in_egg_) return false;"),
    ("follow: x only", "if (dx <= lim && dx >= -lim && dy <= lim && dy >= -lim) return false;", "if (dx <= lim && dx >= -lim) return false;"),
    ("follow: one side", "if (dx <= lim && dx >= -lim && dy <= lim && dy >= -lim) return false;", "if (dx <= lim && dy <= lim && dy >= -lim) return false;"),
    ("follow: no offset without a start", "        if (!have_side_) {  // no level-start", "        if (false) {  // no level-start"),
    ("follow: last position kept", "        last_src_[0] = x;\n", ""),
    ("follow: not counted", "        ++follows_;\n", ""),
    ("reset: follows lost", "        follows_ = fls;\n", ""),
    ("reset: fresh starts lost", "        fresh_starts_ = starts;\n", ""),
    ("parse: fall needs place", "if ((s.fall != 0 || s.follow != 0) && s.place == 0)", "if (s.follow != 0 && s.place == 0)"),
    ("parse: follow needs place", "if ((s.fall != 0 || s.follow != 0) && s.place == 0)", "if (s.fall != 0 && s.place == 0)"),
    ("parse: fall needs drop", "if (s.fall != 0 && s.drop == 0)", "if (false)"),
    ("parse: copy args", "if (st.copy && n != 1)", "if (false)"),
    ("parse: call to 0", "if (!st.copy && !st.virt && st.fn == 0)", "if (false)"),
    ("parse: decimal fresh", '{"fresh", &Spec::fresh, 0, 10}', '{"fresh", &Spec::fresh, 0, 16}'),
    ("gap: leash onto P1", "if (gap_x() > 0.0f ? leash_call(memory, f) : place_call(memory, f)) {", "if (place_call(memory, f)) {"),
    ("gap: wrong side", "wrf(memory, f.bodies.shadow + spec_.pos, p1x + (src_left ? gap_x() : -gap_x()));", "wrf(memory, f.bodies.shadow + spec_.pos, p1x + gap_x());"),
    ("gap: tenths", "float g = static_cast<float>(spec_.gap) / 10.0f;", "float g = static_cast<float>(spec_.gap);"),
    ("gap: start distance ignored", "        if (have_side_ && (side_off_[0] >= 0.1f || side_off_[0] <= -0.1f))", "        if (false)"),
    ("gap: leash y not P1's", "            memory.write32(f.bodies.shadow + spec_.pos + 4 * i, memory.read32(f.bodies.first + spec_.pos + 4 * i, 0), 0);", ""),
    ("gap: follow uses the P1 -> P2 distance", "        if (!have_side_ && spec_.gap != 0) {", "        if (false) {"),
    ("gap: follow side", "side_off_[0] = (d < 0.0f ? -1.0f : 1.0f) * static_cast<float>(spec_.gap) / 10.0f;", "side_off_[0] = static_cast<float>(spec_.gap) / 10.0f;"),
    ("lock: no copy", "                memory.write8(f.bodies.shadow + spec_.lock, held, 0);\n                ++lock_syncs_;", "                ++lock_syncs_;"),
    ("lock: every frame", "        if (held != last_held_) {\n            last_held_ = held;", "        {\n            last_held_ = held;"),
    ("lock: new source not reset", "            last_held_ = 0xFF;  // a new source", "            (void)0;  // a new source"),
    ("lock: mirror while free", "        if (held == 0) {\n            face_sent_ = 0xFFFFFFFFu;\n            return false;\n        }", ""),
    ("lock: no facing", "            if (want != face_sent_ && memory.read32(f.bodies.shadow + spec_.face_at, 0) != want) {", "            if (false) {"),
    ("lock: facing from the shadow", "            const uint32_t want = memory.read32(f.bodies.source + spec_.face_at, 0);", "            const uint32_t want = memory.read32(f.bodies.shadow + spec_.face_at, 0) ^ 3;"),
    ("lock: mirror x only", "                            rdf(memory, f.bodies.source + spec_.pos + 4 * i) - side_off_[i];\n            if (!(d <= 0.01f", "                            rdf(memory, f.bodies.source + spec_.pos + 4 * i) - side_off_[i];\n            if (i == 0 && !(d <= 0.01f"),
    ("lock: mirror not counted", "                ++mirrors_;\n", ""),
    ("lock: gap side", "            side_off_[0] = (d < 0.0f ? -1.0f : 1.0f) * gap_x();", "            side_off_[0] = -gap_x();"),
    ("lock: no offset mirrors anyway", "            if (gap_x() <= 0.0f) return false;  // no offset", "            if (false) return false;  // no offset"),
    ("lock: leash while held", "&& !held_now_ &&\n", "&&\n"),
    # yoshi3p int (merge of lanes B + C): the merged leash gate and the bubble-call guard
    ("int: leash ignores the bubble hold", "cooldown_ == 0 && !hold_leash_ && f.bodies.first", "cooldown_ == 0 && f.bodies.first"),
    ("int: bubble over the intro steps", "!f.spawn && !f.intro && same_body", "!f.spawn && same_body"),
    ("int: bubble while held", "same_body && !held;", "same_body;"),
    ("int: bubble over a spawn", "f.call_fn == 0 && !f.spawn && !f.intro", "f.call_fn == 0 && !f.intro"),
    ("int: bubble over a call", "return f.call_fn == 0 && !f.spawn", "return !f.spawn"),
    ("int: bubble on another body", "!f.intro && same_body && !held", "!f.intro && !held"),
    ("int: fall into the egg", "!have_side_ || in_egg_) return false;", "!have_side_) return false;"),
    ("int: follow into the egg", "(spec_.follow == 0 || !same || in_egg_) return", "(spec_.follow == 0 || !same) return"),
    ("int: egg flag ignored", "void set_in_egg(bool egg) { in_egg_ = egg; }", "void set_in_egg(bool egg) { (void)egg; }"),
    ("int: settle not armed", "        settle_left_ = spec_.settle;\n    }", "    }"),
    ("int: settle never ends", "        if (settle_left_ != 0) --settle_left_;\n", ""),
    ("int: settle kept across levels", "            settle_left_ = 0;\n            have_side_", "            have_side_"),
    ("int: settle key ignored", "{\"settle\", &Spec::settle, 0, 10},", ""),
    ("int: held() never", "bool held() const { return held_now_; }", "bool held() const { return false; }"),
    ("lock: held stays", "        held_now_ = false;\n        if (spec_.lock == 0", "        if (spec_.lock == 0"),
    ("lock: checked after follow", "if (lock_check(memory, f) || fall_check(memory, f) || follow_check(memory, f)) return f;", "if (fall_check(memory, f) || follow_check(memory, f)) return f;"),
    ("parse: lock needs place", "if (s.lock != 0 && s.place == 0)", "if (false)"),
    ("parse: face pair", "if ((s.face_fn != 0) != (s.face_at != 0))", "if (s.face_fn != 0 && s.face_at == 0)"),
    ("review: leash cap", "        return spec_.leash != 0 && g > cap ? cap : g;", "        return g;"),
    ("review: face every frame", "            if (want != face_sent_ && memory.read32", "            if (memory.read32"),
    ("review: no release when P2 gone", "                memory.write8(f.bodies.shadow + spec_.lock, 0, 0);\n                ++lock_syncs_;\n            }\n            held_set_ = 0;", "                ++lock_syncs_;\n            }\n            held_set_ = 0;"),
    ("review: release a hold not ours", "            if (held_set_ == f.bodies.shadow && memory.read8", "            if (memory.read8"),
    ("review: new shadow not re-copied", "            held_shadow_ = f.bodies.shadow;\n            last_held_ = 0xFF;", "            held_shadow_ = f.bodies.shadow;"),
    ("review: stage keeps side", "            have_side_ = false;  // review", "            (void)0;  // review"),
    # yoshi3p-panelfix: GamePad fallback (gamepad=1)
    ("gamepad: word ignored", "if (spec_.gamepad != 0 && gamepad_pressed_ && first_device", "if (gamepad_pressed_ && first_device"),
    ("gamepad: P1 on main pad too", "first_device >= 1 && first_device <= 4 && source_device", "first_device <= 4 && source_device"),
    ("gamepad: P2 anywhere", "source_device >= 1 && source_device <= 4 &&", "source_device >= 1 &&"),
    ("gamepad: P1 pad unplugged ok", "            ((connected >> (first_device - 1)) & 1u) && ((connected >> (source_device - 1)) & 1u))", "            ((connected >> (source_device - 1)) & 1u))"),
    ("gamepad: P2 pad unplugged ok", "            ((connected >> (first_device - 1)) & 1u) && ((connected >> (source_device - 1)) & 1u))", "            ((connected >> (first_device - 1)) & 1u))"),
    ("gamepad: id = sentinel", "static uint32_t device_id(uint32_t device) { return device == kGamePad ? 0 : device; }", "static uint32_t device_id(uint32_t device) { return device; }"),
    ("gamepad: write unconverted", "        const uint32_t device = device_id(picked);", "        const uint32_t device = picked;"),
    # reviewfix 01-01
    ("pick: GamePad without a press", "if (spec_.gamepad != 0 && gamepad_pressed_ && first_device", "if (spec_.gamepad != 0 && first_device"),
    ("GamePad joined ignored", "void gamepad_joined() { gamepad_pressed_ = true; }", "void gamepad_joined() {}"),
    ("GamePad press ignored", "                gamepad_pressed_ = true;\n            gamepad_held_ = 0;", "                (void)0;\n            gamepad_held_ = 0;"),
    ("GamePad press with P1 on no KPAD", "k1 && k2 && kpad(d1) && kpad(d2))", "k1 && k2 && kpad(d2))"),
    ("GamePad press with P2 on no KPAD", "k1 && k2 && kpad(d1) && kpad(d2))", "k1 && k2 && kpad(d1))"),
    ("GamePad: nothing held is a press", "else if (gamepad_held_ != 0 && k1", "else if (k1"),
    ("GamePad: P1 on it not forgotten", "if ((k1 && main_pad(d1)) || (k2 && main_pad(d2)))", "if (k2 && main_pad(d2))"),
    ("GamePad: P2 on it not forgotten", "if ((k1 && main_pad(d1)) || (k2 && main_pad(d2)))", "if (k1 && main_pad(d1))"),
    ("GamePad: main pad 5 not the main pad", "return d == 0 || d == 5; };\n            if ((k1", "return d == 0; };\n            if ((k1"),
    ("GamePad: held kept over frames", "            gamepad_held_ = 0;\n        }", "        }"),
    ("GamePad: missing body = on the GamePad", "        if (body == 0) return false;\n        try {\n            if (spec_.input", "        if (body == 0) { *dev = 0; return true; }\n        try {\n            if (spec_.input"),
    ("GamePad: no input object = on the GamePad", "if (spec_.input != 0 && memory.read32(body + spec_.input, 0) == 0) return false;", ""),
    ("GamePad: fault = on the GamePad", "            *dev = body_device(memory, body);\n            return true;\n        } catch (const GuestFault&) {\n            return false;", "            *dev = body_device(memory, body);\n            return true;\n        } catch (const GuestFault&) {\n            *dev = 0;\n            return true;"),
    ("GamePad: P2 unknown arms", "gamepad_held_ != 0 && k1 && k2 && kpad(d1)", "gamepad_held_ != 0 && k1 && kpad(d1)"),
    ("reset forgets the GamePad press", "        gamepad_pressed_ = pad;\n", ""),
    ("follow: source egg ignored", "        if (source_in_egg_) {  // its respawn spot", "        if (false) {  // its respawn spot"),
    ("follow: egg keeps the track", "            track_body_ = 0;\n            return false;\n        }\n        const float x", "            return false;\n        }\n        const float x"),
    ("same body: level ignored", "body == prev_body && stage == prev_stage;", "body == prev_body;"),
    ("same body: body ignored", "return prev_body != 0 && body == prev_body && stage", "return prev_body != 0 && stage"),
    ("same body: none ok", "return prev_body != 0 && body == prev_body", "return body == prev_body"),
]


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    cxx = sys.argv[2] if len(sys.argv) > 2 else os.environ.get("CXX", "clang++")
    if os.environ.get("MUT_LIBS"):
        return run(os.environ["MUT_LIBS"].split(), cxx)
    build = pathlib.Path(sys.argv[1]).resolve()
    ninja = (build / "build.ninja").read_text()
    m = re.search(r"^build nWiiURuntime/shadow_player_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M)
    if not m:
        # the shared build tree may be configured from a tree without this test: any runtime test links the same
        # libraries (the code under test is header-only)
        m = re.search(r"^build nWiiURuntime/mac_pcore_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M) or \
            re.search(r"^build nWiiURuntime/alarm_fire_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M)
    if not m:
        print("no shadow_player_test link rule in build.ninja")
        return 2
    libs = []
    for x in m.group(1).split():
        framework = bool(libs) and libs[-1] in ("-framework", "-weak_framework")
        libs.append(x if framework or x.startswith(("/", "-")) else str(build / x))
    return run(libs, cxx)


def run(libs, cxx):
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="shadow_mut_"))
    inc = tmp / "include"
    shutil.copytree(RT / "include", inc)
    hdr = inc / REL
    original = hdr.read_text()
    exe = tmp / "t"
    flags = ["-std=c++20", "-O1", f"-I{inc}", f"-I{RT.parent / 'nWiiUAnalyzer/include'}",
             f"-I{RT.parent / 'nWiiUAnalyzer/tests'}", f"-I{RT / 'tests'}", "-I/opt/homebrew/include"]

    def test():
        r = subprocess.run([cxx, *flags, str(HERE / "shadow_player_test.cpp"), *libs, "-o", str(exe)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        if r.returncode != 0:
            return "build-fail: " + r.stderr.strip().splitlines()[-1][:120] if r.stderr.strip() else "build-fail"
        return "pass" if subprocess.run([str(exe)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                        timeout=60).returncode == 0 else "fail"

    try:
        base = test()
        assert base == "pass", f"the unmutated test must pass first ({base})"
        killed = 0
        missing = 0
        for name, old, new in MUTANTS:
            if old not in original:
                print(f"MISSING  {name}")
                missing += 1
                continue
            hdr.write_text(original.replace(old, new, 1))
            r = test()
            ok = r == "fail"
            killed += ok
            print(f"{'KILLED ' if ok else 'SURVIVED'} {name} ({r})")
            hdr.write_text(original)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"{killed}/{len(MUTANTS) - missing} killed, {missing} missing")
    return 0 if killed == len(MUTANTS) - missing and missing == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
