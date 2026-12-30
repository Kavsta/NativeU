// The Switch's linked-in title (platform/switch/src/nx_title_link.c): dlsym finds the title and
// the markers a build has, and a title translated for the flat window is refused.
#include <stdio.h>
#include <string.h>
#include <dlfcn.h>
const char wii_recomp_title = 1;
#ifdef DEFERS
const char wii_recomp_title_defers_interrupts = 1;
#endif
#ifdef FLAT
const char wii_recomp_title_flat = 1;
#endif
#ifdef ENTRY  // (kirbysmooth) a title translated with --entry-hooks
void (*volatile wii_entry_watch)(void *, unsigned);
int (*volatile wii_entry_skip)(void *, unsigned);
const char wii_entry_hook_profile[] = "skip 80001000 draw_pass\n";
#endif
int main(void) {
  void *title = dlopen("title", RTLD_NOW);
#ifdef FLAT
  if (title || !strstr(dlerror(), "flat")) { printf("flat title not refused\n"); return 1; }
#else
  if (!title || dlsym(title, "wii_recomp_title") != &wii_recomp_title) { printf("title not found\n"); return 1; }
  void *defers = dlsym(title, "wii_recomp_title_defers_interrupts");
#ifdef DEFERS
  if (defers != &wii_recomp_title_defers_interrupts) { printf("defer marker not found\n"); return 1; }
#else
  if (defers) { printf("defer marker found in a build without it\n"); return 1; }
#endif
  void *watch = dlsym(title, "wii_entry_watch"), *skip = dlsym(title, "wii_entry_skip"), *text = dlsym(title, "wii_entry_hook_profile");
#ifdef ENTRY
  if (watch != (void *)&wii_entry_watch || skip != (void *)&wii_entry_skip || text != (void *)wii_entry_hook_profile) {
    printf("entry pointers not found\n");
    return 1;
  }
#else
  if (watch || skip || text) { printf("entry pointers found in a build without them\n"); return 1; }
#endif
#endif
  printf("all passed\n");
  return 0;
}
