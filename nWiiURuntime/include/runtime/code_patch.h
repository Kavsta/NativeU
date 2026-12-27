#pragma once
// map60 2026-12-22: runtime guest code patches (Cemu graphic-pack style
// "ADDR = new instruction"), installed without regenerating the export.
//
// A static recompiler bakes the original instruction into the recompiled block,
// so writing a new word into guest memory alone changes nothing. The patch
// therefore also publishes the address to the patch guard
// (runtime/patch_guard.h): every recompiled block that covers it refuses at
// entry (range_has_patch, already emitted in every generated block and chained
// edge) and the executor's interpreter runs that block from guest memory, with
// the new word. Cost: one interpreted block per call of the patched code; every
// other block keeps the one-compare fast path.
//
// Rows are generic data (no game code here). A patch NAME is defined by
//   NWIIU_CODE_PATCH_<NAME> = "ADDR:OLD>NEW[;ADDR:OLD>NEW...]"   (hex words)
// usually from the title config's env profile ([env_profile.<title>], so the
// game's addresses live with the game), or from env.txt on Switch. It is
// installed only when enabled, by
//   NWIIU_<NAME>=1                    (e.g. NWIIU_MAP60=1), or
//   NWIIU_CODE_PATCHES=name[,name...] (or `all`)
// and only when EVERY word at ADDR equals OLD (all-or-nothing): another game
// version or title installs nothing and logs `CODEPATCH x NOT installed`.
//
// Save states: the state's code pages and its guest-layout hash are taken on
// the ORIGINAL words (Unapplied guard around capture/restore, restore_original
// in the layout hash), so states move freely between patched and unpatched
// runs; the patch is re-applied after a restore.
#include "runtime/memory.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::code_patch {

struct Word {
    uint32_t address = 0;
    uint32_t old_word = 0;
    uint32_t new_word = 0;
};
struct Patch {
    std::string name;  // lower case
    std::vector<Word> words;
};

// "02B38D7C:41800020>48000020;..." (spaces allowed, `,` or `;` between words).
// Throws std::runtime_error (message names the patch) when malformed: odd
// address, bad hex, empty, duplicate address.
Patch parse(std::string_view name, std::string_view spec);

// Pure gate logic (tested). own = value of NWIIU_<NAME>, list = NWIIU_CODE_PATCHES.
bool enabled_in(const char* own, const char* list, std::string_view name);

// Checks every word, writes the new ones and publishes the addresses to the
// patch guard. Returns false (memory unchanged) when a word differs or is
// unmapped. Logs one CODEPATCH line either way.
bool install(GuestMemory& memory, const Patch& patch);

// Scans the environment for NWIIU_CODE_PATCH_<NAME> rows and installs the
// enabled ones. A malformed row is logged and skipped. Returns the count.
size_t install_from_env(GuestMemory& memory);

// Installed words (all patches), for tests and logs.
std::vector<Word> installed();

// Put the original / patched words back (code pages are written with patch32,
// which ignores the page's write permission). Only words currently holding the
// other value are touched.
void revert(GuestMemory& memory);
void reapply(GuestMemory& memory);

// Rewrites installed words inside one 4 KiB page copy (page_address = the
// page's guest address) back to their original values.
void restore_original(uint32_t page_address, uint8_t* page);

// RAII: original words in memory for the scope (save-state capture/restore).
class Unapplied {
public:
    explicit Unapplied(GuestMemory& memory) : memory_(memory) { revert(memory_); }
    ~Unapplied() { reapply(memory_); }
    Unapplied(const Unapplied&) = delete;
    Unapplied& operator=(const Unapplied&) = delete;

private:
    GuestMemory& memory_;
};

// Tests: forget every installed patch and clear the published guard set.
void reset_for_tests();

}  // namespace nwii::runtime::code_patch
