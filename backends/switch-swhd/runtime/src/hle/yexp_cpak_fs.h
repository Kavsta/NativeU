// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) /vol/content served from a content pack (yexp_cpak.h): the call-outs of hle/fs.cpp.
// Active when <game>/content.cpak (the card layout: next to code/ and meta/) or <game>/content/content.cpak exists;
// YEXP_FS_CPAK=0 switches it off, YEXP_FS_CPAK=<path of another content.cpak> names another index. A damaged index or a
// missing part is logged and the loose files are used. With a pack in use it is the whole content tree: there is no
// per-file fallback to loose files, and opens for writing fail.
#pragma once
#include <cstdint>
#include <string>

struct Cpu;

namespace yexp_cpak_fs {

bool ready();  // (A) after init: a pack is in use
void init();  // once, after config::game_dir is set; also done by the first content access

// `host` is the loose host path of the guest path (fs.cpp host_path_exact). True when the pack handled the call
// (it is under <game>/content and a pack is in use): `result` is then the FSStatus.
bool open_file(const std::string& host, const std::string& mode, uint32_t out_handle, int32_t& result);
bool stat_path(const std::string& host, uint32_t out_stat, int32_t& result);
bool open_dir(const std::string& host, uint32_t out_handle, int32_t& result);

// calls on a handle: true when the handle is the pack's (the guest result is then set)
bool close_file(Cpu* c);
bool read_file(Cpu* c);
bool read_file_with_pos(Cpu* c);
bool set_pos(Cpu* c);
bool get_pos(Cpu* c);
bool is_eof(Cpu* c);
bool stat_file(Cpu* c);
bool close_dir(Cpu* c);
bool read_dir(Cpu* c);
bool rewind_dir(Cpu* c);

}  // namespace yexp_cpak_fs
