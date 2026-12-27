// featlog (2026-12-26): platform glue of runtime/feat_registry.h: the macOS getenv/setenv hook, the environment walk,
// evidence pollers and the report helpers. The NX hook is platform/switch/src/nx_feat_wrap.cpp (ld --wrap).
#include "runtime/feat_registry.h"

#include <cstdlib>
#include <string>
#include <vector>

#include "runtime/audio_pace.h"
#include "runtime/timed_park.h"

#if defined(__APPLE__)
#include <crt_externs.h>
#include <dlfcn.h>
#endif

#if !defined(__APPLE__)
extern char** environ;
#endif

namespace feat = nwii::runtime::feat;

#if defined(__APPLE__)
// macOS: definitions in the executable win over libSystem's for every call from our objects; libc's own versions
// are reached through dlsym(RTLD_NEXT). Other libraries keep calling libc directly (they never read NWIIU_ words).
namespace {
using GetFn = char* (*)(const char*);
using SetFn = int (*)(const char*, const char*, int);
GetFn libc_getenv() {
    static GetFn f = reinterpret_cast<GetFn>(dlsym(RTLD_NEXT, "getenv"));
    return f;
}
SetFn libc_setenv() {
    static SetFn f = reinterpret_cast<SetFn>(dlsym(RTLD_NEXT, "setenv"));
    return f;
}
}  // namespace

extern "C" char* getenv(const char* name) {
    feat::global().note_read(name);
    return libc_getenv()(name);
}

extern "C" int setenv(const char* name, const char* value, int overwrite) {
    if (!feat::Registry::tracked(name)) return libc_setenv()(name, value, overwrite);
    const char* prev = libc_getenv()(name);
    const std::string before = prev ? prev : "";
    const int rc = libc_setenv()(name, value, overwrite);
    if (rc == 0) feat::global().note_set(name, value, prev ? before.c_str() : nullptr, overwrite);
    return rc;
}

namespace nwii::runtime::feat {
const char* real_getenv(const char* name) { return libc_getenv()(name); }
bool hook_live() { return true; }
}  // namespace nwii::runtime::feat
#elif !defined(__SWITCH__)
namespace nwii::runtime::feat {
const char* real_getenv(const char* name) { return std::getenv(name); }
bool hook_live() { return false; }  // no hook on this host: reads are not recorded
}  // namespace nwii::runtime::feat
#endif
// __SWITCH__: real_getenv / hook_live live with the --wrap functions (nx_feat_wrap.cpp, an object of each NRO).

namespace nwii::runtime::feat {

std::vector<std::string> env_names() {
#if defined(__APPLE__)
    char** env = *_NSGetEnviron();
#else
    char** env = environ;
#endif
    std::vector<std::string> out;
    for (char** e = env; e != nullptr && *e != nullptr; ++e) {
        if (std::strncmp(*e, "NWIIU_", 6) != 0) continue;
        const char* eq = std::strchr(*e, '=');
        out.emplace_back(*e, eq ? static_cast<size_t>(eq - *e) : std::strlen(*e));
    }
    return out;
}

void poll_known() {
    auto& tp = timedpark::counters();
    set_used(timed_park_waits, tp.mpq_wait.load(std::memory_order_relaxed) + tp.dl_park.load(std::memory_order_relaxed) +
                                   tp.sleep_off.load(std::memory_order_relaxed));
    set_used(audio_direct_frames, audiopace::adapt_stats().point_frames.load(std::memory_order_relaxed));
}

namespace {
const char* real_get(const char* k) { return real_getenv(k); }
}  // namespace

void report(void (*emit)(const char* line), const char* pass, bool with_table) {
    poll_known();
    const std::vector<std::string> names = env_names();
    const bool final_pass = std::strcmp(pass, "boot") != 0;
    Registry& r = global();
    if (with_table) {
        const std::string head = std::string("nxfeat-table: pass=") + pass + " hook=" +
                                 (hook_live() ? "on" : "OFF (reads not recorded)") + " env_words=" +
                                 std::to_string(names.size()) +
                                 (final_pass ? "" : " (boot: unread words are PENDING until runtime init)");
        emit(head.c_str());
        for (const std::string& l : r.table(real_get, names, final_pass)) emit(l.c_str());
    }
    if (final_pass)
        for (const std::string& l : r.uses(real_get, false)) emit(l.c_str());
    emit(r.summary(real_get, names, final_pass, pass).c_str());
}

void report_uses(void (*emit)(const char* line)) {
    poll_known();
    for (const std::string& l : global().uses(real_get, true)) emit(l.c_str());
}

#if !defined(__SWITCH__)
// Host builds (macOS NativeU): boot table on stderr after the game profile, final table + summary at exit.
namespace {
void emit_stderr(const char* l) { std::fprintf(stderr, "%s\n", l); }
void host_exit_report() { report(emit_stderr, "exit", true); }
}  // namespace
void host_boot_report() {
    const char* v = real_getenv("NWIIU_FEAT_LOG");
    if (v != nullptr && std::strcmp(v, "0") == 0) return;
    report(emit_stderr, "boot", true);
    std::atexit(host_exit_report);
}
#endif

}  // namespace nwii::runtime::feat
