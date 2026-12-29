// coreinit FS and nn_save: map Wii U volume paths onto host directories.
//   /vol/content/...  -> <game>/content/...
//   /vol/code/...     -> <game>/code/...
//   /vol/meta/...     -> <game>/meta/...
//   /vol/save/...     -> <save dir>/...
#include <dirent.h>
#include <sys/stat.h>
#include <cstring>
#include <filesystem>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#ifndef _WIN32
#include <strings.h>
#endif
#include <chrono>
#include <mutex>
#include <thread>
#include <string>
#include <unordered_map>

#include "../runtime.h"
#if defined(__SWITCH__) && defined(YEXP_HOME)
#include "../yexp/lab_frames.h"
#endif
#include "../write_watch.h"
#include "fs_problems.h"  // (this fork, #47)
#include "save_root.h"
#include "../yexp/yexp_route.h"  // (yoshi-exp F)
namespace yexp { void prof_file_open(const std::string& path); }  // (yoshi-exp swaptest)
namespace yexp { void mode_file_open(const std::string& path); }  // (yexp30fix) yexp/yexp_level30_switch.cpp
namespace yexp { void exit_file_open(const std::string& path); }  // (yexp30fix) yexp/yexp_exit_switch.cpp
#include "yexp_cpak_fs.h"  // (yoshi-exp E) /vol/content from a content pack
#include "../yexp/yexp_home.h"  // (yoshi-exp A) where writes may go
#include "../yexp/yexp_guest_io.h"  // (pmcs-hwfix) guest memory I/O through a host bounce buffer

namespace render { uint64_t frame_count(); }  // (yoshi-exp) for scene_mark

namespace hle_fs {
namespace {
std::mutex g_save_root_mutex;
std::string g_save_root;
std::atomic<bool> g_save_root_set{false};  // an override is set (the world editor's test mode): only then the lock
}  // namespace
void set_save_root(const std::string& dir) {
    std::lock_guard<std::mutex> lk(g_save_root_mutex);
    g_save_root = dir;
    g_save_root_set.store(!dir.empty(), std::memory_order_release);
}
std::string save_root() {
    if (!g_save_root_set.load(std::memory_order_acquire)) return config::save_dir;
    std::lock_guard<std::mutex> lk(g_save_root_mutex);
    return g_save_root.empty() ? config::save_dir : g_save_root;
}
}  // namespace hle_fs

namespace {

enum FSStatus : int32_t {
    FS_OK = 0,
    FS_END = -2,
    FS_EXISTS = -5,
    FS_NOT_FOUND = -6,
    FS_NOT_FILE = -7,
    FS_NOT_DIR = -8,
    FS_ACCESS_ERROR = -10,
};

struct OpenFile {
    FILE* f;
    std::string path;  // guest path
    std::string mode;
    std::string host;
};
struct OpenDir {
    DIR* d;
    std::string path;  // host path
    std::string gpath;
    uint32_t read = 0;  // entries returned so far
};

std::mutex g_fs_mutex;
std::unordered_map<uint32_t, OpenFile> g_files;
std::unordered_map<uint32_t, OpenDir> g_dirs;
uint32_t g_next_handle = 1;

// host file system calls and their time (fs_stats: the renderer's stats and hitch reports). Each
// call releases the caller's emulated core while the host works: on the Switch an SD card access
// can take milliseconds, and another guest thread of that core (the audio ones on core 0) runs.
std::atomic<uint64_t> g_fs_calls{0}, g_fs_ns{0};
struct HostFsCall : BlockingScope {
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    ~HostFsCall() {
        g_fs_calls.fetch_add(1, std::memory_order_relaxed);
        g_fs_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count(),
                          std::memory_order_relaxed);
    }
};

std::string host_path_exact(const std::string& guest) {
    std::string p = guest;
    // (yoshi-exp, A for B to review) Yoshi's file layer asks for "vol/content/..." without the leading slash
    // and cwd + name: FSGetCwd's "/vol/content" + "sound/..." = "/vol/contentsound/..."
    if (p.compare(0, 4, "vol/") == 0) p.insert(0, 1, '/');
    if (p.compare(0, 12, "/vol/content") == 0 && p.size() > 12 && p[12] != '/') p.insert(12, 1, '/');
    auto map = [&](const char* prefix, const std::string& root) -> bool {
        size_t n = strlen(prefix);
        if (p.compare(0, n, prefix) == 0) {
            p = root + p.substr(n);
            return true;
        }
        return false;
    };
    if (map("/vol/content", config::game_dir + "/content")) return p;
    if (map("/vol/code", config::game_dir + "/code")) return p;
    if (map("/vol/meta", config::game_dir + "/meta")) return p;
    if (map("/vol/save", hle_fs::save_root())) return p;
    if (!p.empty() && p[0] != '/') return config::game_dir + "/content/" + p;  // relative to cwd (/vol/content)
    // (yoshi-exp A) any other volume (/vol/storage_mlc01/...: other titles' shared data) is ours, never the game folder's
    if (p.compare(0, 5, "/vol/") == 0) return yexp::home_dir() + p;
    return config::game_dir + p;
}

#ifndef _WIN32
// Wii U volumes are case-insensitive (the game asks for Common/Audiores, the disc folder is AudioRes);
// case-sensitive host file systems (Linux, case-sensitive APFS) need the path resolved one component
// at a time. Exact matches cost one stat(); resolved directories are cached. Components that don't
// exist yet (new save files) keep the guest's spelling.
std::string resolve_case(const std::string& p) {
    struct stat st;
    if (stat(p.c_str(), &st) == 0) return p;
    static std::mutex mu;
    static std::unordered_map<std::string, std::string> dirs;  // lower-cased dir path -> host dir path
    std::lock_guard<std::mutex> lk(mu);
    auto lower = [](std::string s) { for (char& ch : s) ch = (char)tolower((unsigned char)ch); return s; };
    std::string cur = p.compare(0, 1, "/") == 0 ? "/" : "";
    size_t pos = cur.size();
    while (pos <= p.size()) {
        size_t e = p.find('/', pos);
        if (e == std::string::npos) e = p.size();
        std::string comp = p.substr(pos, e - pos);
        pos = e + 1;
        if (comp.empty()) { if (e == p.size()) break; continue; }
        std::string base = cur.empty() ? "" : (cur == "/" ? "/" : cur + "/");
        std::string cand = base + comp;
        std::string key = lower(cand);
        if (auto it = dirs.find(key); it != dirs.end()) { cur = it->second; continue; }
        if (stat(cand.c_str(), &st) != 0) {
            std::string found;
            if (DIR* d = opendir(cur.empty() ? "." : cur.c_str())) {
                while (dirent* de = readdir(d))
                    if (!strcasecmp(de->d_name, comp.c_str())) { found = de->d_name; break; }
                closedir(d);
            }
            if (found.empty()) return cand + (e < p.size() ? p.substr(e) : "");  // not there: keep the rest as asked
            cand = base + found;
        }
        if (e < p.size()) dirs[key] = cand;  // only directories are cached
        cur = cand;
    }
    return cur;
}
#endif

std::string host_path(const std::string& guest) {
#ifdef _WIN32
    return host_path_exact(guest);  // Windows file systems are case-insensitive
#else
    return resolve_case(host_path_exact(guest));
#endif
}

std::string read_path(const std::string& guest, const std::string& = "rb") { return host_path(guest); }

void make_parent_dirs(const std::string& path) {
    if (!yexp::write_allowed(path, "mkdir")) return;
    std::error_code ec; std::filesystem::create_directories(std::filesystem::path(path).parent_path(),ec);
}

void fill_stat(uint32_t out, const struct stat& st, uint64_t size = UINT64_MAX) {
    memset(mem::ptr(out), 0, 0x64);
    bool dir = S_ISDIR(st.st_mode);
    if (size == UINT64_MAX) size = (uint64_t)st.st_size;
    st32(out + 0x00, dir ? 0x80000000u : 0x01000000u);
    st32(out + 0x04, 0x666);
    st32(out + 0x10, dir ? 0 : (uint32_t)size);
    st32(out + 0x14, dir ? 0 : (uint32_t)size);
}

// (yoshi-exp) which part of the game a log's lines belong to: the files that mark one, as they are opened
void scene_mark(const std::string& gpath) {
    static constexpr const char* kMarks[] = {"title.arc", "file_select.arc", "play_style_window.arc", "WORLDMAP_", "/stage/", "Merino_Main"};
    static std::atomic<int> logged{0};
    for (const char* m : kMarks)
        if (gpath.find(m) != std::string::npos) {
            if (logged.fetch_add(1) < 400) {
                static const auto t0 = std::chrono::steady_clock::now();
                const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                LOG("[yexp] scene file %s (swap %llu, %.1f s after the first)", gpath.c_str(), (unsigned long long)render::frame_count(), secs);
            }
            return;
        }
}

int32_t open_file(const std::string& gpath, const std::string& mode, uint32_t out_handle) {
    scene_mark(gpath);
    yexp::route_file_open(gpath);  // (yoshi-exp F) the route's marks
#ifdef YEXP_HOME
    yexp::prof_file_open(gpath);  // (yoshi-exp swaptest) yexp/yexp_prof_switch.cpp
    yexp::mode_file_open(gpath);  // (yexp30fix) scripted mode toggles (rig tests)
    yexp::exit_file_open(gpath);  // (yexp30fix) YEXP_EXIT_AFTER_FILE: the exit time counts from a level's open
#endif
    if (int32_t r; yexp_cpak_fs::open_file(host_path_exact(gpath), mode, out_handle, r)) return r;
    std::string hp = read_path(gpath,mode);
    if (mode.find_first_of("wa+") != std::string::npos && !yexp::write_allowed(hp, "open")) return FS_ACCESS_ERROR;
    if (mode.find_first_of("wa") != std::string::npos) make_parent_dirs(hp);
    std::string m = mode;
    if (m.find('b') == std::string::npos) m += "b";
    FILE* f;
    int err;
    {
        HostFsCall call;  // (this fork)
        f = fopen(hp.c_str(), m.c_str());
        err = errno;
    }
    TRACE("[fs] open %s (%s) -> %s", gpath.c_str(), mode.c_str(), f ? "ok" : "not found");
    if (!f) {
        fs_problems::open_failed(gpath, mode, err, hp);  // (this fork, #47)
        return FS_NOT_FOUND;
    }
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    uint32_t h = g_next_handle++;
    g_files[h] = {f, gpath, m, hp};
    st32(out_handle, h);
    return FS_OK;
}

FILE* file(uint32_t h) {
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_files.find(h);
    return it == g_files.end() ? nullptr : it->second.f;
}

int32_t stat_path(const std::string& gpath, uint32_t out) {
    if (int32_t r; yexp_cpak_fs::stat_path(host_path_exact(gpath), out, r)) return r;
    struct stat st;
    const std::string hp = read_path(gpath);
    int result, err;
    {
        HostFsCall call;
        result = stat(hp.c_str(), &st);
        err = errno;
    }
    if (result != 0) {
        fs_problems::stat_missed(gpath, err, [](const std::string& g) { return read_path(g); });  // (this fork, #47)
        return FS_NOT_FOUND;
    }
    fill_stat(out, st);
    return FS_OK;
}

int32_t open_dir(const std::string& gpath, uint32_t out_handle) {
    if (int32_t r; yexp_cpak_fs::open_dir(host_path_exact(gpath), out_handle, r)) return r;
    DIR* d = opendir(host_path(gpath).c_str());
    TRACE("[fs] opendir %s -> %s", gpath.c_str(), d ? "ok" : "not found");
    if (!d) return FS_NOT_FOUND;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    uint32_t h = g_next_handle++;
    g_dirs[h] = {d, host_path(gpath), gpath};
    st32(out_handle, h);
    return FS_OK;
}

}  // namespace

void fs_stats(uint64_t& calls, uint64_t& ns) {
    calls = g_fs_calls.load(std::memory_order_relaxed);
    ns = g_fs_ns.load(std::memory_order_relaxed);
}

void scbl_note_host_write(const char* what, uint32_t dst, uint32_t n, uint32_t lr);  // scbl/heap_check.cpp

// ---------------------------------------------------------------- FS
HLE(coreinit, FSInit) { yexp_cpak_fs::init(); }
HLE(coreinit, FSShutdown) {}
HLE(coreinit, FSAddClient) { ret(c, 0); }
HLE(coreinit, FSDelClient) { ret(c, 0); }
HLE(coreinit, FSInitCmdBlock) { memset(mem::ptr(arg(c, 0)), 0, 0xA80); }
HLE(coreinit, FSSetCmdPriority) { ret(c, 0); }
HLE(coreinit, FSSetStateChangeNotification) {}
HLE(coreinit, FSGetVolumeState) { ret(c, 1); }  // FS_VOLSTATE_READY
HLE(coreinit, FSGetLastError) { ret(c, 0); }
HLE(coreinit, FSGetLastErrorCodeForViewer) { ret(c, 0); }
HLE(coreinit, FSGetCwd) { mem::write_cstr(arg(c, 2), "/vol/content", arg(c, 3)); ret(c, FS_OK); }

HLE(coreinit, FSOpenFile) {
    ret(c, open_file(mem::read_cstr(arg(c, 2)), mem::read_cstr(arg(c, 3)), arg(c, 4)));
}

HLE(coreinit, FSCloseFile) {
    if (yexp_cpak_fs::close_file(c)) return;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_files.find(arg(c, 2));
    if (it != g_files.end()) {
        fclose(it->second.f);
        g_files.erase(it);
    }
    ret(c, FS_OK);
}

// (pmcs-hwfix) guest memory is never an IPC buffer: on the console the kernel unmaps a read's buffer pages from the
// process while the request runs, and another thread touching them faults (yexp/yexp_guest_io.h). Without a bounce
// buffer (YEXP_IO_BOUNCE=0, or no heap for it) the old direct calls.
static size_t read_guest_data(uint32_t dst, size_t bytes, FILE* f) {
    uint8_t* b = yexp::guest_io::buffer();
    if (!b) return fread(mem::ptr(dst), 1, bytes, f);
    uint64_t got = 0;  // (fread's count on an error too: the bytes before it)
    yexp::guest_io::read_bounced([f](uint64_t, uint8_t* buf, size_t want) { return int64_t(fread(buf, 1, want, f)); },
                                 mem::ptr(dst), bytes, b, yexp::guest_io::buffer_size(), &got);
    return size_t(got);
}
static size_t fread_guest(uint32_t dst, size_t bytes, FILE* f, uint32_t handle) {
#if defined(__SWITCH__) && defined(YEXP_HOME)
    // (swhd-base shared1) the read timing + movie/data byte split feed a title's recorder only (yexp/lab_frames.h)
    if constexpr (!labframes::kOn) { (void)handle; return read_guest_data(dst, bytes, f); }
    const auto t=std::chrono::steady_clock::now();
    labframes::readsPending.fetch_add(1, std::memory_order_relaxed);
    const size_t n = read_guest_data(dst, bytes, f);
    labframes::readsPending.fetch_sub(1, std::memory_order_relaxed);
    labframes::readUs.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now()-t).count(), std::memory_order_relaxed);
    bool movie=false;
    {
        std::lock_guard<std::mutex> lk(g_fs_mutex);
        auto it=g_files.find(handle);
        movie = it!=g_files.end() && it->second.path.find(".mp4")!=std::string::npos;
    }
    (movie?labframes::movieBytes:labframes::otherBytes).fetch_add(n,std::memory_order_relaxed);
    return n;
#else
    (void)handle;
    return read_guest_data(dst,bytes,f);
#endif
}
static size_t fwrite_guest(uint32_t src, size_t bytes, FILE* f) {
    uint8_t* b = yexp::guest_io::buffer();
    if (!b) return fwrite(mem::ptr(src), 1, bytes, f);
    uint64_t got = 0;
    yexp::guest_io::write_bounced([f](uint64_t, const uint8_t* buf, size_t want) { return int64_t(fwrite(buf, 1, want, f)); },
                                  mem::ptr(src), bytes, b, yexp::guest_io::buffer_size(), &got);
    return size_t(got);
}

HLE(coreinit, FSReadFile) {
    if (yexp_cpak_fs::read_file(c)) return;
    uint32_t dst = arg(c, 2), size = arg(c, 3), count = arg(c, 4);
    const uint32_t handle = arg(c, 5);
    FILE* f = file(handle);
    if (!f || size == 0) { ret(c, 0); return; }
    size_t n;
    {
        HostFsCall call;  // the calling thread waits for the disc; others on its core run
        // the kernel writes guest memory here: write-protected texture pages would fail the read (write_watch.h)
        wwatch::HostWrite w(dst, (uint32_t)std::min<uint64_t>((uint64_t)size * count, 0x100000000ull - dst));
        n = fread_guest(dst, (size_t)size * count, f, handle);
    }
    scbl_note_host_write("FSReadFile", dst, (uint32_t)n, c->lr);
    ret(c, (uint32_t)(n / size));
}

HLE(coreinit, FSWriteFile) {
    uint32_t src = arg(c, 2), size = arg(c, 3), count = arg(c, 4);
    const uint32_t handle = arg(c, 5);
    FILE* f = file(handle);
    if (!f || size == 0) { ret(c, 0); return; }
    size_t n;
    {
        HostFsCall call;
        n = fwrite_guest(src, (size_t)size * count, f);
        const bool flushed = fflush(f) == 0;
        (void)flushed;
    }
    ret(c, (uint32_t)(n / size));
}

HLE(coreinit, FSSetPosFile) {
    if (yexp_cpak_fs::set_pos(c)) return;
    FILE* f = file(arg(c, 2));
    ret(c, f && fseeko(f, (off_t)arg(c, 3), SEEK_SET) == 0 ? FS_OK : FS_ACCESS_ERROR);
}

HLE(coreinit, FSGetStat) { ret(c, stat_path(mem::read_cstr(arg(c, 2)), arg(c, 3))); }

HLE(coreinit, FSGetStatFile) {
    if (yexp_cpak_fs::stat_file(c)) return;
    FILE* f = file(arg(c, 2));
    struct stat st;
    if (!f || fstat(fileno(f), &st) != 0) { ret(c, FS_NOT_FOUND); return; }
    fill_stat(arg(c, 3), st);
    ret(c, FS_OK);
}

HLE(coreinit, FSOpenDir) { ret(c, open_dir(mem::read_cstr(arg(c, 2)), arg(c, 3))); }

HLE(coreinit, FSReadDir) {
    if (yexp_cpak_fs::read_dir(c)) return;
    uint32_t out = arg(c, 3);
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_dirs.find(arg(c, 2));
    if (it == g_dirs.end()) { ret(c, FS_NOT_DIR); return; }
    struct dirent* de;
    while ((de = readdir(it->second.d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        struct stat st;
        auto path=it->second.path + "/" + de->d_name;
        if (stat(path.c_str(), &st) != 0) continue;
        fill_stat(out, st);
        mem::write_cstr(out + 0x64, de->d_name, 256);
        it->second.read++;
        ret(c, FS_OK);
        return;
    }
    ret(c, FS_END);
}

HLE(coreinit, FSCloseDir) {
    if (yexp_cpak_fs::close_dir(c)) return;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_dirs.find(arg(c, 2));
    if (it != g_dirs.end()) {
        closedir(it->second.d);
        g_dirs.erase(it);
    }
    ret(c, FS_OK);
}

// ---------------------------------------------------------------- nn_save
// Saves live in <save dir>/<account slot or "common">/<path>
static std::string save_path(uint32_t slot, const std::string& p) {
    std::string base = slot == 0xFF ? "/vol/save/common" : "/vol/save/user";
    return base + (p.empty() || p[0] == '/' ? "" : "/") + p;
}

HLE(nn_save, SAVEInit) { ret(c, 0); }
HLE(nn_save, SAVEShutdown) {}
HLE(nn_save, SAVEInitSaveDir) {
    make_parent_dirs(host_path(save_path(arg(c, 0), "x")));
    ret(c, 0);
}
HLE(nn_save, SAVEFlushQuota) { ret(c, 0); }
HLE(nn_save, SAVEOpenFile) {
    ret(c, open_file(save_path(arg(c, 2), mem::read_cstr(arg(c, 3))), mem::read_cstr(arg(c, 4)), arg(c, 5)));
}
HLE(nn_save, SAVEGetStat) { ret(c, stat_path(save_path(arg(c, 2), mem::read_cstr(arg(c, 3))), arg(c, 4))); }
HLE(nn_save, SAVEOpenDir) {
    std::string gp = save_path(arg(c, 2), mem::read_cstr(arg(c, 3)));
    make_parent_dirs(host_path(gp) + "/");
    ret(c, open_dir(gp, arg(c, 4)));
}


// ---------------------------------------------------------------- (scbl-nx) for Blacklist
HLE(coreinit, FSGetPosFile) {
    if (yexp_cpak_fs::get_pos(c)) return;
    FILE* f = file(arg(c, 2));
    if (!f) { ret(c, FS_ACCESS_ERROR); return; }
    st32(arg(c, 3), (uint32_t)ftello(f));
    ret(c, FS_OK);
}
HLE(coreinit, FSIsEof) {
    if (yexp_cpak_fs::is_eof(c)) return;
    FILE* f = file(arg(c, 2));
    if (!f) { ret(c, FS_ACCESS_ERROR); return; }
    int ch = fgetc(f);
    if (ch == EOF) { ret(c, FS_END); return; }
    ungetc(ch, f);
    ret(c, FS_OK);
}
// (client, cmd, dst, size, count, pos, handle, flag, error mask)
HLE(coreinit, FSReadFileWithPos) {
    if (yexp_cpak_fs::read_file_with_pos(c)) return;
    uint32_t dst = arg(c, 2), size = arg(c, 3), count = arg(c, 4), pos = arg(c, 5);
    const uint32_t handle = arg(c, 6);
    FILE* f = file(handle);
    if (!f || size == 0) { ret(c, 0); return; }
    size_t n;
    {
        HostFsCall call;
        if (fseeko(f, (off_t)pos, SEEK_SET) != 0) { ret(c, 0); return; }
        wwatch::HostWrite w(dst, (uint32_t)std::min<uint64_t>((uint64_t)size * count, 0x100000000ull - dst));
        n = fread_guest(dst, (size_t)size * count, f, handle);
    }
    scbl_note_host_write("FSReadFileWithPos", dst, (uint32_t)n, c->lr);
    ret(c, (uint32_t)(n / size));
}
HLE(coreinit, FSMakeDir) {
    std::error_code ec;
    const std::string hp = host_path(mem::read_cstr(arg(c, 2)));
    if (!yexp::write_allowed(hp, "mkdir")) { ret(c, FS_ACCESS_ERROR); return; }
    std::filesystem::create_directories(hp, ec);
    ret(c, ec ? FS_ACCESS_ERROR : FS_OK);
}
HLE(coreinit, FSRemove) {
    HostFsCall call;
    const std::string hp = host_path(mem::read_cstr(arg(c, 2)));
    if (!yexp::write_allowed(hp, "remove")) { ret(c, FS_ACCESS_ERROR); return; }
    ret(c, remove(hp.c_str()) == 0 ? FS_OK : FS_NOT_FOUND);
}
HLE(coreinit, FSRename) {
    HostFsCall call;
    std::string from = host_path(mem::read_cstr(arg(c, 2))), to = host_path(mem::read_cstr(arg(c, 3)));
    if (!yexp::write_allowed(from, "rename from") || !yexp::write_allowed(to, "rename to")) { ret(c, FS_ACCESS_ERROR); return; }
    make_parent_dirs(to);
    ret(c, rename(from.c_str(), to.c_str()) == 0 ? FS_OK : FS_ACCESS_ERROR);
}

// ---------------------------------------------------------------- (yoshi-exp) for Yoshi's Woolly World
// (client, cmd, src, size, count, pos, handle, flag, error mask)
HLE(coreinit, FSWriteFileWithPos) {
    uint32_t src = arg(c, 2), size = arg(c, 3), count = arg(c, 4), pos = arg(c, 5);
    const uint32_t handle = arg(c, 6);
    FILE* f = file(handle);
    if (!f || size == 0) { ret(c, 0); return; }
    size_t n;
    {
        HostFsCall call;
        if (fseeko(f, (off_t)pos, SEEK_SET) != 0) { ret(c, 0); return; }
        n = fwrite_guest(src, (size_t)size * count, f);
        fflush(f);
    }
    ret(c, (uint32_t)(n / size));
}
// (client, cmd, dir handle, error mask): the next FSReadDir starts from the first entry again
HLE(coreinit, FSRewindDir) {
    if (yexp_cpak_fs::rewind_dir(c)) return;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_dirs.find(arg(c, 2));
    if (it == g_dirs.end()) { ret(c, FS_NOT_DIR); return; }
    rewinddir(it->second.d);
    it->second.read = 0;
    ret(c, FS_OK);
}
// (client, cmd, path, error mask). Relative paths stay relative to /vol/content (FSGetCwd): a change to another
// directory is logged, so a game that relies on it shows up.
HLE(coreinit, FSChangeDir) {
    std::string p = mem::read_cstr(arg(c, 2));
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    if (p != "/vol/content") LOG("[fs] FSChangeDir(%s) not followed: relative paths stay under /vol/content", p.c_str());
    ret(c, FS_OK);
}
HLE(coreinit, FSFlushQuota) { ret(c, FS_OK); }
HLE(coreinit, FSGetErrorCodeForViewer) { ret(c, 0); }

// (client, cmd, account slot, path, error mask)
HLE(nn_save, SAVEMakeDir) {
    std::error_code ec;
    const std::string hp = host_path(save_path(arg(c, 2), mem::read_cstr(arg(c, 3))));
    if (!yexp::write_allowed(hp, "mkdir")) { ret(c, FS_ACCESS_ERROR); return; }
    std::filesystem::create_directories(hp, ec);
    ret(c, ec ? FS_ACCESS_ERROR : FS_OK);
}
HLE(nn_save, SAVERemove) {
    HostFsCall call;
    const std::string hp = host_path(save_path(arg(c, 2), mem::read_cstr(arg(c, 3))));
    if (!yexp::write_allowed(hp, "remove")) { ret(c, FS_ACCESS_ERROR); return; }
    ret(c, remove(hp.c_str()) == 0 ? FS_OK : FS_NOT_FOUND);
}
// (u64 title id in r3:r4, directory, out, size): where another title's shared data / save data lives
HLE(nn_save, SAVEGetSharedDataTitlePath) {
    const uint64_t title = arg64(c, 3);
    char p[256];
    snprintf(p, sizeof p, "/vol/storage_mlc01/sys/title/%08x/%08x/content/%s", (unsigned)(title >> 32), (unsigned)title,
             mem::read_cstr(arg(c, 2)).c_str());
    mem::write_cstr(arg(c, 3), p, arg(c, 4));
    LOG("[save] SAVEGetSharedDataTitlePath -> %s", p);
    ret(c, 0);
}
HLE(nn_save, SAVEGetSharedSaveDataPath) {
    const uint64_t title = arg64(c, 3);
    char p[256];
    snprintf(p, sizeof p, "/vol/storage_mlc01/usr/save/%08x/%08x/user/common/%s", (unsigned)(title >> 32), (unsigned)title,
             mem::read_cstr(arg(c, 2)).c_str());
    mem::write_cstr(arg(c, 3), p, arg(c, 4));
    LOG("[save] SAVEGetSharedSaveDataPath -> %s", p);
    ret(c, 0);
}
