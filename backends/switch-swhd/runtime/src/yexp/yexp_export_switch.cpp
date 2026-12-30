// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) YEXP_EXPORT_SHADERS=1: the GLSL sources recorded in <home>/shadercache_gl.bin as plain text in the run
// folder, so that a remote test can fetch them and compile them on a computer. Off without the word. At the start (what
// earlier sessions left), every 5 minutes and on the way out (only what came since, in a file of its own).
// The home folder's file is read once, before the renderer opens it: the console refuses to read a file that is open for
// writing, so what the renderer adds to it is handed over in memory (export_append). All writing on a low priority thread.
//   yexp-glsl.txt, then yexp-glsl-2.txt ... (a new file for each time, and before one would pass 64 MiB):
//     //@@ yexp-glsl 1
//     //@@ vs|ps|gs <16 hex hash> <byte length>   then exactly that many bytes, as hashed, then one newline
//     ((swhd-base) gs: a geometry shader source, YEXP_GS)
//     //@@ end <number of sources>
// (swhd-base pack) yexp-manifest.txt: <home>/shader_manifest.bin as hex text (yexp_manifest_text.h; a remote run
// fetches only text files of the run folder) (gfx/deko/shader_manifest.cpp: each variant's
// registers and program hash, no GLSL), whole records only, at each export when it grew. The pack step translates it
// in any YEXP_STRICT_MUL / YEXP_MUL_FMZ mode (the GLSL above fits only the mode of this session).
#ifdef __SWITCH__
#include <switch.h>
#include <sys/stat.h>
#include <unistd.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <string>
#include <thread>
#include <vector>
#include "../gfx/deko/shader_files.h"
#include "../platform/host.h"
#include "../runtime.h"
#include "yexp_home.h"
#include "yexp_manifest_text.h"

namespace yexp {
namespace {
constexpr const char* kSource = "shadercache_gl.bin";
constexpr size_t kMaxFile = 60u << 20;  // of the 64 MiB a remote test may fetch
std::atomic<bool> g_export_on{false}, g_last_asked{false}, g_last_done{false}, g_give_up{false};
std::mutex g_mutex;
std::vector<uint8_t> g_new;                 // WGS1 records not exported yet (under g_mutex)
std::unordered_set<uint64_t> g_exported;    // (the export thread's)
int g_part = 0;

// the bytes of `d` that are whole records (after its magic)
size_t whole_records(const std::vector<uint8_t>& d) {
    size_t i = 4;
    while (i < d.size()) {
        uint32_t n = 0;
        size_t len;
        if (d[i] == 1 && i + 18 <= d.size()) memcpy(&n, &d[i + 10], 4), len = 18 + size_t(n);
        else if (d[i] == 2) len = 17;
        else if (d[i] == 3 && i + 5 <= d.size()) memcpy(&n, &d[i + 1], 4), len = 5 + size_t(n);
        else break;
        if (i + len > d.size()) break;
        i += len;
    }
    return i;
}

struct Out {  // one part: written under a temporary name, then renamed
    std::string path, tmp;
    FILE* f = nullptr;
    Sha256Context sha;
    size_t size = 0, count = 0;
    bool ok = true;
    explicit Out(int part) {
        path = run_file(part == 1 ? "yexp-glsl.txt" : "yexp-glsl-" + std::to_string(part) + ".txt");
        tmp = path + ".tmp";
        sha256ContextCreate(&sha);
        f = fopen(tmp.c_str(), "wb");
        ok = f != nullptr;
        if (f) setvbuf(f, nullptr, _IOFBF, 1u << 20);
        text("//@@ yexp-glsl 1\n");
    }
    void put(const void* p, size_t n) {
        if (!ok || !n) return;
        ok = fwrite(p, 1, n, f) == n;
        sha256ContextUpdate(&sha, p, n);
        size += n;
    }
    void text(const std::string& s) { put(s.data(), s.size()); }
    bool finish(bool keep) {
        text("//@@ end " + std::to_string(count) + "\n");
        if (f) {
            ok = fflush(f) == 0 && ok;
            fsync(fileno(f));
            ok = fclose(f) == 0 && ok;
        }
        if (!keep || !ok) {
            remove(tmp.c_str());
            if (keep) LOG("[yexp] export: cannot write %s", path.c_str());
            return false;
        }
        remove(path.c_str());  // (the card's rename does not replace)
        if (rename(tmp.c_str(), path.c_str()) != 0) {
            remove(tmp.c_str());
            LOG("[yexp] export: cannot rename to %s", path.c_str());
            return false;
        }
        u8 hash[SHA256_HASH_SIZE];
        sha256ContextGetHash(&sha, hash);
        char hex[65];
        for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", hash[i]);
        LOG("[yexp] export %s: %zu bytes, sha256 %s, %zu sources", path.c_str(), size, hex, count);
        return true;
    }
};

size_t g_manifest_copied = 0;  // (the export thread's)

void export_manifest(const char* when) {
    std::vector<uint8_t> d;
    for (int attempt = 0; attempt < 5 && d.empty(); attempt++) {  // (the writer appends every 2 s, open briefly)
        if (attempt) svcSleepThread(50'000'000ll);
        struct stat st;
        if (stat("shader_manifest.bin", &st) != 0) return;
        if (size_t(st.st_size) > kMaxFile / 2) {  // (its text is a little over twice the size)
            LOG("[yexp] export (%s): shader_manifest.bin too big (%lld)", when, (long long)st.st_size);
            return;
        }
        if (size_t(st.st_size) <= g_manifest_copied) return;
        if (FILE* f = fopen("shader_manifest.bin", "rb")) {
            d.resize(size_t(st.st_size));
            d.resize(fread(d.data(), 1, d.size(), f));
            fclose(f);
        }
    }
    size_t records = 0;
    const size_t n = manifest_text::whole(d.data(), d.size(), &records);
    if (n <= g_manifest_copied) return;
    u8 hash[SHA256_HASH_SIZE];
    sha256CalculateHash(hash, d.data(), n);
    char hex[65];
    for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", hash[i]);
    const std::string text = manifest_text::encode(d.data(), n, records, hex);
    const std::string path = run_file("yexp-manifest.txt"), tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    bool ok = f && fwrite(text.data(), 1, text.size(), f) == text.size();
    if (f) {
        ok = fflush(f) == 0 && ok;
        fsync(fileno(f));
        ok = fclose(f) == 0 && ok;
    }
    remove(path.c_str());  // (the card's rename does not replace)
    if (!ok || rename(tmp.c_str(), path.c_str()) != 0) {
        remove(tmp.c_str());
        LOG("[yexp] export (%s): cannot write %s", when, path.c_str());
        return;
    }
    g_manifest_copied = n;
    LOG("[yexp] export %s (%s): %zu bytes of shader_manifest.bin, %zu records, sha256 %s", path.c_str(), when, n, records, hex);
}

void export_sources(const char* when) {
    if (!g_give_up.load()) export_manifest(when);
    std::vector<uint8_t> data;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        data.swap(g_new);
    }
    if (data.empty()) {
        LOG("[yexp] export (%s): nothing new", when);
        return;
    }
    const u64 t0 = armGetSystemTick();
    data.insert(data.begin(), {'W', 'G', 'S', '1'});
    std::vector<gfxdk::Wgs1Source> sources;
    std::string error;
    if (!gfxdk::read_wgs1(data, &sources, &error)) LOG("[yexp] export (%s): %s; %zu sources before that", when, error.c_str(), sources.size());
    std::unique_ptr<Out> out;
    size_t done = 0;
    bool ok = true;
    for (const gfxdk::Wgs1Source& s : sources) {
        if (g_give_up.load()) break;
        if (!g_exported.insert(s.hash).second) continue;
        if (out && out->size + s.glsl.size() + 64 > kMaxFile) {
            ok = out->finish(true) && ok;
            out.reset();
        }
        if (!out) out = std::make_unique<Out>(++g_part);
        char head[64];
        out->put(head, size_t(snprintf(head, sizeof head, "//@@ %s %016llx %zu\n", s.geometry ? "gs" : s.vertex ? "vs" : "ps", (unsigned long long)s.hash, s.glsl.size())));
        out->put(s.glsl.data(), s.glsl.size());
        out->put("\n", 1);
        out->count++;
        done++;
    }
    if (out) ok = out->finish(!g_give_up.load()) && ok;
    LOG("[yexp] export (%s): %s, %zu new sources in %llu ms", when, ok ? "done" : "NOT COMPLETE", done,
        (unsigned long long)(armTicksToNs(armGetSystemTick() - t0) / 1000000));
}
}  // namespace

// on the main thread, before the renderer opens the file: only the read happens here
void export_start() {
    const char* e = getenv("YEXP_EXPORT_SHADERS");
    if (!e || *e != '1') return;
    const u64 t0 = armGetSystemTick();
    struct stat st;
    std::vector<uint8_t> data;
    if (stat(kSource, &st) == 0 && st.st_size > 4) {
        data.resize(size_t(st.st_size));
        FILE* in = fopen(kSource, "rb");
        data.resize(in ? fread(data.data(), 1, data.size(), in) : 0);
        if (in) fclose(in);
    }
    if (data.size() > 4 && !memcmp(data.data(), "WGS1", 4)) g_new.assign(data.begin() + 4, data.begin() + whole_records(data));
    LOG("[yexp] export: %zu bytes of %s from earlier sessions, read in %llu ms", data.size(), kSource,
        (unsigned long long)(armTicksToNs(armGetSystemTick() - t0) / 1000000));
    g_export_on.store(true);
    std::thread([] {
        host::set_thread_name("yexp export");
        svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
        export_sources("start");
        for (int n = 1;; n++) {
            svcSleepThread(100'000'000ll);
            const bool last = g_last_asked.load();
            if (!last && n % 3000) continue;
            export_sources(last ? "exit" : "5 minutes");
            if (!last) continue;
            g_last_done.store(true);
            return;
        }
    }).detach();
}

// from the renderer's cache writer: whole records it has just added to the file
void export_append(const void* bytes, size_t size) {
    if (!g_export_on.load()) return;
    const auto* p = static_cast<const uint8_t*>(bytes);
    std::lock_guard<std::mutex> lk(g_mutex);
    g_new.insert(g_new.end(), p, p + size);
}

// from the main loop once the exit is asked for, `ms` after that: true when nothing is left to wait for
bool export_finished(int64_t ms) {
    if (!g_export_on.load() || g_last_done.load()) return true;
    if (ms >= 1200) g_last_asked.store(true);  // (the cache writer has written its last second by then)
    if (ms >= 3500) g_give_up.store(true);     // drops the unfinished file; the one before it stays
    return ms >= 4000;
}
}  // namespace yexp
#endif
