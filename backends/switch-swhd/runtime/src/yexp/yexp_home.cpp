// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) yexp_home.h: the write locations and their guard.
#include "yexp_home.h"

#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <vector>

#include "../runtime.h"
#ifdef __SWITCH__
#include <sys/iosupport.h>
#ifndef YEXP_HOME
#define YEXP_HOME "sdmc:/switch/yexp"
#endif
#endif

namespace yexp {
namespace {
std::string& run_dir_ref() {
    static std::string s;
    return s;
}
std::string cwd() {
    char b[1024];
    return getcwd(b, sizeof b) ? b : "";
}
bool below(const std::string& p, const std::string& root) {
    return !root.empty() && p.compare(0, root.size(), root) == 0 && (p.size() == root.size() || p[root.size()] == '/');
}
}  // namespace

const std::string& home_dir() {
#ifdef __SWITCH__
    static const std::string d = YEXP_HOME;
#else
    static const std::string d = cwd();
#endif
    return d;
}
const std::string& run_dir() {
    std::string& r = run_dir_ref();
    if (r.empty()) r = home_dir() + "/logs";
    return r;
}
void set_run_dir(const std::string& dir) { run_dir_ref() = dir; }
std::string run_file(const std::string& name) { return run_dir() + "/" + name; }

std::string normal_path(const std::string& path) {
    std::string p = path, device;
#ifdef __SWITCH__
    if (p.find(':') == std::string::npos) p = !p.empty() && p[0] == '/' ? "sdmc:" + p : cwd() + "/" + p;
    const size_t colon = p.find(':');
    device = p.substr(0, colon + 1);
    p = p.substr(colon + 1);
#else
    if (p.empty() || p[0] != '/') p = cwd() + "/" + p;
#endif
    std::vector<std::string> parts;
    for (size_t at = 0; at < p.size();) {
        size_t e = p.find('/', at);
        if (e == std::string::npos) e = p.size();
        const std::string c = p.substr(at, e - at);
        at = e + 1;
        if (c.empty() || c == ".") continue;
        if (c == "..") {
            if (!parts.empty()) parts.pop_back();
        } else
            parts.push_back(c);
    }
    std::string out = device;
    for (const std::string& c : parts) out += "/" + c;
    return out;
}

bool write_allowed(const std::string& path, const char* what) {
    const std::string p = normal_path(path);
    if (below(p, home_dir()) || below(p, run_dir())) return true;
#ifdef __SWITCH__
    // (yexp30fix) the two files a remote-test agent reads: the run folder's name and the end record (exact paths only)
    if (YEXP_DEV_TOOLS && (p == "sdmc:/nxport/latest.txt" || p == "sdmc:/switch/nxremote/last.txt")) return true;
#endif
#ifndef __SWITCH__
    if (!config::save_dir.empty() && below(p, normal_path(config::save_dir))) return true;  // --save <dir>
#endif
    LOG("[fs] write outside home refused: %s (%s)", p.c_str(), what);
    return false;
}

#ifdef __SWITCH__
// newlib finds a path's file system in devoptab_list: the SD card's entry is replaced by a copy whose writing calls
// ask write_allowed first. Everything goes through it, whoever calls (the runtime, libstdc++, uam, imgui).
namespace {
devoptab_t g_table;
const devoptab_t* g_sd = nullptr;
int refuse(struct _reent* r) {
    r->_errno = EACCES;
    return -1;
}
int guard_open(struct _reent* r, void* f, const char* path, int flags, int mode) {
    if (((flags & O_ACCMODE) != O_RDONLY || (flags & (O_CREAT | O_TRUNC | O_APPEND))) && !write_allowed(path, "open"))
        return refuse(r);
    return g_sd->open_r(r, f, path, flags, mode);
}
int guard_mkdir(struct _reent* r, const char* path, int mode) {
    const std::string p = normal_path(path);
    // the folders above ours may be made when they are missing (they are never written to otherwise)
    if (!below(home_dir(), p) && !below(run_dir(), p) && !write_allowed(path, "mkdir")) return refuse(r);
    return g_sd->mkdir_r(r, path, mode);
}
int guard_unlink(struct _reent* r, const char* path) {
    return write_allowed(path, "remove") ? g_sd->unlink_r(r, path) : refuse(r);
}
int guard_rmdir(struct _reent* r, const char* path) {
    return write_allowed(path, "rmdir") ? g_sd->rmdir_r(r, path) : refuse(r);
}
int guard_rename(struct _reent* r, const char* from, const char* to) {
    return write_allowed(from, "rename from") && write_allowed(to, "rename to") ? g_sd->rename_r(r, from, to) : refuse(r);
}
}  // namespace

void install_write_guard() {
    const int i = FindDevice("sdmc:");
    if (g_sd || i < 0 || !devoptab_list[i]) return;
    g_sd = devoptab_list[i];
    g_table = *g_sd;
    g_table.open_r = guard_open;
    g_table.mkdir_r = guard_mkdir;
    g_table.unlink_r = guard_unlink;
    g_table.rmdir_r = guard_rmdir;
    g_table.rename_r = guard_rename;
    g_table.chmod_r = nullptr;  // (nothing here changes modes or times, or links)
    g_table.utimes_r = nullptr;
    g_table.link_r = nullptr;
    devoptab_list[i] = &g_table;
}
#endif
}  // namespace yexp
