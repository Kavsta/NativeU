// Dock icon from the game's own artwork (png path in NWII_APP_ICON; the launcher
// extracts it from the user's game files). Plain C against the Objective-C runtime so
// any translation unit can use it. Returns 1 when the Dock icon was set.
// The same file lives in backends/wii/recomp/runtime/dock_icon.h.
#pragma once
#if defined(__APPLE__)
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>

static inline int nwii_set_dock_icon_from_env(void) {
    const char *path = getenv("NWII_APP_ICON");
    if (path == NULL || path[0] == '\0') return 0;
    FILE *file = fopen(path, "rb");
    if (file == NULL) return 0;
    fclose(file);
    Class string_class = objc_getClass("NSString"), image_class = objc_getClass("NSImage"),
          app_class = objc_getClass("NSApplication");
    if (string_class == NULL || image_class == NULL || app_class == NULL) return 0;
    id text = ((id (*)(Class, SEL, const char *))objc_msgSend)(string_class, sel_registerName("stringWithUTF8String:"), path);
    id image = ((id (*)(Class, SEL))objc_msgSend)(image_class, sel_registerName("alloc"));
    image = ((id (*)(id, SEL, id))objc_msgSend)(image, sel_registerName("initWithContentsOfFile:"), text);
    if (image == NULL) return 0;
    id app = ((id (*)(Class, SEL))objc_msgSend)(app_class, sel_registerName("sharedApplication"));
    ((void (*)(id, SEL, id))objc_msgSend)(app, sel_registerName("setApplicationIconImage:"), image);
    fprintf(stderr, "ICON set from %s\n", path);
    return 1;
}
#else
static inline int nwii_set_dock_icon_from_env(void) { return 0; }
#endif
