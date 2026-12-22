// Switch: the title's translated code is linked in (include/dlfcn.h). title.c asks for the
// title's description and, in a build whose code counts its cycles, for that marker too.
#include <stddef.h>
#include <string.h>

#include <dlfcn.h>

extern const char wii_recomp_title __attribute__((weak));
extern const char wii_recomp_title_charges __attribute__((weak));

static int linked_in;
static const char *last_error = "no title is linked into this build";

void *dlopen(const char *path, int mode) {
  (void)path, (void)mode;
  return &wii_recomp_title ? (void *)&linked_in : NULL;
}

void *dlsym(void *library, const char *name) {
  (void)library;
  if (!strcmp(name, "wii_recomp_title")) return (void *)&wii_recomp_title;
  if (!strcmp(name, "wii_recomp_title_charges")) return (void *)&wii_recomp_title_charges;
  last_error = "symbol not linked in";
  return NULL;
}

const char *dlerror(void) { return last_error; }
