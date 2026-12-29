// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) the content pack behind the coreinit FS calls: yexp_cpak_fs.h
#include "yexp_cpak_fs.h"

#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "../runtime.h"
#include "../write_watch.h"
#include "../yexp/yexp_guest_io.h"
#include "../yexp/yexp_stats.h"
#include "yexp_cpak.h"

void scbl_note_host_write(const char* what, uint32_t dst, uint32_t n, uint32_t lr);  // scbl/heap_check.cpp

namespace yexp_cpak_fs {
namespace {

enum : int32_t { FS_OK = 0, FS_END = -2, FS_NOT_FOUND = -6, FS_NOT_DIR = -8, FS_ACCESS_ERROR = -10 };

// handles of the pack's files and directories; fs.cpp counts its own up from 1
constexpr uint32_t kHandleBase = 0x59000000u;

struct File {
    uint32_t file;
    uint64_t pos;
};
struct Dir {
    std::vector<yexp::ContentPack::Entry> entries;
    size_t next = 0;
};

std::once_flag g_once;
yexp::ContentPack* g_pack = nullptr;  // set once, lives to the end (guest threads may read at exit)
std::string g_root;                   // <game>/content
std::mutex g_mutex;                   // the handle tables
std::unordered_map<uint32_t, File> g_files;
std::unordered_map<uint32_t, Dir> g_dirs;
uint32_t g_next = kHandleBase;
std::atomic<uint64_t> g_opens{0}, g_reads{0}, g_bytes{0};

bool is_file_path(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

void load() {
    g_root = config::game_dir + "/content";
    const char* e = getenv("YEXP_FS_CPAK");
    if (e && !strcmp(e, "0")) {
        LOG("[fs] content pack switched off (YEXP_FS_CPAK=0)");
        return;
    }
    std::string index;
    if (e && *e && strcmp(e, "1") != 0) {
        index = e;
    } else {
        for (const std::string& at : {config::game_dir + "/content.cpak", g_root + "/content.cpak"})
            if (is_file_path(at)) {
                index = at;
                break;
            }
        if (index.empty()) {  // (pmcs-exp) a .wua archive: YEXP_FS_WUA=<path>, or <game>/content.wua; else loose files
            const char* w = getenv("YEXP_FS_WUA");
            const std::string wua = w && *w ? std::string(w) : config::game_dir + "/content.wua";
            if (!(w && !strcmp(w, "0")) && is_file_path(wua)) {
                auto pack = yexp::ContentPack::open_wua(wua, [](const std::string& s) { LOG("[fs] %s", s.c_str()); });
                if (!pack) return;
                LOG("[fs] content from the archive %s: %u files, %u dirs, %llu bytes", wua.c_str(), pack->files(),
                    pack->dirs(), (unsigned long long)pack->total_bytes());
                g_pack = pack.release();
                YEXP_MARK_EXTERN("cpak_opens", g_opens);
                YEXP_MARK_EXTERN("cpak_reads", g_reads);
                YEXP_MARK_EXTERN("cpak_read_bytes", g_bytes);
            }
            return;
        }
    }
    auto pack = yexp::ContentPack::open(index, true, [](const std::string& s) { LOG("[fs] %s: using loose files", s.c_str()); });
    if (!pack) return;
    LOG("[fs] content pack %s: version %u, %u files, %u dirs, %u parts, %llu bytes", index.c_str(), pack->version(),
        pack->files(), pack->dirs(), pack->parts(), (unsigned long long)pack->total_bytes());
    g_pack = pack.release();
    YEXP_MARK_EXTERN("cpak_opens", g_opens);
    YEXP_MARK_EXTERN("cpak_reads", g_reads);
    YEXP_MARK_EXTERN("cpak_read_bytes", g_bytes);
}

// the path below content/ ("" for content itself), "." and ".." resolved; false when `host` is not below content/
bool relative(const std::string& host, std::string& rel) {
    init();
    if (!g_pack || host.compare(0, g_root.size(), g_root) != 0) return false;
    if (host.size() > g_root.size() && host[g_root.size()] != '/') return false;
    std::vector<std::string> parts;
    for (size_t pos = g_root.size(); pos < host.size();) {
        size_t e = host.find('/', pos);
        if (e == std::string::npos) e = host.size();
        const std::string comp = host.substr(pos, e - pos);
        pos = e + 1;
        if (comp.empty() || comp == ".") continue;
        if (comp == "..") {
            if (parts.empty()) return false;
            parts.pop_back();
        } else {
            parts.push_back(comp);
        }
    }
    rel.clear();
    for (const std::string& p : parts) rel += (rel.empty() ? "" : "/") + p;
    return true;
}

void fill_stat(uint32_t out, bool dir, uint64_t size) {  // as fs.cpp fill_stat
    memset(mem::ptr(out), 0, 0x64);
    st32(out + 0x00, dir ? 0x80000000u : 0x01000000u);
    st32(out + 0x04, 0x666);
    st32(out + 0x10, dir ? 0 : (uint32_t)size);
    st32(out + 0x14, dir ? 0 : (uint32_t)size);
}

bool find_file(uint32_t h, File& out) {
    if (h < kHandleBase) return false;
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_files.find(h);
    if (it == g_files.end()) return false;
    out = it->second;
    return true;
}

void move_to(uint32_t h, uint64_t pos) {
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_files.find(h);
    if (it != g_files.end()) it->second.pos = pos;
}

// FSReadFile / FSReadFileWithPos: elements read, the handle's position behind them
void do_read(Cpu* c, const char* what, uint32_t h, const File& f, uint64_t pos, uint32_t dst, uint32_t size, uint32_t count) {
    if (size == 0) { ret(c, 0); return; }
    const uint64_t want = std::min<uint64_t>((uint64_t)size * count, 0x100000000ull - dst);
    int64_t n;
    {
        BlockingScope blocked;  // the calling thread waits for the card; others on its core run
        wwatch::HostWrite w(dst, (uint32_t)want);
        // (pmcs-hwfix) through a host bounce buffer: the console unmaps an IPC buffer's pages while the read runs,
        // and the render thread faulted on guest pages under a load (yexp/yexp_guest_io.h)
        if (uint8_t* b = yexp::guest_io::buffer())
            n = yexp::guest_io::read_bounced(
                [&](uint64_t at, uint8_t* buf, size_t part) { return g_pack->read(f.file, pos + at, buf, part); },
                mem::ptr(dst), want, b, yexp::guest_io::buffer_size());
        else
            n = g_pack->read(f.file, pos, mem::ptr(dst), want);
    }
    if (n < 0) {
        LOG("[fs] content pack read error (file %u, offset %llu, %llu bytes)", f.file, (unsigned long long)pos,
            (unsigned long long)want);
        ret(c, (uint32_t)FS_ACCESS_ERROR);
        return;
    }
    move_to(h, pos + (uint64_t)n);
    g_reads.fetch_add(1, std::memory_order_relaxed);
    g_bytes.fetch_add((uint64_t)n, std::memory_order_relaxed);
    scbl_note_host_write(what, dst, (uint32_t)n, c->lr);
    ret(c, (uint32_t)((uint64_t)n / size));
}

}  // namespace

void init() { std::call_once(g_once, load); }
bool ready() { return g_pack != nullptr; }

bool open_file(const std::string& host, const std::string& mode, uint32_t out_handle, int32_t& result) {
    std::string rel;
    if (!relative(host, rel)) return false;
    yexp::ContentPack::Info info{};
    if (mode.find_first_of("wa+") != std::string::npos) {
        result = FS_ACCESS_ERROR;
    } else if (!g_pack->stat(rel, info) || info.dir) {
        result = FS_NOT_FOUND;
    } else {
        std::lock_guard<std::mutex> lk(g_mutex);
        const uint32_t h = g_next++;
        g_files[h] = {info.file, 0};
        st32(out_handle, h);
        g_opens.fetch_add(1, std::memory_order_relaxed);
        result = FS_OK;
    }
    TRACE("[fs] pack open %s (%s) -> %d", rel.c_str(), mode.c_str(), result);
    return true;
}

bool stat_path(const std::string& host, uint32_t out_stat, int32_t& result) {
    std::string rel;
    if (!relative(host, rel)) return false;
    yexp::ContentPack::Info info{};
    if (g_pack->stat(rel, info)) {
        fill_stat(out_stat, info.dir, info.size);
        result = FS_OK;
    } else {
        result = FS_NOT_FOUND;
    }
    return true;
}

bool open_dir(const std::string& host, uint32_t out_handle, int32_t& result) {
    std::string rel;
    if (!relative(host, rel)) return false;
    Dir d;
    if (!g_pack->list(rel, d.entries)) {
        result = FS_NOT_FOUND;
    } else {
        std::lock_guard<std::mutex> lk(g_mutex);
        const uint32_t h = g_next++;
        g_dirs[h] = std::move(d);
        st32(out_handle, h);
        result = FS_OK;
    }
    TRACE("[fs] pack opendir %s -> %d", rel.c_str(), result);
    return true;
}

// (client, cmd, handle, error mask)
bool close_file(Cpu* c) {
    if (arg(c, 2) < kHandleBase) return false;
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_files.erase(arg(c, 2))) return false;
    ret(c, FS_OK);
    return true;
}

// (client, cmd, dst, size, count, handle, flag, error mask)
bool read_file(Cpu* c) {
    const uint32_t h = arg(c, 5);
    File f{};
    if (!find_file(h, f)) return false;
    do_read(c, "FSReadFile", h, f, f.pos, arg(c, 2), arg(c, 3), arg(c, 4));
    return true;
}

// (client, cmd, dst, size, count, pos, handle, flag, error mask)
bool read_file_with_pos(Cpu* c) {
    const uint32_t h = arg(c, 6);
    File f{};
    if (!find_file(h, f)) return false;
    do_read(c, "FSReadFileWithPos", h, f, arg(c, 5), arg(c, 2), arg(c, 3), arg(c, 4));
    return true;
}

// (client, cmd, handle, pos, error mask)
bool set_pos(Cpu* c) {
    File f{};
    if (!find_file(arg(c, 2), f)) return false;
    move_to(arg(c, 2), arg(c, 3));
    ret(c, FS_OK);
    return true;
}

// (client, cmd, handle, pos*, error mask)
bool get_pos(Cpu* c) {
    File f{};
    if (!find_file(arg(c, 2), f)) return false;
    st32(arg(c, 3), (uint32_t)f.pos);
    ret(c, FS_OK);
    return true;
}

bool is_eof(Cpu* c) {
    File f{};
    if (!find_file(arg(c, 2), f)) return false;
    ret(c, f.pos >= g_pack->file_size(f.file) ? (uint32_t)FS_END : (uint32_t)FS_OK);
    return true;
}

// (client, cmd, handle, FSStat*, error mask)
bool stat_file(Cpu* c) {
    File f{};
    if (!find_file(arg(c, 2), f)) return false;
    fill_stat(arg(c, 3), false, g_pack->file_size(f.file));
    ret(c, FS_OK);
    return true;
}

bool close_dir(Cpu* c) {
    if (arg(c, 2) < kHandleBase) return false;
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_dirs.erase(arg(c, 2))) return false;
    ret(c, FS_OK);
    return true;
}

// (client, cmd, handle, FSDirEntry*, error mask): FSStat (0x64 bytes), then the name
bool read_dir(Cpu* c) {
    if (arg(c, 2) < kHandleBase) return false;
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_dirs.find(arg(c, 2));
    if (it == g_dirs.end()) return false;
    Dir& d = it->second;
    if (d.next >= d.entries.size()) {
        ret(c, (uint32_t)FS_END);
        return true;
    }
    const auto& e = d.entries[d.next++];
    const uint32_t out = arg(c, 3);
    fill_stat(out, e.dir, e.size);
    mem::write_cstr(out + 0x64, e.name, 256);
    ret(c, FS_OK);
    return true;
}

bool rewind_dir(Cpu* c) {
    if (arg(c, 2) < kHandleBase) return false;
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_dirs.find(arg(c, 2));
    if (it == g_dirs.end()) return false;
    it->second.next = 0;
    ret(c, FS_OK);
    return true;
}

}  // namespace yexp_cpak_fs
