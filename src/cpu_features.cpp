// Axiom - CPU feature audit. See cpu_features.h.

#include "cpu_features.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if defined(__x86_64__) || defined(__i386__)
#define AXIOM_X86_CPUID 1
#endif

namespace axiom {
namespace {

CpuFeatures g_features;
bool g_scanned = false;

#ifdef AXIOM_X86_CPUID

void cpuid(unsigned leaf, unsigned subleaf, unsigned *a, unsigned *b, unsigned *c,
           unsigned *d)
{
    __asm__ volatile("cpuid"
                     : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                     : "a"(leaf), "c"(subleaf));
}

uint64_t xgetbv0()
{
    unsigned lo, hi;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    return ((uint64_t)hi << 32) | lo;
}

void scan()
{
    memset(&g_features, 0, sizeof(g_features));

    unsigned a = 0, b = 0, c = 0, d = 0;
    cpuid(0, 0, &a, &b, &c, &d);
    unsigned max_leaf = a;
    memcpy(g_features.vendor + 0, &b, 4);
    memcpy(g_features.vendor + 4, &d, 4);
    memcpy(g_features.vendor + 8, &c, 4);
    g_features.vendor[12] = 0;

    if (max_leaf >= 1) {
        cpuid(1, 0, &a, &b, &c, &d);
        g_features.stepping = a & 0xf;
        g_features.model = (a >> 4) & 0xf;
        g_features.family = (a >> 8) & 0xf;
        unsigned ext_model = (a >> 16) & 0xf;
        unsigned ext_family = (a >> 20) & 0xff;
        if (g_features.family == 0xf) g_features.family += ext_family;
        if (g_features.family == 0x6 || g_features.family == 0xf)
            g_features.model += (ext_model << 4);

        g_features.sse = (d >> 25) & 1;
        g_features.sse2 = (d >> 26) & 1;
        g_features.ssse3 = (c >> 0) & 1;
        g_features.sse41 = (c >> 19) & 1;
        g_features.sse42 = (c >> 20) & 1;
        g_features.popcnt = (c >> 23) & 1;
        g_features.movbe = (c >> 22) & 1;
        g_features.f16c = (c >> 29) & 1;
        g_features.osxsave = (c >> 27) & 1;
        g_features.avx = (c >> 28) & 1;

        if (g_features.osxsave) {
            uint64_t xcr0 = xgetbv0();
            g_features.os_ymm = (xcr0 & 0x6) == 0x6;
        }
    }

    if (max_leaf >= 7) {
        cpuid(7, 0, &a, &b, &c, &d);
        g_features.avx2 = (b >> 5) & 1;
        g_features.bmi1 = (b >> 3) & 1;
        g_features.bmi2 = (b >> 8) & 1;
        g_features.fma3 = (b >> 12) & 1;
    }

    // AVX/AVX2 are only usable when the OS saved YMM state.
    if (!g_features.os_ymm) {
        g_features.avx = false;
        g_features.avx2 = false;
        g_features.fma3 = false;
    }

    // LZCNT is an AMD ABM bit / Intel extended leaf.
    cpuid(0x80000000u, 0, &a, &b, &c, &d);
    if (a >= 0x80000001u) {
        cpuid(0x80000001u, 0, &a, &b, &c, &d);
        g_features.lzcnt = (c >> 5) & 1;
    }
    g_scanned = true;
}

#else

void scan()
{
    memset(&g_features, 0, sizeof(g_features));
    snprintf(g_features.vendor, sizeof(g_features.vendor), "non-x86");
    g_scanned = true;
}

#endif

const char *yes_no(bool v)
{
    return v ? "yes" : "no";
}

}  // namespace

const CpuFeatures &cpu_features()
{
    if (!g_scanned) scan();
    return g_features;
}

bool cpu_avx2_usable()
{
    const CpuFeatures &f = cpu_features();
    return f.avx2 && f.os_ymm;
}

void cpu_features_log(void (*log)(const char *line))
{
    if (!log) return;
    const CpuFeatures &f = cpu_features();
    char line[320];

    snprintf(line, sizeof(line), "CPU: vendor=%s family=%u model=%u stepping=%u",
             f.vendor, f.family, f.model, f.stepping);
    log(line);
    snprintf(line, sizeof(line),
             "CPU: sse=%s sse2=%s ssse3=%s sse4.1=%s sse4.2=%s",
             yes_no(f.sse), yes_no(f.sse2), yes_no(f.ssse3), yes_no(f.sse41),
             yes_no(f.sse42));
    log(line);
    snprintf(line, sizeof(line),
             "CPU: avx=%s avx2=%s fma3=%s bmi1=%s bmi2=%s popcnt=%s movbe=%s "
             "lzcnt=%s f16c=%s",
             yes_no(f.avx), yes_no(f.avx2), yes_no(f.fma3), yes_no(f.bmi1),
             yes_no(f.bmi2), yes_no(f.popcnt), yes_no(f.movbe), yes_no(f.lzcnt),
             yes_no(f.f16c));
    log(line);
    snprintf(line, sizeof(line), "CPU: osxsave=%s os_ymm_state=%s avx2_usable=%s",
             yes_no(f.osxsave), yes_no(f.os_ymm), yes_no(cpu_avx2_usable()));
    log(line);
    if (!cpu_avx2_usable())
        log("CPU: AVX2 is NOT usable on this CPU - an AVX2 SIGILL is a real fault, "
            "not a mis-detection (the signal guard logs library+offset)");
}

void cpu_features_log_kernel_view(void (*log)(const char *line))
{
    if (!log) return;
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (!f) {
        char line[160];
        snprintf(line, sizeof(line), "CPU kernel view: /proc/cpuinfo not readable (errno=%d)",
                 errno);
        log(line);
        return;
    }
    char buf[1024];
    int logged = 0;
    while (fgets(buf, sizeof(buf), f)) {
        if (strncmp(buf, "flags", 5) == 0 || strncmp(buf, "Features", 8) == 0 ||
            strncmp(buf, "model name", 10) == 0 || strncmp(buf, "Hardware", 8) == 0) {
            size_t n = strlen(buf);
            while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
            char line[1200];
            snprintf(line, sizeof(line), "CPU kernel view: %s", buf);
            log(line);
            if (++logged >= 4) break;
        }
    }
    fclose(f);
    if (!logged) log("CPU kernel view: /proc/cpuinfo had no flags/Features line");
}

}  // namespace axiom
