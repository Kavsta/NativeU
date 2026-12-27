// pmharden: these tests use assert(); keep it live in Release (-DNDEBUG) builds.
#undef NDEBUG
#include "runtime/pad_script.h"
#include <cassert>
#include <cstdio>
using nwii::runtime::PadScript;
using nwii::runtime::pad_script_only_value;
int main() {
    // nxslow: NWIIU_PAD_SCRIPT_ONLY is a flag (=0 merges the real pad with the script)
    assert(!pad_script_only_value(nullptr));
    assert(!pad_script_only_value(""));
    assert(!pad_script_only_value("0"));
    assert(pad_script_only_value("1"));
    assert(pad_script_only_value("yes"));
    assert(pad_script_only_value("01"));
    PadScript p;
    assert(p.add_line("100 A 6\n"));
    assert(!p.add_line("# comment\n"));
    assert(p.add_line("200 LSU+LSR 10\n"));
    assert(p.add_line("205 A+LSL 10\n"));
    assert(p.buttons(99) == 0 && p.buttons(100) == 0x8000 && p.buttons(105) == 0x8000 && p.buttons(106) == 0);
    // stick bits never leak into the VPAD button word
    assert(p.buttons(200) == 0);
    float lx, ly, rx, ry;
    PadScript::sticks(p.mask(200), lx, ly, rx, ry);
    assert(lx == 1.f && ly == 1.f && rx == 0.f && ry == 0.f);
    // overlapping LSR (200-209) and LSL (205-214) cancel on x
    PadScript::sticks(p.mask(207), lx, ly, rx, ry);
    assert(lx == 0.f && ly == 1.f);
    assert(p.buttons(207) == 0x8000);
    PadScript::sticks(p.mask(212), lx, ly, rx, ry);
    assert(lx == -1.f && ly == 0.f);
    PadScript::sticks(p.mask(300), lx, ly, rx, ry);
    assert(lx == 0.f && ly == 0.f);
    // analog LS:x:y lines override the digital stick and never press buttons
    assert(p.add_line("400 LS:0.5:-1.0 10\n"));
    assert(!p.add_line("400 LS:bad 10\n"));
    assert(p.buttons(405) == 0 && p.mask(405) == 0);
    assert(p.left_stick(405, lx, ly) && lx == 0.5f && ly == -1.f);
    assert(!p.left_stick(399, lx, ly) && !p.left_stick(410, lx, ly));
    // wwhd3: scripted GamePad touch, screen fractions -> raw panel values
    assert(p.add_line("500 TOUCH:0.25:0.75 4\n"));
    assert(!p.add_line("500 TOUCH:1.5:0.5 4\n") && !p.add_line("500 TOUCH:x 4\n"));
    float tx = -1.f, ty = -1.f;
    assert(p.touch_point(500, tx, ty) && tx == 0.25f && ty == 0.75f);
    assert(p.touch_point(503, tx, ty) && !p.touch_point(504, tx, ty) && !p.touch_point(499, tx, ty));
    assert(p.buttons(501) == 0 && p.mask(501) == 0);  // a touch presses no button
    assert(!p.left_stick(501, lx, ly));
    uint16_t raw_x = 0, raw_y = 0;
    PadScript::touch_raw(0.f, 0.f, raw_x, raw_y);
    assert(raw_x == 0 && raw_y == 4095);  // top-left
    PadScript::touch_raw(1.f, 1.f, raw_x, raw_y);
    assert(raw_x == 4095 && raw_y == 1);  // bottom-right
    PadScript::touch_raw(0.25f, 0.75f, raw_x, raw_y);
    assert(raw_x == 1024 && raw_y == 1025);  // lround as the mouse path
    PadScript::Motion sample;
    assert(!p.motion(100, sample));
    assert(!p.add_line("0 ROT:1:2:3 0"));
    assert(!p.add_line("0 ROT:0:nan:0 5"));
    assert(!p.add_line("0 ROT:0:1:0junk 5"));
    assert(!p.add_line("4294967293 ROT:0:1:0 10"));
    assert(p.add_line("600 ROT:-90:0:0 60"));
    assert(!p.add_line("640 ROT:0:0:0 30"));
    assert(p.add_line("670 ROT:-90:360:0 120"));
    assert(!p.motion(599, sample));
    assert(p.motion(600, sample) && sample.gravity[1] == 1.f);
    assert(p.motion(630, sample) && sample.angle[0] == -.125f && sample.gyro[0] == -.25f);
    assert(p.motion(660, sample) && sample.gravity[2] > .999f && sample.gyro[0] == 0.f);
    assert(p.motion(730, sample) && sample.gyro[1] == .5f && sample.axes[0] < -.999f);
    assert(p.motion(800, sample) && sample.angle[1] == 1.f && sample.gyro[1] == 0.f);
    assert(p.mask(730) == 0 && p.motion(630, sample) && sample.angle[0] == -.125f);
    // nxspeed2 progress markers: relative segments fire in order on game events, captures follow them
    {
        PadScript m;
        assert(m.add_line("10 A 4\n"));                     // absolute
        assert(m.add_line("50 CAPTURE 1\n"));               // absolute capture
        assert(m.add_line("@file:layout/Title\n"));
        assert(m.add_line("30 B 4\n"));                     // title + 30
        assert(m.add_line("40 CAPTURE 2\n"));
        assert(!m.add_line("45 ROT:0:1:0 10\n"));           // rotations stay absolute
        assert(m.add_line("@file:WorldMap\n"));
        assert(m.add_line("0 X 2\n"));                      // map + 0
        assert(!m.add_line("@nocolon\n") && !m.add_line("@file:\n"));
        assert(m.markers() == 2 && m.captures() == 2);
        assert(m.buttons(11) == 0x8000 && m.capture_at(49) == -1 && m.capture_at(50) == 1 && m.capture_at(50) == -1);
        assert(m.buttons(1000) == 0 && m.capture_at(1040) == -1);  // marker 1 not fired: nothing relative
        // marker 2 is not armed before marker 1 (order)
        assert(m.note("file", "vol/content/WorldMap.gfa") == 0);
        assert(m.note("save", "layout/Title") == 0);              // wrong kind
        assert(m.note("file", "vol/content/layout/Title.arc") == 1);
        assert(m.note("file", "vol/content/layout/Title.arc") == 0);  // fires once
        assert(m.buttons(500) == 0);   // first pad read after the event resolves the base: 500
        uint32_t b = 0;
        assert(m.segment_base(1, b) && b == 500);
        assert(m.buttons(529) == 0 && m.buttons(530) == 0x4000 && m.buttons(533) == 0x4000 && m.buttons(534) == 0);
        assert(m.capture_at(539) == -1 && m.capture_at(542) == 2 && m.capture_at(543) == -1);  // late query still fires once
        assert(!m.segment_base(2, b));
        assert(m.note("file", "vol/content/env/WorldMap/x.bfres") == 2);
        assert(m.mask(777) == 0x2000 && m.buttons(777) == 0x2000 && m.buttons(779) == 0);
        // segment 1's lines stop once marker 2 fired (B at title+30 would be at 530; a late one would be cut)
        assert(m.buttons(778) == 0x2000 && (m.mask(778) & 0x4000) == 0);
        {
            PadScript c;
            assert(c.add_line("0 A 1000\n"));               // absolute A held from 0
            assert(c.add_line("@file:title\n"));
            assert(c.add_line("0 B 10\n"));
            assert(c.buttons(5) == 0x8000);
            assert(c.note("file", "x/title.arc") == 1);
            assert(c.buttons(20) == 0x4000);                  // A cut at the marker (base 20), B starts
        }
        // a copy (the runtime keeps a static) shares the progress
        PadScript copy = m;
        assert(copy.buttons(778) == 0x2000);
    }
    std::puts("pad_script_test ok");
    return 0;
}
