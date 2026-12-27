// nxproxy (2026-12-23): NWIIU_NX_SD_MODEL, the Switch SD-card cost model (see nx/sd_model.h). Wraps the sdmc devoptab:
// each wrapped call runs the original, then (sleep mode) sleeps the modelled hardware time on the calling thread.
#include "nx/sd_model.h"
#include "nx/nx_platform.h"

#include <switch.h>
#include <sys/iosupport.h>

#include <cstdio>
#include <cstdlib>

namespace nwii::nx {
namespace {

using namespace sdmodel;

Mode g_mode = Mode::off;
Costs g_costs;
Census g_census;
devoptab_t g_wrapped;
const devoptab_t* g_orig = nullptr;

unsigned cur_role() {
    const Handle h = threadGetCurHandle();
    if (h == static_cast<Handle>(guest_thread_handle())) return role_guest;
    if (h == static_cast<Handle>(render_thread_handle())) return role_render;
    return role_other;
}

int64_t g_sleep_min_us = 2000;  // NWIIU_NX_SD_SLEEP_MIN_US
thread_local SleepDebt t_debt;

void charge(unsigned op, size_t bytes) {
    const uint64_t us = g_costs.cost_us(op, bytes);
    g_census.note(cur_role(), op, bytes, us);
    if (g_mode != Mode::sleep || us == 0) return;
    const int64_t want = t_debt.add(us, g_sleep_min_us);
    if (want <= 0) return;
    const uint64_t t0 = armGetSystemTick();
    svcSleepThread(static_cast<s64>(want) * 1000);
    t_debt.slept(static_cast<int64_t>(armTicksToNs(armGetSystemTick() - t0) / 1000));
}

int w_open(struct _reent* r, void* fs, const char* path, int flags, int mode) {
    const int rc = g_orig->open_r(r, fs, path, flags, mode);
    charge(op_open, 0);
    return rc;
}
int w_close(struct _reent* r, void* fd) {
    const int rc = g_orig->close_r(r, fd);
    charge(op_close, 0);
    return rc;
}
ssize_t w_write(struct _reent* r, void* fd, const char* p, size_t n) {
    const ssize_t rc = g_orig->write_r(r, fd, p, n);
    charge(op_write, n);
    return rc;
}
ssize_t w_read(struct _reent* r, void* fd, char* p, size_t n) {
    const ssize_t rc = g_orig->read_r(r, fd, p, n);
    charge(op_read, rc > 0 ? static_cast<size_t>(rc) : 0);
    return rc;
}
int w_fsync(struct _reent* r, void* fd) {
    const int rc = g_orig->fsync_r(r, fd);
    charge(op_fsync, 0);
    return rc;
}
int w_stat(struct _reent* r, const char* f, struct stat* st) {
    const int rc = g_orig->stat_r(r, f, st);
    charge(op_stat, 0);
    return rc;
}
int w_lstat(struct _reent* r, const char* f, struct stat* st) {
    const int rc = g_orig->lstat_r(r, f, st);
    charge(op_stat, 0);
    return rc;
}
int w_mkdir(struct _reent* r, const char* p, int m) {
    const int rc = g_orig->mkdir_r(r, p, m);
    charge(op_mkdir, 0);
    return rc;
}
int w_rename(struct _reent* r, const char* a, const char* b) {
    const int rc = g_orig->rename_r(r, a, b);
    charge(op_rename, 0);
    return rc;
}
int w_unlink(struct _reent* r, const char* p) {
    const int rc = g_orig->unlink_r(r, p);
    charge(op_unlink, 0);
    return rc;
}
int w_dirnext(struct _reent* r, DIR_ITER* d, char* name, struct stat* st) {
    const int rc = g_orig->dirnext_r(r, d, name, st);
    charge(op_dirnext, 0);
    return rc;
}

}  // namespace

void sd_model_install() {
    if (g_orig != nullptr) return;
    g_mode = mode_from(std::getenv("NWIIU_NX_SD_MODEL"));
    if (g_mode == Mode::off) return;
    apply_overrides(g_costs, std::getenv("NWIIU_NX_SD_COSTS"));
    if (const char* m = std::getenv("NWIIU_NX_SD_SLEEP_MIN_US")) g_sleep_min_us = std::strtoll(m, nullptr, 10);
    const int idx = FindDevice("sdmc:");
    if (idx < 0 || devoptab_list[idx] == nullptr) {
        boot_markf("nxproxy: SD model: no sdmc device, off");
        return;
    }
    g_orig = devoptab_list[idx];
    g_wrapped = *g_orig;
    if (g_orig->open_r) g_wrapped.open_r = w_open;
    if (g_orig->close_r) g_wrapped.close_r = w_close;
    if (g_orig->write_r) g_wrapped.write_r = w_write;
    if (g_orig->read_r) g_wrapped.read_r = w_read;
    if (g_orig->fsync_r) g_wrapped.fsync_r = w_fsync;
    if (g_orig->stat_r) g_wrapped.stat_r = w_stat;
    if (g_orig->lstat_r) g_wrapped.lstat_r = w_lstat;
    if (g_orig->mkdir_r) g_wrapped.mkdir_r = w_mkdir;
    if (g_orig->rename_r) g_wrapped.rename_r = w_rename;
    if (g_orig->unlink_r) g_wrapped.unlink_r = w_unlink;
    if (g_orig->dirnext_r) g_wrapped.dirnext_r = w_dirnext;
    devoptab_list[idx] = &g_wrapped;
    boot_markf("nxproxy: SD model %s (write %u us + %u us/KiB, open %u, close %u, fsync %u, stat %u, read %u + %u us/KiB)",
               g_mode == Mode::sleep ? "SLEEP (test only)" : "census", g_costs.call_us[op_write], g_costs.write_kb_us,
               g_costs.call_us[op_open], g_costs.call_us[op_close], g_costs.call_us[op_fsync], g_costs.call_us[op_stat],
               g_costs.call_us[op_read], g_costs.read_kb_us);
}

bool sd_model_on() { return g_orig != nullptr; }

void sd_model_report(const char* when) {
    if (g_orig == nullptr) return;
    for (unsigned role = 0; role < role_count; ++role) {
        if (g_census.role_us(role) == 0) continue;
        char line[400];
        format_role(g_census, role, line, sizeof line);
        log("nxproxy: SD %s %s", when, line);
    }
}

}  // namespace nwii::nx
