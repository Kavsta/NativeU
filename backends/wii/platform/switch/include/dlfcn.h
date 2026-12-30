// SPDX-License-Identifier: MPL-2.0
// Switch: Horizon has no dynamic loader, so the title's translated code is linked into the
// one program. title.c still "opens" it: dlopen hands back a handle to the linked-in title and
// dlsym finds the two symbols title.c asks for (src/nx_title_link.c).
#pragma once
#define RTLD_NOW 2
#define RTLD_LOCAL 0
#define RTLD_DEFAULT ((void *)0)
void *dlopen(const char *path, int mode);
void *dlsym(void *library, const char *name);
const char *dlerror(void);
