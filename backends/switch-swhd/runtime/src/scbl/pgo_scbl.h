// (scbl-nx) the profile counters of a training build (SCBL_PGO=GEN) to the SD card; no-ops in every other build
#pragma once

namespace pgo {
bool training();             // this is an instrumented training build
void dump(const char* why);  // write the counters to sdmc:/switch/scbl/pgo and zero them
void dump_now(const char* why);  // (swhd-base port) the same, on this thread, before returning
void tick();                 // once a frame: the automatic dump every SCBL_PGO_AUTO seconds
}  // namespace pgo
