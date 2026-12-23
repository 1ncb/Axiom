// Axiom - CPU feature audit (Phase 4 Step 0).
//
// Reports what the CPU actually is: CPUID leaves on x86, the OS XSAVE state,
// and the kernel's own view (/proc/cpuinfo). Nothing in Axiom spoofs a CPU
// feature: the Bionic shims report Android *build* properties only
// (ro.product.cpu.abi=x86_64, ro.build.version.sdk=33), never AVX2/hwcap.
// This audit exists so a console log proves that, and so an AVX2 SIGILL is
// attributable instead of mysterious.
#ifndef AXIOM_CPU_FEATURES_H
#define AXIOM_CPU_FEATURES_H

#include <stddef.h>

namespace axiom {

struct CpuFeatures {
    bool sse, sse2, ssse3, sse41, sse42;
    bool avx, avx2, fma3, bmi1, bmi2;
    bool popcnt, movbe, lzcnt, f16c;
    bool osxsave, os_ymm;  // XCR0 has XMM and YMM state
    unsigned family, model, stepping;
    char vendor[13];
};

const CpuFeatures &cpu_features();

// True only when the CPU reports AVX2 AND the OS enabled YMM state.
bool cpu_avx2_usable();

// One-line-per-fact log through the caller's sink (axiom_log in probes).
void cpu_features_log(void (*log)(const char *line));

// Reads /proc/cpuinfo and logs the kernel's flags/Features line verbatim
// (soft: a missing file is reported, not a failure).
void cpu_features_log_kernel_view(void (*log)(const char *line));

}  // namespace axiom

#endif  // AXIOM_CPU_FEATURES_H
