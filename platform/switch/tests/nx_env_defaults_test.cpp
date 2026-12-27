// nxm2b: Switch bring-up env defaults (nx/env_defaults.h) on a synthetic environment: unset names are filled,
// names env.txt already set (including "0") are left alone.
#include "nx/env_defaults.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

int main() {
    using nwii::nx::apply_env_defaults;
    std::map<std::string, std::string> env;
    auto get = [&](const char* n) -> const char* {
        const auto it = env.find(n);
        return it == env.end() ? nullptr : it->second.c_str();
    };
    auto set = [&](const char* n, const char* v) { env[n] = v; };

    const int total = static_cast<int>(sizeof(nwii::nx::kBringupEnvDefaults) / sizeof(nwii::nx::kBringupEnvDefaults[0]));
    CHECK(apply_env_defaults(get, set) == total);
    CHECK(env["NWIIU_SPIRV_LEASE"] == "1");
    CHECK(env["NWIIU_TEX_BC_NATIVE"] == "1");      // nxkit2 defaults
    CHECK(env["NWIIU_TEX_BUDGET_MB"] == "256");
    CHECK(env["NWIIU_PIPELINE_RETRY"] == "1");
    CHECK(env["NWIIU_NX_BUILTINS"] == "1");
    CHECK(apply_env_defaults(get, set) == 0);  // idempotent

    env.clear();
    env["NWIIU_PIPELINE_RETRY"] = "0";  // env.txt turned it off: kept
    env["NWIIU_TEX_BUDGET_MB"] = "0";   // env can still turn the budget off
    env["NWIIU_TEX_BC_NATIVE"] = "0";   // ... and BC native
    CHECK(apply_env_defaults(get, set) == total - 3);
    CHECK(env["NWIIU_PIPELINE_RETRY"] == "0");
    CHECK(env["NWIIU_TEX_BUDGET_MB"] == "0");
    CHECK(env["NWIIU_TEX_BC_NATIVE"] == "0");
    CHECK(env["NWIIU_NX_BUILTINS"] == "1");

    if (g_failures == 0) std::printf("nx_env_defaults_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
