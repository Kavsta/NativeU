// SPDX-License-Identifier: MPL-2.0
// Switch: the few POSIX calls the runtime makes that Horizon's C library lacks. Each says
// plainly that it can't, so the runtime takes its usual fallback.
#include <errno.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

long sysconf(int name) {
  if (name == _SC_PAGESIZE) return 4096;
  errno = EINVAL;
  return -1;
}

// No exec: a console restart or a title switch (console.c) ends the program instead.
// TODO(switch): restart in-process for Wii Menu / title switches.
int execv(const char *path, char *const arguments[]) {
  (void)path, (void)arguments;
  errno = ENOSYS;
  return -1;
}

// The control pipe (WII_RECOMP_CONTROL) is a Mac/Linux test tool.
int mkfifo(const char *path, mode_t mode) {
  (void)path, (void)mode;
  errno = ENOSYS;
  return -1;
}

char *nx_dirname(char *path);
char *dirname(char *path) { return nx_dirname(path); }

int getrusage(int who, struct rusage *usage) {
  (void)who;
  memset(usage, 0, sizeof *usage);
  return 0;
}

