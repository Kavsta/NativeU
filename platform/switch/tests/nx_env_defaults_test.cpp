// nxm2b: Switch bring-up env defaults (nx/env_defaults.h) on a synthetic environment: unset names are filled,
// names env.txt already set (including "0") are left alone.
#include "nx/env_defaults.h"
#include "nx/draw_trial.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

int main() {
    using nwii::nx::apply_env_defaults;
    using nwii::nx::trial::Plan;
    CHECK(Plan::parse(nullptr).at(0) == '-');
    for (const char* bad : {"", "-1:20", "1", "1:", "0:0", "1:9", "0:100001", "1:10x", "4294967216:10"})
        CHECK(Plan::parse(bad).length == 0);
    CHECK(Plan::parse("4294967215:10").length == 10);
    const auto plan = Plan::parse("100:20");
    CHECK(plan.at(99) == '-');
    for (unsigned i = 0; i < 8; ++i) {
        CHECK(plan.at(100 + 20 * i) == "CBCUUCBC"[i]);
        CHECK(plan.at(119 + 20 * i) == "CBCUUCBC"[i]);
    }
    CHECK(plan.at(260) == '-');

    std::map<std::string, std::string> env;
    auto get = [&](const char* n) -> const char* {
        const auto it = env.find(n);
        return it == env.end() ? nullptr : it->second.c_str();
    };
    auto set = [&](const char* n, const char* v) { env[n] = v; };

    const int total = static_cast<int>(sizeof(nwii::nx::kBringupEnvDefaults) / sizeof(nwii::nx::kBringupEnvDefaults[0]));
    CHECK(apply_env_defaults(get, set) == total);
    CHECK(env["NWIIU_H264_PREWARM"] == "0");
    CHECK(env["NWIIU_PAD_THREAD"] == "0");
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
