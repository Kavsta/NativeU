// featlog (2026-12-26): every getenv / setenv of the NRO goes through the feature registry (runtime/feat_registry.h)
// via ld --wrap=getenv,--wrap=setenv (nx_nro.cmake; an object of the executable so ld resolves the __wrap_ symbols).
// Only NWIIU_ names are recorded; no thread-local storage (the priority-101 constructor reads env.txt through here).
#include <cstdlib>
#include <string>

#include "runtime/feat_registry.h"

namespace feat = nwii::runtime::feat;

extern "C" {
char* __real_getenv(const char* name);
int __real_setenv(const char* name, const char* value, int overwrite);

char* __wrap_getenv(const char* name) {
    feat::global().note_read(name);
    return __real_getenv(name);
}

int __wrap_setenv(const char* name, const char* value, int overwrite) {
    if (!feat::Registry::tracked(name)) return __real_setenv(name, value, overwrite);
    const char* prev = __real_getenv(name);
    const std::string before = prev ? prev : "";
    const int rc = __real_setenv(name, value, overwrite);
    if (rc == 0) feat::global().note_set(name, value, prev ? before.c_str() : nullptr, overwrite);
    return rc;
}
}

namespace nwii::runtime::feat {
const char* real_getenv(const char* name) { return __real_getenv(name); }
bool hook_live() { return true; }
}  // namespace nwii::runtime::feat
