// The translator on the PC: a game's code as an object file, for the NRO that has its game inside (tools/switch/build_switch.py --fast)
#pragma once
#include <map>

#include "emit.h"

namespace translator {

// a run of functions and where its words are in the module
struct Piece {
    u32 first = 0, count = 0;  // functions (Program::keys)
    Code code;
    u64 at = 0;  // in words (the module's: not used by the object)
};

// Writes `out`, an AArch64 ELF object with what the recompiler's C has (gen.py's table.c): the functions and guest_entries, guest_classes,
// guest_cros... The linker places it and joins it to the runtime. False with the reason in `why`.
bool write_object(const Program &p, std::vector<Piece> &pieces, const std::vector<Code::Entry> &entries, const std::map<std::string, u32> &classes,
                  const std::string &out, u64 &bytes, std::string &why);

}  // namespace translator
