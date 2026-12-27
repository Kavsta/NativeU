// nxfpc: compiled with the generated shards' options (cmake/NwiiuGenerated.cmake). A separate
// multiply and add must round twice; guest fmadd stays fused. Synthetic inputs where the two differ.
#include "runtime/ppc_semantics.h"

#include <bit>
#include <cstdio>

namespace {
int failures = 0;
void check(double got, double want, const char* what) {
    if (got != want) {
        std::fprintf(stderr, "FAIL %s: got %a want %a\n", what, got, want);
        ++failures;
    }
}
__attribute__((noinline)) double expr(double a, double b, double c) { return a * b + c; }
__attribute__((noinline)) float expr(float a, float b, float c) { return a * b + c; }
}  // namespace

int main() {
    namespace ppc = nwii::runtime::ppc;
    // double: (1+2^-27)(1-2^-27) = 1-2^-54, which rounds to 1.
    volatile double da = 1.0 + 0x1p-27, db = 1.0 - 0x1p-27, dc = -1.0;
    // single: (1+2^-12)^2 = 1+2^-11+2^-24, which rounds to 1+2^-11.
    volatile float fa = 1.0f + 0x1p-12f, fc = -(1.0f + 0x1p-11f);

    check(expr(double(da), double(db), double(dc)), 0.0, "double a*b+c");
    check(expr(float(fa), float(fa), float(fc)), 0.0, "float a*b+c");

    nwii::runtime::CPUContext cpu{};
    auto set = [&](unsigned r, double v) {
        cpu.fpr[r][0] = cpu.fpr[r][1] = std::bit_cast<uint64_t>(v);
    };
    auto get = [&](unsigned r) { return std::bit_cast<double>(cpu.fpr[r][0]); };

    set(1, da); set(2, db); set(3, dc);
    ppc::fmul(cpu, 4, 1, 2);
    ppc::fadd(cpu, 5, 4, 3);
    check(get(5), 0.0, "fmul+fadd");
    ppc::fmadd(cpu, 6, 1, 3, 2);  // frt = fra*frc + frb
    check(get(6), -0x1p-54, "fmadd stays fused");

    return failures != 0;
}
