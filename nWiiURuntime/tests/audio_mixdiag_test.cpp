// Synthetic tests for the AX diagnostics (runtime/audio_mixdiag.h): AX production gaps, mix energy in dBFS,
// per-voice route change log.
#include "runtime/audio_mixdiag.h"
#include "test_support.h"

#include <cmath>
#include <string>

namespace {
using namespace nwii::runtime::audiodiag;

void test_gap() {
    AxGap g;
    test::require(g.take_max() == 0 && g.long_gaps() == 0, "empty gap");
    g.record(1'000'000);  // first frame: no gap
    test::require(g.take_max() == 0, "first record is no gap");
    g.record(4'000'000);   // 3 ms
    g.record(20'000'000);  // 16 ms
    g.record(23'000'000);  // 3 ms
    test::require(g.take_max() == 16'000'000, "max gap = 16 ms");
    test::require(g.take_max() == 0, "take resets the window");
    test::require(g.long_gaps() == 0, "no gap over 50 ms yet");
    g.record(23'000'000 + AxGap::kLongNs);  // exactly 50 ms: not over
    test::require(g.long_gaps() == 0, "50 ms is not over 50 ms");
    g.record(23'000'000 + AxGap::kLongNs + 700'000'000);  // a 700 ms load stall
    test::require(g.long_gaps() == 1, "700 ms stall counted");
    test::require(g.take_max() == 700'000'000, "stall is the max");
    g.record(5);  // clock went back: ignored, no huge unsigned gap
    test::require(g.take_max() == 0 && g.long_gaps() == 1, "backwards clock ignored");
}

void test_dbfs() {
    test::require(dbfs(0, 100) == -99.0, "silence");
    test::require(dbfs(5, 0) == -99.0, "no samples");
    // full-scale square wave: rms 32768 -> 0 dBFS
    test::require(std::fabs(dbfs(32768.0 * 32768.0 * 10, 10)) < 1e-9, "full scale 0 dB");
    // half amplitude: -6.02 dB
    test::require(std::fabs(dbfs(16384.0 * 16384.0 * 4, 4) + 6.0206) < 1e-3, "half scale -6 dB");
    test::require(dbfs(1e-30, 1) == -99.0, "floor at -99");
    test::require(dbfs(std::nan(""), 1) == -99.0, "NaN energy reads as silence");
}

void test_energy_line() {
    MixEnergy e;
    for (int i = 0; i < 10; ++i) {
        e.add(MixEnergy::kTv + 4, 16384);  // centre channel only
        e.add(MixEnergy::kDrc0 + 0, 32768);
        e.add(MixEnergy::kDrc1 + 3, 16384);
        e.add(MixEnergy::kAux + 2, 32768);
    }
    for (int i = 0; i < 40; ++i) e.add(MixEnergy::kOut, 8192);  // host side counts its own samples
    for (int i = 0; i < 20; ++i) e.add(MixEnergy::kDrcFinal + 1, 16384);
    e.drcf_samples = 20;
    e.samples = 10;
    e.out_samples = 40;
    e.frames = 7;
    const std::string line = e.line();
    test::require(line.find("AX-MIX frames=7 ") == 0, "line prefix");
    test::require(line.find("tv_db=-99.0,-99.0,-99.0,-99.0,-6.0,-99.0 ") != std::string::npos, "centre only: " + line);
    test::require(line.find("drc0_db=0.0,-99.0,-99.0,-99.0 ") != std::string::npos, "drc0 L full scale: " + line);
    test::require(line.find("drc1_db=-99.0,-99.0,-99.0,-6.0 ") != std::string::npos, "drc1 last channel: " + line);
    test::require(line.find("aux_db=-99.0,-99.0,0.0 ") != std::string::npos, "aux C: " + line);
    test::require(line.find("drcfinal_db=-99.0,-6.0") != std::string::npos, "DRC final R: " + line);
    test::require(line.find("out_db=-12.0,-99.0") != std::string::npos, "host out L -12 dB: " + line);
}

void test_voice_log() {
    VoiceLog<4> log;
    VoiceRoute a;
    a.volume = 0x8000;
    a.tv = {0x8000, 0x8000, 0, 0, 0, 0};
    test::require(log.changed(1, a), "first sight prints");
    test::require(!log.changed(1, a), "same route is quiet");
    VoiceRoute b = a;
    b.drc[0] = 0x4000;
    test::require(log.changed(1, b), "DRC gain change prints");
    test::require(log.changed(2, b), "other voice prints on its own");
    test::require(!log.changed(4, a) && !log.changed(99, a), "index past the array is ignored");
    log.forget(1);
    test::require(log.changed(1, b), "forgotten voice prints again");
    test::require(log.printed() == 4, "printed count");
    const std::string line = voice_line(3, 0x0000, 32000, b);
    test::require(line == "AX-VOICE v=3 fmt=0000 rate=32000 vol=8000 tv=8000,8000,0000,0000,0000,0000 "
                          "drc0=4000,0000,0000,0000 aux=0,0,0", "voice line: " + line);
    VoiceLog<2> cap;
    VoiceRoute r;
    uint32_t n = 0;
    for (uint32_t i = 0; i < VoiceLog<2>::kMaxVoiceLines + 10; ++i) {
        r.volume = static_cast<uint16_t>(i);
        n += cap.changed(i & 1, r);
    }
    test::require(n == VoiceLog<2>::kMaxVoiceLines, "line cap holds");
}
}  // namespace

int main() {
    test_gap();
    test_dbfs();
    test_energy_line();
    test_voice_log();
    return 0;
}
