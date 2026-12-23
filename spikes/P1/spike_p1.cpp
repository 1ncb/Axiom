// Axiom P1 - Phase 1 Roblox loader harness (TITLE_ID AXIS00004).
//
// Loads /data/axiom/lib/libroblox.so (Roblox APK 2.750.2046, x86_64 split)
// through the console-validated loader in src/loader.cpp, recursively loading
// any DT_NEEDED library that exists in /data/axiom/lib/. Every module, NEEDED
// entry, relocation summary, unresolved symbol and .init_array constructor call
// is logged to /data/axiom/logs/P1.log, then the probe exits cleanly.
//
// The bionic-to-Orbis shim layer here is the S3 probe's (pthread side tables,
// bionic stdio/FILE*, libc ABI translation, C++ thread_local destructor list,
// per-thread stack canary). It is deliberately duplicated for now; Phase 2
// consolidates it into src/.
//
// Full per-relocation tracing is available by creating /data/axiom/trace_relocs
// before launch (the log is capped, so it is off by default).

#define AXIOM_LOG_MAX_LINES 6000

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <elf.h>

#include "axiom_log.h"
#include "loader.h"

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS 0x1000
#endif

static const char *LIBDIR = "/data/axiom/lib";
static const char *ASSETDIR = "/data/axiom/assets";

// ======================================================================
// Stack canary (same model as the S3 probe)
// ======================================================================
static uint64_t make_canary(void)
{
    static uint64_t counter = 0;
    struct timeval tv;
    gettimeofday(&tv, NULL);
    uint64_t x = (uint64_t)tv.tv_sec * 1000000ull + (uint64_t)tv.tv_usec;
    x ^= (uint64_t)(uintptr_t)pthread_self();
    x ^= (uint64_t)(uintptr_t)&tv;
    x ^= __atomic_add_fetch(&counter, 1, __ATOMIC_RELAXED) * 0x9e3779b97f4a7c15ull;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    x &= ~0xffull;
    if (!x) x = 0x9e3779b97f4a7c00ull;
    return x;
}

static uint64_t install_canary(void)
{
    uint64_t old;
    __asm__ __volatile__("movq %%fs:0x28, %0" : "=r"(old));
    uint64_t now = make_canary();
    __asm__ __volatile__("movq %0, %%fs:0x28" ::"r"(now) : "memory");
    return old;
}

static void restore_canary(uint64_t old)
{
    __asm__ __volatile__("movq %0, %%fs:0x28" ::"r"(old) : "memory");
}

struct CanaryGuard {
    uint64_t saved;
    CanaryGuard() : saved(install_canary()) {}
    ~CanaryGuard() { restore_canary(saved); }
};

// ======================================================================
// C++ thread_local destructors
// ======================================================================
struct AtexitNode {
    void (*func)(void *);
    void *obj;
    AtexitNode *next;
};
struct ThreadCtx {
    AtexitNode *atexit;
};

static pthread_key_t g_ctx_key;
static pthread_once_t g_ctx_once = PTHREAD_ONCE_INIT;

static void ctx_destructor(void *p)
{
    ThreadCtx *c = (ThreadCtx *)p;
    if (!c) return;
    while (c->atexit) {
        AtexitNode *n = c->atexit;
        c->atexit = n->next;
        if (n->func) n->func(n->obj);
        free(n);
    }
    free(c);
}

static void ctx_key_init(void) { pthread_key_create(&g_ctx_key, ctx_destructor); }

static ThreadCtx *ctx_get(void)
{
    pthread_once(&g_ctx_once, ctx_key_init);
    ThreadCtx *c = (ThreadCtx *)pthread_getspecific(g_ctx_key);
    if (!c) {
        c = (ThreadCtx *)calloc(1, sizeof(*c));
        if (c) pthread_setspecific(g_ctx_key, c);
    }
    return c;
}

struct tls_index {
    uint64_t ti_module;
    uint64_t ti_offset;
};

extern "C" void *__tls_get_addr(struct tls_index *ti)
{
    void *p = axiom::tls_get_addr(ti->ti_module, ti->ti_offset);
    if (!p)
        axiom_log("P1 TLS: __tls_get_addr(module=%llu, offset=%llu) failed",
                  (unsigned long long)ti->ti_module,
                  (unsigned long long)ti->ti_offset);
    return p;
}

extern "C" int __cxa_thread_atexit_impl(void (*func)(void *), void *obj, void *dso)
{
    (void)dso;
    ThreadCtx *c = ctx_get();
    if (!c) return -1;
    AtexitNode *n = (AtexitNode *)malloc(sizeof(*n));
    if (!n) return -1;
    n->func = func;
    n->obj = obj;
    n->next = c->atexit;
    c->atexit = n;
    return 0;
}

static void run_current_thread_dtors(void)
{
    pthread_once(&g_ctx_once, ctx_key_init);
    ThreadCtx *c = (ThreadCtx *)pthread_getspecific(g_ctx_key);
    if (!c) return;
    ctx_destructor(c);
    pthread_setspecific(g_ctx_key, NULL);
}

// ======================================================================
// dl_iterate_phdr shim (bionic struct layout; every loaded module)
// ======================================================================
struct p1_dl_phdr_info {
    uintptr_t dlpi_addr;
    const char *dlpi_name;
    const Elf64_Phdr *dlpi_phdr;
    uint16_t dlpi_phnum;
    uint64_t dlpi_adds;
    uint64_t dlpi_subs;
    size_t dlpi_tls_modid;
    void *dlpi_tls_data;
};

extern "C" int p1_dl_iterate_phdr(int (*cb)(struct p1_dl_phdr_info *, size_t, void *),
                                 void *data)
{
    int r = 0;
    for (size_t i = 0; i < axiom::module_count(); ++i) {
        axiom::Module *m = axiom::module_at(i);
        const Elf64_Phdr *phdr = NULL;
        uint16_t phnum = 0;
        uintptr_t base = 0;
        size_t tls_modid = 0;
        void *tls_data = NULL;
        if (!axiom::module_phdr(m, &phdr, &phnum, &base, &tls_modid, &tls_data)) continue;
        struct p1_dl_phdr_info info;
        memset(&info, 0, sizeof(info));
        info.dlpi_addr = base;
        info.dlpi_name = axiom::module_name(m);
        info.dlpi_phdr = phdr;
        info.dlpi_phnum = phnum;
        info.dlpi_tls_modid = tls_modid;
        info.dlpi_tls_data = tls_data;
        r = cb(&info, sizeof(info), data);
        if (r) break;
    }
    return r;
}

// ======================================================================
// pthread side table
// ======================================================================
struct MutexSlot {
    void *guest;
    pthread_mutex_t host;
    int used;
};
struct CondSlot {
    void *guest;
    pthread_cond_t host;
    int used;
};
struct RwSlot {
    void *guest;
    pthread_rwlock_t host;
    int used;
};
static MutexSlot g_mutexes[256];
static CondSlot g_conds[256];
static RwSlot g_rwlocks[64];
static pthread_mutex_t g_table_lock = PTHREAD_MUTEX_INITIALIZER;

static pthread_mutex_t *mutex_for(void *g)
{
    pthread_mutex_lock(&g_table_lock);
    for (int i = 0; i < 256; ++i)
        if (g_mutexes[i].used && g_mutexes[i].guest == g) {
            pthread_mutex_unlock(&g_table_lock);
            return &g_mutexes[i].host;
        }
    for (int i = 0; i < 256; ++i)
        if (!g_mutexes[i].used) {
            g_mutexes[i].used = 1;
            g_mutexes[i].guest = g;
            pthread_mutex_init(&g_mutexes[i].host, NULL);
            pthread_mutex_unlock(&g_table_lock);
            return &g_mutexes[i].host;
        }
    pthread_mutex_unlock(&g_table_lock);
    axiom_log("P1 pthread: mutex side table full");
    return NULL;
}

static pthread_cond_t *cond_for(void *g)
{
    pthread_mutex_lock(&g_table_lock);
    for (int i = 0; i < 256; ++i)
        if (g_conds[i].used && g_conds[i].guest == g) {
            pthread_mutex_unlock(&g_table_lock);
            return &g_conds[i].host;
        }
    for (int i = 0; i < 256; ++i)
        if (!g_conds[i].used) {
            g_conds[i].used = 1;
            g_conds[i].guest = g;
            pthread_cond_init(&g_conds[i].host, NULL);
            pthread_mutex_unlock(&g_table_lock);
            return &g_conds[i].host;
        }
    pthread_mutex_unlock(&g_table_lock);
    axiom_log("P1 pthread: cond side table full");
    return NULL;
}

static pthread_rwlock_t *rwlock_for(void *g)
{
    pthread_mutex_lock(&g_table_lock);
    for (int i = 0; i < 64; ++i)
        if (g_rwlocks[i].used && g_rwlocks[i].guest == g) {
            pthread_mutex_unlock(&g_table_lock);
            return &g_rwlocks[i].host;
        }
    for (int i = 0; i < 64; ++i)
        if (!g_rwlocks[i].used) {
            g_rwlocks[i].used = 1;
            g_rwlocks[i].guest = g;
            pthread_rwlock_init(&g_rwlocks[i].host, NULL);
            pthread_mutex_unlock(&g_table_lock);
            return &g_rwlocks[i].host;
        }
    pthread_mutex_unlock(&g_table_lock);
    axiom_log("P1 pthread: rwlock side table full");
    return NULL;
}

static void slot_destroy_mutex(void *g)
{
    pthread_mutex_lock(&g_table_lock);
    for (int i = 0; i < 256; ++i)
        if (g_mutexes[i].used && g_mutexes[i].guest == g) {
            pthread_mutex_destroy(&g_mutexes[i].host);
            g_mutexes[i].used = 0;
        }
    pthread_mutex_unlock(&g_table_lock);
}

static void slot_destroy_cond(void *g)
{
    pthread_mutex_lock(&g_table_lock);
    for (int i = 0; i < 256; ++i)
        if (g_conds[i].used && g_conds[i].guest == g) {
            pthread_cond_destroy(&g_conds[i].host);
            g_conds[i].used = 0;
        }
    pthread_mutex_unlock(&g_table_lock);
}

extern "C" {
static int p1_mutex_lock(void *m) { pthread_mutex_t *h = mutex_for(m); return h ? pthread_mutex_lock(h) : EINVAL; }
static int p1_mutex_unlock(void *m) { pthread_mutex_t *h = mutex_for(m); return h ? pthread_mutex_unlock(h) : EINVAL; }
static int p1_mutex_trylock(void *m) { pthread_mutex_t *h = mutex_for(m); return h ? pthread_mutex_trylock(h) : EINVAL; }
static int p1_mutex_init(void *m, const void *) { (void)mutex_for(m); return 0; }
static int p1_mutex_destroy(void *m) { slot_destroy_mutex(m); return 0; }
static int p1_mutex_timedlock(void *m, const struct timespec *ts) { pthread_mutex_t *h = mutex_for(m); return h ? pthread_mutex_timedlock(h, ts) : EINVAL; }

static int p1_cond_wait(void *c, void *m)
{
    pthread_cond_t *hc = cond_for(c);
    pthread_mutex_t *hm = mutex_for(m);
    return (hc && hm) ? pthread_cond_wait(hc, hm) : EINVAL;
}
static int p1_cond_timedwait(void *c, void *m, const struct timespec *ts)
{
    pthread_cond_t *hc = cond_for(c);
    pthread_mutex_t *hm = mutex_for(m);
    return (hc && hm) ? pthread_cond_timedwait(hc, hm, ts) : EINVAL;
}
static int p1_cond_signal(void *c) { pthread_cond_t *h = cond_for(c); return h ? pthread_cond_signal(h) : EINVAL; }
static int p1_cond_broadcast(void *c) { pthread_cond_t *h = cond_for(c); return h ? pthread_cond_broadcast(h) : EINVAL; }
static int p1_cond_init(void *c, const void *) { (void)cond_for(c); return 0; }
static int p1_cond_destroy(void *c) { slot_destroy_cond(c); return 0; }

static int p1_rwlock_rdlock(void *g) { pthread_rwlock_t *h = rwlock_for(g); return h ? pthread_rwlock_rdlock(h) : EINVAL; }
static int p1_rwlock_wrlock(void *g) { pthread_rwlock_t *h = rwlock_for(g); return h ? pthread_rwlock_wrlock(h) : EINVAL; }
static int p1_rwlock_unlock(void *g) { pthread_rwlock_t *h = rwlock_for(g); return h ? pthread_rwlock_unlock(h) : EINVAL; }
static int p1_rwlock_init(void *g, const void *) { (void)rwlock_for(g); return 0; }
static int p1_rwlock_destroy(void *g) { (void)g; return 0; }

static uintptr_t p1_pthread_self(void) { return (uintptr_t)pthread_self(); }
static int p1_pthread_equal(uintptr_t a, uintptr_t b) { return a == b; }
}

static void *p1_memchr(const void *s, int c, size_t n) { return (void *)memchr(s, c, n); }
static char *p1_strchr(const char *s, int c) { return (char *)strchr(s, c); }
static char *p1_strrchr(const char *s, int c) { return (char *)strrchr(s, c); }
static char *p1_strstr(const char *h, const char *n) { return (char *)strstr(h, n); }

// ======================================================================
// libc shims whose ABI is NOT the host's
// ======================================================================
static int *p1___errno(void)
{
#ifdef __ANDROID__
    return __errno();
#else
    return __errno_location();
#endif
}

static long p1_sysconf(int name)
{
    if (name == 39) return sysconf(_SC_PAGESIZE);      // bionic _SC_PAGESIZE
    if (name == 40) return sysconf(_SC_PHYS_PAGES);
    if (name == 41) return sysconf(_SC_AVPHYS_PAGES);
    if (name == 0) return 1;
    axiom_log("P1 sysconf: bionic selector %d not translated -> -1", name);
    return -1;
}

static int p1_android_log_write(int prio, const char *tag, const char *text)
{
    (void)prio;
    axiom_log("[android_log] %s: %s", tag ? tag : "?", text ? text : "");
    return 0;
}

static int p1_android_log_print(int prio, const char *tag, const char *fmt, ...)
{
    (void)prio;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    axiom_log("[android_log] %s: %s", tag ? tag : "?", buf);
    return 0;
}

static void p1_stack_chk_fail(void)
{
    axiom_log("P1 FATAL: __stack_chk_fail called - guest canary mismatch");
    abort();
}

static int p1_register_atfork(void (*prepare)(void), void (*parent)(void),
                              void (*child)(void), void *dso)
{
    (void)dso;
    return pthread_atfork(prepare, parent, child);
}

static long p1_syscall(long n, ...)
{
    if (n == 186) return (long)(uintptr_t)pthread_self();  // SYS_gettid
    axiom_log("P1 syscall(%ld) -> ENOSYS", n);
    errno = ENOSYS;
    return -1;
}

static int p1_system_property_get(const char *name, char *value)
{
    // Enough of the Android identity for a probe; never a real device.
    if (name && strcmp(name, "ro.product.cpu.abi") == 0) {
        snprintf(value, 92, "x86_64");
        return 6;
    }
    if (name && strcmp(name, "ro.build.version.sdk") == 0) {
        snprintf(value, 92, "33");
        return 2;
    }
    axiom_log("P1 __system_property_get(%s) -> not found", name ? name : "?");
    if (value) value[0] = '\0';
    return 0;
}

static unsigned long p1_getauxval(unsigned long type)
{
    axiom_log("P1 getauxval(%lu) -> 0", type);
    return 0;
}

static FILE *p1_stdin;
static FILE *p1_stdout;
static FILE *p1_stderr;
static unsigned char p1__sF[0x1000];

static FILE *translate_file(FILE *f)
{
    uintptr_t p = (uintptr_t)f;
    uintptr_t b = (uintptr_t)p1__sF;
    if (p >= b && p < b + sizeof(p1__sF)) return stderr;
    return f;
}

static int p1_fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(translate_file(f), fmt, ap);
    va_end(ap);
    return r;
}

static int p1_vfprintf(FILE *f, const char *fmt, va_list ap)
{
    return vfprintf(translate_file(f), fmt, ap);
}

static size_t p1_fwrite(const void *ptr, size_t size, size_t n, FILE *f)
{
    return fwrite(ptr, size, n, translate_file(f));
}

static int p1_fputc(int c, FILE *f) { return fputc(c, translate_file(f)); }
static int p1_fflush(FILE *f) { return fflush(translate_file(f)); }

static int p1_vasprintf(char **out, const char *fmt, va_list ap)
{
    va_list aq;
    va_copy(aq, ap);
    int n = vsnprintf(NULL, 0, fmt, aq);
    va_end(aq);
    if (n < 0) return n;
    char *buf = (char *)malloc((size_t)n + 1);
    if (!buf) return -1;
    int r = vsnprintf(buf, (size_t)n + 1, fmt, ap);
    *out = buf;
    return r;
}

static void p1_android_set_abort_message(const char *msg)
{
    axiom_log("android_set_abort_message: %s", msg ? msg : "(null)");
}

static void p1_syslog(int prio, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    axiom_log("[syslog %d] %s", prio, buf);
}

static void p1_openlog(const char *ident, int option, int facility)
{
    (void)option; (void)facility;
    axiom_log("[openlog] %s", ident ? ident : "");
}
static void p1_closelog(void) {}

static int p1_cxa_atexit(void (*fn)(void *), void *arg, void *dso)
{
    (void)fn; (void)arg; (void)dso;
    return 0;
}
static void p1_cxa_finalize(void *dso) { (void)dso; }

static void *p1_new(size_t n) { return malloc(n ? n : 1); }
static void *p1_new_array(size_t n) { return malloc(n ? n : 1); }
static void p1_delete(void *p) { free(p); }
static void p1_delete_array(void *p) { free(p); }
static void p1_delete_sized(void *p, size_t) { free(p); }
static void p1_delete_array_sized(void *p, size_t) { free(p); }

// ======================================================================
// Shim table
// ======================================================================
struct Shim {
    const char *name;
    void *addr;
};
#define S(name) {#name, (void *)&::name}
#define SH(name, fn) {name, (void *)&fn}

static const Shim g_shims[] = {
    SH("__tls_get_addr", __tls_get_addr),
    SH("__cxa_thread_atexit_impl", __cxa_thread_atexit_impl),
    SH("dl_iterate_phdr", p1_dl_iterate_phdr),

    SH("pthread_mutex_lock", p1_mutex_lock),
    SH("pthread_mutex_unlock", p1_mutex_unlock),
    SH("pthread_mutex_trylock", p1_mutex_trylock),
    SH("pthread_mutex_init", p1_mutex_init),
    SH("pthread_mutex_destroy", p1_mutex_destroy),
    SH("pthread_mutex_timedlock", p1_mutex_timedlock),
    SH("pthread_cond_wait", p1_cond_wait),
    SH("pthread_cond_timedwait", p1_cond_timedwait),
    SH("pthread_cond_signal", p1_cond_signal),
    SH("pthread_cond_broadcast", p1_cond_broadcast),
    SH("pthread_cond_init", p1_cond_init),
    SH("pthread_cond_destroy", p1_cond_destroy),
    SH("__pthread_mutex_lock", p1_mutex_lock),
    SH("__pthread_mutex_unlock", p1_mutex_unlock),
    SH("__pthread_mutex_trylock", p1_mutex_trylock),
    SH("__pthread_mutex_timedlock", p1_mutex_timedlock),
    SH("__pthread_mutex_init", p1_mutex_init),
    SH("__pthread_mutex_destroy", p1_mutex_destroy),
    SH("__pthread_cond_wait", p1_cond_wait),
    SH("__pthread_cond_timedwait", p1_cond_timedwait),
    SH("__pthread_cond_signal", p1_cond_signal),
    SH("__pthread_cond_broadcast", p1_cond_broadcast),
    SH("__pthread_cond_init", p1_cond_init),
    SH("__pthread_cond_destroy", p1_cond_destroy),
    SH("pthread_self", p1_pthread_self),
    SH("pthread_equal", p1_pthread_equal),

    S(malloc), S(calloc), S(realloc), S(free), S(memcpy), S(memmove), S(memset),
    S(memcmp), S(strlen), S(strnlen), S(strcmp), S(strncmp),
    S(strcpy), S(strncpy), S(strcat),
    S(strerror), S(abort), S(exit), S(_exit), S(snprintf), S(vsnprintf),
    S(printf), S(fputs), S(fopen), S(fclose), S(posix_memalign),
    S(clock_gettime), S(gettimeofday), S(nanosleep), S(usleep),
    S(sched_yield), S(mmap), S(munmap), S(mprotect), S(pthread_key_create),
    S(pthread_key_delete), S(pthread_getspecific), S(pthread_setspecific),
    S(pthread_once), S(pthread_join), S(pthread_detach), S(pthread_exit),

    SH("stdin", p1_stdin),
    SH("stdout", p1_stdout),
    SH("stderr", p1_stderr),

    SH("fprintf", p1_fprintf),
    SH("vfprintf", p1_vfprintf),
    SH("fwrite", p1_fwrite),
    SH("fputc", p1_fputc),
    SH("fflush", p1_fflush),
    SH("vasprintf", p1_vasprintf),
    SH("__sF", p1__sF),
    SH("android_set_abort_message", p1_android_set_abort_message),
    SH("syslog", p1_syslog),
    SH("openlog", p1_openlog),
    SH("closelog", p1_closelog),
    SH("__cxa_atexit", p1_cxa_atexit),
    SH("__cxa_finalize", p1_cxa_finalize),
    SH("pthread_rwlock_rdlock", p1_rwlock_rdlock),
    SH("pthread_rwlock_wrlock", p1_rwlock_wrlock),
    SH("pthread_rwlock_unlock", p1_rwlock_unlock),
    SH("pthread_rwlock_init", p1_rwlock_init),
    SH("pthread_rwlock_destroy", p1_rwlock_destroy),
    SH("memchr", p1_memchr),
    SH("strchr", p1_strchr),
    SH("strrchr", p1_strrchr),
    SH("strstr", p1_strstr),
    SH("__errno", p1___errno),
    SH("sysconf", p1_sysconf),
    SH("__android_log_write", p1_android_log_write),
    SH("__android_log_print", p1_android_log_print),
    SH("__register_atfork", p1_register_atfork),
    SH("syscall", p1_syscall),
    SH("__stack_chk_fail", p1_stack_chk_fail),
    SH("__system_property_get", p1_system_property_get),
    SH("getauxval", p1_getauxval),

    SH("_Znwm", p1_new),
    SH("_Znam", p1_new_array),
    SH("_ZdlPv", p1_delete),
    SH("_ZdaPv", p1_delete_array),
    SH("_ZdlPvm", p1_delete_sized),
    SH("_ZdaPvm", p1_delete_array_sized),
};
#undef S
#undef SH

static unsigned g_trap_calls = 0;

extern "C" uintptr_t p1_trap_stub(void)
{
    unsigned n = ++g_trap_calls;
    if (n <= 50 || (n % 500) == 0)
        axiom_log("P1 trap stub called (total %u)", n);
    return 0;
}

// ======================================================================
// Loaded modules (filled in dependency-first order)
// ======================================================================
static axiom::Module *g_loaded[32];
static char g_loaded_names[32][128];
static size_t g_loaded_count = 0;

// ======================================================================
// Unresolved-symbol bookkeeping
// ======================================================================
struct Unresolved {
    char name[128];
    unsigned count;
};
static Unresolved g_unres[1024];
static size_t g_unres_count = 0;

static void record_unresolved(const char *name)
{
    for (size_t i = 0; i < g_unres_count; ++i)
        if (strcmp(g_unres[i].name, name) == 0) {
            ++g_unres[i].count;
            return;
        }
    if (g_unres_count < sizeof(g_unres) / sizeof(g_unres[0])) {
        snprintf(g_unres[g_unres_count].name, sizeof(g_unres[0].name), "%s", name);
        g_unres[g_unres_count].count = 1;
        ++g_unres_count;
    }
    axiom_log("P1 unresolved symbol: %s -> trap stub", name);
}

static void *p1_resolve_symbol(const char *name, bool weak, void *user)
{
    (void)user;
    for (size_t i = 0; i < g_loaded_count; ++i) {
        void *p = axiom::find_symbol(g_loaded[i], name);
        if (p) return p;
    }
    for (size_t i = 0; i < sizeof(g_shims) / sizeof(g_shims[0]); ++i)
        if (strcmp(g_shims[i].name, name) == 0) return g_shims[i].addr;
    record_unresolved(name);
    // Unresolved weak references must be 0 (e.g. __start_ls_rbx_dyninit1,
    // a section that does not exist in this build); strong ones get the trap.
    return weak ? NULL : (void *)&p1_trap_stub;
}

// ======================================================================
// Loading /data/axiom/lib
// ======================================================================
static char g_loading[8][128];
static size_t g_loading_count = 0;

static bool file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool already_loaded(const char *name)
{
    for (size_t i = 0; i < g_loaded_count; ++i)
        if (strcmp(g_loaded_names[i], name) == 0) return true;
    return false;
}

static bool is_loading(const char *name)
{
    for (size_t i = 0; i < g_loading_count; ++i)
        if (strcmp(g_loading[i], name) == 0) return true;
    return false;
}

static bool read_file(const char *path, unsigned char **out, size_t *out_size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        axiom_log("P1 could not open %s errno=%d (%s)", path, errno, strerror(errno));
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long n = ftell(f);
    if (n < 0) { fclose(f); return false; }
    rewind(f);
    unsigned char *buf = (unsigned char *)malloc((size_t)n);
    if (!buf) { fclose(f); return false; }
    size_t r = fread(buf, 1, (size_t)n, f);
    fclose(f);
    if (r != (size_t)n) {
        axiom_log("P1 short read on %s (%zu/%ld)", path, r, n);
        free(buf);
        return false;
    }
    *out = buf;
    *out_size = (size_t)n;
    return true;
}

static axiom::Module *load_one(const char *path, const char *soname);

static bool needed_resolver(const char *soname, void *user)
{
    (void)user;
    if (already_loaded(soname) || is_loading(soname)) return true;
    char path[320];
    snprintf(path, sizeof(path), "%s/%s", LIBDIR, soname);
    if (file_exists(path)) {
        axiom_log("P1 NEEDED %s -> %s (loading)", soname, path);
        return load_one(path, soname) != NULL;
    }
    axiom_log("P1 NEEDED %s -> no file in %s; Orbis/built-in shim", soname, LIBDIR);
    return true;
}

static void loader_log(const char *line, void *user)
{
    (void)user;
    axiom_log("%s", line);
}

static axiom::Module *load_one(const char *path, const char *soname)
{
    for (size_t i = 0; i < g_loaded_count; ++i)
        if (strcmp(g_loaded_names[i], soname) == 0) return g_loaded[i];

    unsigned char *data = NULL;
    size_t size = 0;
    if (!read_file(path, &data, &size)) return NULL;
    axiom_log("P1 loading %s (%zu bytes)", path, size);

    if (g_loading_count < sizeof(g_loading) / sizeof(g_loading[0]))
        snprintf(g_loading[g_loading_count++], sizeof(g_loading[0]), "%s", soname);

    axiom::LoadOptions opts;
    opts.name = soname;
    opts.resolve_symbol = p1_resolve_symbol;
    opts.resolve_needed = needed_resolver;
    opts.log = loader_log;
    opts.run_initializers = false;
    opts.protect_relro = false;
    opts.trace_relocations = access("/data/axiom/trace_relocs", F_OK) == 0;

    axiom::Module *m = axiom::load_module(data, size, opts);
    free(data);
    if (g_loading_count) --g_loading_count;

    if (!m) {
        axiom_log("P1 FAILED to load %s", soname);
        return NULL;
    }
    if (g_loaded_count < sizeof(g_loaded) / sizeof(g_loaded[0])) {
        g_loaded[g_loaded_count] = m;
        snprintf(g_loaded_names[g_loaded_count], sizeof(g_loaded_names[0]), "%s", soname);
        ++g_loaded_count;
    }
    return m;
}

// ======================================================================
// Initializer observer
// ======================================================================
static size_t g_init_total = 0;
static size_t g_init_nonnull = 0;

static void init_observer(axiom::Module *m, size_t index, size_t count, void *fn,
                          void *user)
{
    (void)user;
    ++g_init_total;
    if (fn) ++g_init_nonnull;
    char step[192];
    snprintf(step, sizeof(step), "init %s %zu/%zu fn=%p", axiom::module_name(m),
             index + 1, count, fn);
    axiom_log_step(step);
}

// ======================================================================
// main
// ======================================================================
static void list_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        axiom_log("P1 %s: cannot open (errno=%d %s)", dir, errno, strerror(errno));
        return;
    }
    struct dirent *e;
    unsigned files = 0;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char path[320];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
            axiom_log("P1 file: %s (%lld bytes)", path, (long long)st.st_size);
            ++files;
        }
    }
    closedir(d);
    axiom_log("P1 %s: %u files", dir, files);
}

int main(void)
{
    axiom_log_init("P1");
    CanaryGuard canary;
    p1_stdin = stdin;
    p1_stdout = stdout;
    p1_stderr = stderr;

    axiom_log("P1 Roblox loader harness (Phase 1) - APK 2.750.2046 x86_64 split");
    list_dir(LIBDIR);
    list_dir(ASSETDIR);

    axiom_log_step("1 load libroblox.so");
    char path[320];
    snprintf(path, sizeof(path), "%s/libroblox.so", LIBDIR);
    if (!file_exists(path)) {
        axiom_log("P1 FATAL: %s is missing - upload the APK libraries first", path);
        axiom_log_result("FAIL", "libroblox.so not found", NULL);
        axiom_log_shutdown();
        return 0;
    }
    if (!load_one(path, "libroblox.so")) {
        char kv[256];
        snprintf(kv, sizeof(kv), "modules=%zu unresolved_names=%zu trap_calls=%u",
                 g_loaded_count, g_unres_count, g_trap_calls);
        axiom_log_result("FAIL", kv, NULL);
        axiom_log_shutdown();
        return 0;
    }

    axiom_log("P1 loaded modules=%zu unresolved_names=%zu trap_calls=%u",
              g_loaded_count, g_unres_count, g_trap_calls);
    for (size_t i = 0; i < g_unres_count; ++i)
        axiom_log("P1 unresolved[%zu]: %s (x%u)", i, g_unres[i].name, g_unres[i].count);

    axiom_log_step("2 run initializers");
    for (size_t i = 0; i < g_loaded_count; ++i) {
        axiom_log("P1 initializers for %s", g_loaded_names[i]);
        axiom::run_initializers(g_loaded[i], init_observer, NULL);
        bool relro = axiom::protect_relro(g_loaded[i]);
        axiom_log("P1 %s: RELRO %s", g_loaded_names[i],
                  relro ? "protected" : "not protected");
    }

    axiom_log("P1 initializers: entries=%zu non-null=%zu", g_init_total,
              g_init_nonnull);
    if (g_init_nonnull == 0)
        axiom_log("P1 NOTE: .init_array entries are all NULL - Roblox's real init "
                  "runs from its ls_rbx_dyninit* sections at runtime (not reached yet)");

    axiom_log_step("3 done");
    char kv[320];
    snprintf(kv, sizeof(kv),
             "modules=%zu unresolved_names=%zu trap_calls=%u apk=2.750.2046",
             g_loaded_count, g_unres_count, g_trap_calls);
    const char *verdict = g_unres_count ? "INCONCLUSIVE" : "PASS";
    axiom_log_result(verdict, kv, NULL);

    run_current_thread_dtors();
    axiom_log_shutdown();
    return 0;
}
