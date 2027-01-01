// SPDX-License-Identifier: MPL-2.0
// Switch: the title's translated code is linked in (include/dlfcn.h). title.c asks for the
// title's description and its markers: counting cycles, deferring interrupts (registers in
// locals), and the flat window, which Horizon can't give yet (no aliases, no resumable faults).
#include <stddef.h>
#include <string.h>

#include <dlfcn.h>

extern const char wii_recomp_title __attribute__((weak));
extern const char wii_recomp_title_charges __attribute__((weak));
extern const char wii_recomp_title_defers_interrupts __attribute__((weak));
extern const char wii_recomp_title_flat __attribute__((weak));
extern const char wii_recomp_title_yoshi_mem __attribute__((weak));  // (kirbyyoshicpu) WII_CPU_MODEL=yoshi
extern const char wii_recomp_title_cpu_crb_at __attribute__((weak));
// (kirbysmooth) a title translated with --entry-hooks: the watcher's and the skip pointer, the profile's text.
extern const char wii_entry_watch __attribute__((weak));
extern const char wii_entry_skip __attribute__((weak));
extern const char wii_entry_hook_profile __attribute__((weak));
extern const char wii_entry_extra_profile __attribute__((weak));  // (kirby3p) translate/entryhooks.py --entry-hooks-extra

static int linked_in;
static const char *last_error = "no title is linked into this build";

void *dlopen(const char *path, int mode) {
  (void)path, (void)mode;
  if (&wii_recomp_title_flat) {
    last_error = "this title was translated with --flat-memory, which the Switch can't run yet";
    return NULL;
  }
  return &wii_recomp_title ? (void *)&linked_in : NULL;
}

void *dlsym(void *library, const char *name) {
  (void)library;
  if (!strcmp(name, "wii_recomp_title")) return (void *)&wii_recomp_title;
  if (!strcmp(name, "wii_recomp_title_charges")) return (void *)&wii_recomp_title_charges;
  if (!strcmp(name, "wii_recomp_title_defers_interrupts")) return (void *)&wii_recomp_title_defers_interrupts;
  if (!strcmp(name, "wii_recomp_title_yoshi_mem")) return (void *)&wii_recomp_title_yoshi_mem;
  if (!strcmp(name, "wii_recomp_title_cpu_crb_at")) return (void *)&wii_recomp_title_cpu_crb_at;
  if (!strcmp(name, "wii_entry_watch")) return (void *)&wii_entry_watch;
  if (!strcmp(name, "wii_entry_skip")) return (void *)&wii_entry_skip;
  if (!strcmp(name, "wii_entry_hook_profile")) return (void *)&wii_entry_hook_profile;
  if (!strcmp(name, "wii_entry_extra_profile")) return (void *)&wii_entry_extra_profile;
  last_error = "symbol not linked in";
  return NULL;
}

const char *dlerror(void) { return last_error; }
