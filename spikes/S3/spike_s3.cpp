// Axiom S3 - TLS and C++ probe (gating).
//
// Loads an NDK-built Android x86_64 shared object (guest_s3.cpp, embedded in
// the pkg as a byte array) with the Phase 1 loader (src/loader.cpp), resolves
// its undefined libc/libc++ imports against shims in this file, then runs its
// C++ tests on Orbis threads. It answers docs/SPIKES.md S3:
//
//   * %fs:0x28 stack canary: readable, non-zero, stable per thread?
//   * thread_local: per-thread storage, correct init/destruction?
//   * C++ exceptions: throw/catch through guest .eh_frame on host threads?
//   * pthread mutex/cond: bionic-sized structs work via the side-table shim?
//   * static constructors: .init_array runs before the tests?
//
// The ELF loading itself now lives in src/loader.cpp (mapping, dynamic
// section, both hash tables, relocations, TLS registry, RELRO, module list).
// What stays probe-specific here:
//   - the bionic-to-Orbis shim table (pthread side table, FILE*, libc ABI);
//   - the per-thread C++ TLS-destructor list (__cxa_thread_atexit_impl);
//   - the per-thread canary install/restore around the guest run;
//   - the dl_iterate_phdr bionic struct layout.
//
// Log: /data/axiom/logs/S3.log via src/axiom_log.h. Result block at the end.

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <elf.h>
#include <orbis/libkernel.h>

#include "axiom_log.h"
#include "loader.h"

// Generated from the NDK-built .so by tools/bin2c.py.
#include "guest_blob.h"

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS 0x1000  // FreeBSD/Orbis value
#endif

// Older elf.h (FreeBSD 9-era headers) may lack some x86-64 relocation names.
#ifndef R_X86_64_DTPMOD64
#define R_X86_64_DTPMOD64 16
#endif
#ifndef R_X86_64_DTPOFF64
#define R_X86_64_DTPOFF64 17
#endif
#ifndef R_X86_64_TPOFF64
#define R_X86_64_TPOFF64 18
#endif
#ifndef R_X86_64_TLSDESC
#define R_X86_64_TLSDESC 36
#endif
#ifndef R_X86_64_IRELATIVE
#define R_X86_64_IRELATIVE 37
#endif
#ifndef PT_GNU_EH_FRAME
#define PT_GNU_EH_FRAME 0x6474e550
#endif
#ifndef DT_GNU_HASH
#define DT_GNU_HASH 0x6ffffef5
#endif

// ======================================================================
// Stack canary
//
// x86-64 code compiled with -fstack-protector reads %fs:0x28 (the canary
// slot both bionic and musl use). On Orbis threads that slot reads 0, so a
// guest canary check compares against a predictable value. Install a real
// per-thread canary for the duration of the guest run and put the original
// value back before the function that changed it returns - otherwise that
// function's own epilogue check would fail.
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
    x &= ~0xffull;  // low byte zero, like glibc's canary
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
//
// The guest TLS block itself is owned by src/loader.cpp. This key holds the
// list registered through __cxa_thread_atexit_impl (guest libc++ uses it for
// thread_local destructors); the key destructor runs the list in reverse at
// thread exit.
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
        axiom_log("S3 TLS: __tls_get_addr(module=%llu, offset=%llu) failed",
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

// Run the current thread's guest TLS destructors early (main thread; worker
// threads do it through the pthread key destructor at exit).
static void run_current_thread_dtors(void)
{
    pthread_once(&g_ctx_once, ctx_key_init);
    ThreadCtx *c = (ThreadCtx *)pthread_getspecific(g_ctx_key);
    if (!c) return;
    ctx_destructor(c);
    pthread_setspecific(g_ctx_key, NULL);
}

// ======================================================================
// dl_iterate_phdr shim
//
// Guest libc++'s static libunwind finds .eh_frame through dl_iterate_phdr.
// We report exactly one module: the guest .so. The struct layout follows
// bionic's <link.h> (the guest's headers), not Orbis's.
// ======================================================================
struct s3_dl_phdr_info {
    uintptr_t dlpi_addr;
    const char *dlpi_name;
    const Elf64_Phdr *dlpi_phdr;
    uint16_t dlpi_phnum;
    uint64_t dlpi_adds;
    uint64_t dlpi_subs;
    size_t dlpi_tls_modid;
    void *dlpi_tls_data;
};

extern "C" int s3_dl_iterate_phdr(int (*cb)(struct s3_dl_phdr_info *, size_t, void *),
                                 void *data)
{
    axiom::Module *m = axiom::module_at(0);
    if (!m) return 0;
    const Elf64_Phdr *phdr = NULL;
    uint16_t phnum = 0;
    uintptr_t base = 0;
    size_t tls_modid = 0;
    void *tls_data = NULL;
    if (!axiom::module_phdr(m, &phdr, &phnum, &base, &tls_modid, &tls_data)) return 0;
    struct s3_dl_phdr_info info;
    memset(&info, 0, sizeof(info));
    info.dlpi_addr = base;
    info.dlpi_name = axiom::module_name(m);
    info.dlpi_phdr = phdr;
    info.dlpi_phnum = phnum;
    info.dlpi_tls_modid = tls_modid;
    info.dlpi_tls_data = tls_data;
    return cb(&info, sizeof(info), data);
}

// ======================================================================
// pthread side table (bionic structs are opaque; host objects live here)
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
static MutexSlot g_mutexes[128];
static CondSlot g_conds[128];
static RwSlot g_rwlocks[32];
static pthread_mutex_t g_table_lock = PTHREAD_MUTEX_INITIALIZER;

static pthread_mutex_t *mutex_for(void *g)
{
    pthread_mutex_lock(&g_table_lock);
    for (int i = 0; i < 128; ++i) {
        if (g_mutexes[i].used && g_mutexes[i].guest == g) {
            pthread_mutex_unlock(&g_table_lock);
            return &g_mutexes[i].host;
        }
    }
    for (int i = 0; i < 128; ++i) {
        if (!g_mutexes[i].used) {
            g_mutexes[i].used = 1;
            g_mutexes[i].guest = g;
            pthread_mutex_init(&g_mutexes[i].host, NULL);
            pthread_mutex_unlock(&g_table_lock);
            return &g_mutexes[i].host;
        }
    }
    pthread_mutex_unlock(&g_table_lock);
    axiom_log("S3 pthread: mutex side table full");
    return NULL;
}

static pthread_cond_t *cond_for(void *g)
{
    pthread_mutex_lock(&g_table_lock);
    for (int i = 0; i < 128; ++i) {
        if (g_conds[i].used && g_conds[i].guest == g) {
            pthread_mutex_unlock(&g_table_lock);
            return &g_conds[i].host;
        }
    }
    for (int i = 0; i < 128; ++i) {
        if (!g_conds[i].used) {
            g_conds[i].used = 1;
            g_conds[i].guest = g;
            pthread_cond_init(&g_conds[i].host, NULL);
            pthread_mutex_unlock(&g_table_lock);
            return &g_conds[i].host;
        }
    }
    pthread_mutex_unlock(&g_table_lock);
    axiom_log("S3 pthread: cond side table full");
    return NULL;
}

static void slot_destroy_mutex(void *g)
{
    pthread_mutex_lock(&g_table_lock);
    for (int i = 0; i < 128; ++i)
        if (g_mutexes[i].used && g_mutexes[i].guest == g) {
            pthread_mutex_destroy(&g_mutexes[i].host);
            g_mutexes[i].used = 0;
        }
    pthread_mutex_unlock(&g_table_lock);
}
static pthread_rwlock_t *rwlock_for(void *g)
{
    pthread_mutex_lock(&g_table_lock);
    for (int i = 0; i < 32; ++i)
        if (g_rwlocks[i].used && g_rwlocks[i].guest == g) {
            pthread_mutex_unlock(&g_table_lock);
            return &g_rwlocks[i].host;
        }
    for (int i = 0; i < 32; ++i)
        if (!g_rwlocks[i].used) {
            g_rwlocks[i].used = 1;
            g_rwlocks[i].guest = g;
            pthread_rwlock_init(&g_rwlocks[i].host, NULL);
            pthread_mutex_unlock(&g_table_lock);
            return &g_rwlocks[i].host;
        }
    pthread_mutex_unlock(&g_table_lock);
    axiom_log("S3 pthread: rwlock side table full");
    return NULL;
}

static void slot_destroy_cond(void *g)
{
    pthread_mutex_lock(&g_table_lock);
    for (int i = 0; i < 128; ++i)
        if (g_conds[i].used && g_conds[i].guest == g) {
            pthread_cond_destroy(&g_conds[i].host);
            g_conds[i].used = 0;
        }
    pthread_mutex_unlock(&g_table_lock);
}

static void *s3_memchr(const void *s, int c, size_t n) { return (void *)memchr(s, c, n); }
static char *s3_strchr(const char *s, int c) { return (char *)strchr(s, c); }
static char *s3_strrchr(const char *s, int c) { return (char *)strrchr(s, c); }
static char *s3_strstr(const char *h, const char *n) { return (char *)strstr(h, n); }

extern "C" {
static int s3_mutex_lock(void *m) { pthread_mutex_t *h = mutex_for(m); return h ? pthread_mutex_lock(h) : EINVAL; }
static int s3_mutex_unlock(void *m) { pthread_mutex_t *h = mutex_for(m); return h ? pthread_mutex_unlock(h) : EINVAL; }
static int s3_mutex_trylock(void *m) { pthread_mutex_t *h = mutex_for(m); return h ? pthread_mutex_trylock(h) : EINVAL; }
static int s3_mutex_init(void *m, const void *) { (void)mutex_for(m); return 0; }
static int s3_mutex_destroy(void *m) { slot_destroy_mutex(m); return 0; }
static int s3_mutex_timedlock(void *m, const struct timespec *ts) { pthread_mutex_t *h = mutex_for(m); return h ? pthread_mutex_timedlock(h, ts) : EINVAL; }

static int s3_cond_wait(void *c, void *m)
{
    pthread_cond_t *hc = cond_for(c);
    pthread_mutex_t *hm = mutex_for(m);
    return (hc && hm) ? pthread_cond_wait(hc, hm) : EINVAL;
}
static int s3_cond_timedwait(void *c, void *m, const struct timespec *ts)
{
    pthread_cond_t *hc = cond_for(c);
    pthread_mutex_t *hm = mutex_for(m);
    return (hc && hm) ? pthread_cond_timedwait(hc, hm, ts) : EINVAL;
}
static int s3_cond_signal(void *c) { pthread_cond_t *h = cond_for(c); return h ? pthread_cond_signal(h) : EINVAL; }
static int s3_cond_broadcast(void *c) { pthread_cond_t *h = cond_for(c); return h ? pthread_cond_broadcast(h) : EINVAL; }
static int s3_cond_init(void *c, const void *) { (void)cond_for(c); return 0; }
static int s3_cond_destroy(void *c) { slot_destroy_cond(c); return 0; }

static int s3_rwlock_rdlock(void *g) { pthread_rwlock_t *h = rwlock_for(g); return h ? pthread_rwlock_rdlock(h) : EINVAL; }
static int s3_rwlock_wrlock(void *g) { pthread_rwlock_t *h = rwlock_for(g); return h ? pthread_rwlock_wrlock(h) : EINVAL; }
static int s3_rwlock_unlock(void *g) { pthread_rwlock_t *h = rwlock_for(g); return h ? pthread_rwlock_unlock(h) : EINVAL; }
static int s3_rwlock_init(void *g, const void *) { (void)rwlock_for(g); return 0; }
static int s3_rwlock_destroy(void *g) { (void)g; return 0; }

static uintptr_t s3_pthread_self(void) { return (uintptr_t)pthread_self(); }
static int s3_pthread_equal(uintptr_t a, uintptr_t b) { return a == b; }
}

// ======================================================================
// libc shims whose ABI is NOT the host's
// ======================================================================
static int *s3___errno(void) { return __errno_location(); }

static long s3_sysconf(int name)
{
    // bionic _SC_PAGESIZE is 39; musl's differs. Translate the ones a
    // library runtime realistically asks for and log the rest (this is the
    // ABI lesson from PROJECT_SPEC section 4 - never pass selectors through).
    if (name == 39) return sysconf(_SC_PAGESIZE);       // bionic _SC_PAGESIZE
    if (name == 40) return sysconf(_SC_PHYS_PAGES);     // bionic _SC_PHYS_PAGES
    if (name == 41) return sysconf(_SC_AVPHYS_PAGES);   // bionic _SC_AVPHYS_PAGES
    if (name == 0) return 1;                            // bionic _SC_ARG_MAX? (logged)
    axiom_log("S3 sysconf: bionic selector %d not translated -> -1", name);
    return -1;
}

static int s3_android_log_write(int prio, const char *tag, const char *text)
{
    (void)prio;
    axiom_log("[android_log] %s: %s", tag ? tag : "?", text ? text : "");
    return 0;
}

static int s3_android_log_print(int prio, const char *tag, const char *fmt, ...)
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

static void s3_stack_chk_fail(void)
{
    axiom_log("S3 FATAL: __stack_chk_fail called - guest canary mismatch");
    abort();
}

// bionic's pthread_atfork entry point (libc++ references it). dso_handle is
// bionic bookkeeping the host's atfork does not need.
static int s3_register_atfork(void (*prepare)(void), void (*parent)(void),
                              void (*child)(void), void *dso)
{
    (void)dso;
    return pthread_atfork(prepare, parent, child);
}

// The guest's libc++abi calls syscall(SYS_gettid) in __cxa_guard_acquire
// (x86_64 number 186). Any stable per-thread value works there; Orbis has no
// gettid wrapper, so pthread_self() is the id. Everything else is ENOSYS.
static long s3_syscall(long n, ...)
{
    if (n == 186) return (long)(uintptr_t)pthread_self();
    axiom_log("S3 syscall(%ld) -> ENOSYS", n);
    errno = ENOSYS;
    return -1;
}

static int s3_system_property_get(const char *name, char *value)
{
    axiom_log("S3 __system_property_get(%s) -> not found", name ? name : "?");
    if (value) value[0] = '\0';
    return 0;
}

static unsigned long s3_getauxval(unsigned long type)
{
    axiom_log("S3 getauxval(%lu) -> 0", type);
    return 0;
}

// The guest's FILE* globals: bionic exposes `FILE *stderr` variables. Point
// them at the host's streams (the guest only ever passes the value through).
static FILE *s3_stdin;
static FILE *s3_stdout;
static FILE *s3_stderr;

// bionic exposes stdio as the array __sF. The guest only knows the bionic
// layout, so any FILE* that points into this stand-in maps to the host's
// stderr (the only stream libc++'s error paths write to).
static unsigned char s3__sF[0x1000];

static FILE *translate_file(FILE *f)
{
    uintptr_t p = (uintptr_t)f;
    uintptr_t b = (uintptr_t)s3__sF;
    if (p >= b && p < b + sizeof(s3__sF)) return stderr;
    return f;
}

static int s3_fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(translate_file(f), fmt, ap);
    va_end(ap);
    return r;
}

static int s3_vfprintf(FILE *f, const char *fmt, va_list ap)
{
    return vfprintf(translate_file(f), fmt, ap);
}

static size_t s3_fwrite(const void *ptr, size_t size, size_t n, FILE *f)
{
    return fwrite(ptr, size, n, translate_file(f));
}

static int s3_fputc(int c, FILE *f) { return fputc(c, translate_file(f)); }
static int s3_fflush(FILE *f) { return fflush(translate_file(f)); }

static int s3_vasprintf(char **out, const char *fmt, va_list ap)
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

static void s3_android_set_abort_message(const char *msg)
{
    axiom_log("android_set_abort_message: %s", msg ? msg : "(null)");
}

static void s3_syslog(int prio, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    axiom_log("[syslog %d] %s", prio, buf);
}

static void s3_openlog(const char *ident, int option, int facility)
{
    (void)option; (void)facility;
    axiom_log("[openlog] %s", ident ? ident : "");
}
static void s3_closelog(void) {}

// libc++abi expects libc to provide these on Android. The probe has no
// process-level destructors that matter, so they are recorded as a no-op
// instead of dragging in the host's C++ runtime.
static int s3_cxa_atexit(void (*fn)(void *), void *arg, void *dso)
{
    (void)fn; (void)arg; (void)dso;
    return 0;
}
static void s3_cxa_finalize(void *dso) { (void)dso; }

// ======================================================================
// C++ runtime shims (only reached if libc++abi inside the guest leaves them
// undefined - the guest normally carries its own)
// ======================================================================
static void *s3_new(size_t n) { return malloc(n ? n : 1); }
static void *s3_new_array(size_t n) { return malloc(n ? n : 1); }
static void s3_delete(void *p) { free(p); }
static void s3_delete_array(void *p) { free(p); }
static void s3_delete_sized(void *p, size_t) { free(p); }
static void s3_delete_array_sized(void *p, size_t) { free(p); }

// ======================================================================
// Shim table: guest symbol name -> host address
// ======================================================================
struct Shim {
    const char *name;
    void *addr;
};
#define S(name) {#name, (void *)&::name}
#define SH(name, fn) {name, (void *)&fn}

static const Shim g_shims[] = {
    // ---- thread-local storage / unwind registration (ours)
    SH("__tls_get_addr", __tls_get_addr),
    SH("__cxa_thread_atexit_impl", __cxa_thread_atexit_impl),
    SH("dl_iterate_phdr", s3_dl_iterate_phdr),

    // ---- pthread (side-table translation)
    SH("pthread_mutex_lock", s3_mutex_lock),
    SH("pthread_mutex_unlock", s3_mutex_unlock),
    SH("pthread_mutex_trylock", s3_mutex_trylock),
    SH("pthread_mutex_init", s3_mutex_init),
    SH("pthread_mutex_destroy", s3_mutex_destroy),
    SH("pthread_mutex_timedlock", s3_mutex_timedlock),
    SH("pthread_cond_wait", s3_cond_wait),
    SH("pthread_cond_timedwait", s3_cond_timedwait),
    SH("pthread_cond_signal", s3_cond_signal),
    SH("pthread_cond_broadcast", s3_cond_broadcast),
    SH("pthread_cond_init", s3_cond_init),
    SH("pthread_cond_destroy", s3_cond_destroy),
    // bionic's headers sometimes redirect to the internal names
    SH("__pthread_mutex_lock", s3_mutex_lock),
    SH("__pthread_mutex_unlock", s3_mutex_unlock),
    SH("__pthread_mutex_trylock", s3_mutex_trylock),
    SH("__pthread_mutex_timedlock", s3_mutex_timedlock),
    SH("__pthread_mutex_init", s3_mutex_init),
    SH("__pthread_mutex_destroy", s3_mutex_destroy),
    SH("__pthread_cond_wait", s3_cond_wait),
    SH("__pthread_cond_timedwait", s3_cond_timedwait),
    SH("__pthread_cond_signal", s3_cond_signal),
    SH("__pthread_cond_broadcast", s3_cond_broadcast),
    SH("__pthread_cond_init", s3_cond_init),
    SH("__pthread_cond_destroy", s3_cond_destroy),
    SH("pthread_self", s3_pthread_self),
    SH("pthread_equal", s3_pthread_equal),

    // ---- libc functions where the host ABI matches the bionic ABI
    S(malloc), S(calloc), S(realloc), S(free), S(memcpy), S(memmove), S(memset),
    S(memcmp), S(strlen), S(strnlen), S(strcmp), S(strncmp),
    S(strcpy), S(strncpy), S(strcat),
    S(strerror), S(abort), S(exit), S(_exit), S(snprintf), S(vsnprintf),
    S(printf), S(fputs), S(fopen), S(fclose), S(posix_memalign),
    S(clock_gettime), S(gettimeofday), S(nanosleep), S(usleep),
    S(sched_yield), S(mmap), S(munmap), S(mprotect), S(pthread_key_create),
    S(pthread_key_delete), S(pthread_getspecific), S(pthread_setspecific),
    S(pthread_once), S(pthread_join), S(pthread_detach), S(pthread_exit),

    // ---- bionic FILE* globals (the symbol is the address of a pointer)
    SH("stdin", s3_stdin),
    SH("stdout", s3_stdout),
    SH("stderr", s3_stderr),

    // ---- ABI-translated libc
    SH("fprintf", s3_fprintf),
    SH("vfprintf", s3_vfprintf),
    SH("fwrite", s3_fwrite),
    SH("fputc", s3_fputc),
    SH("fflush", s3_fflush),
    SH("vasprintf", s3_vasprintf),
    SH("__sF", s3__sF),
    SH("android_set_abort_message", s3_android_set_abort_message),
    SH("syslog", s3_syslog),
    SH("openlog", s3_openlog),
    SH("closelog", s3_closelog),
    SH("__cxa_atexit", s3_cxa_atexit),
    SH("__cxa_finalize", s3_cxa_finalize),
    SH("pthread_rwlock_rdlock", s3_rwlock_rdlock),
    SH("pthread_rwlock_wrlock", s3_rwlock_wrlock),
    SH("pthread_rwlock_unlock", s3_rwlock_unlock),
    SH("pthread_rwlock_init", s3_rwlock_init),
    SH("pthread_rwlock_destroy", s3_rwlock_destroy),
    SH("memchr", s3_memchr),
    SH("strchr", s3_strchr),
    SH("strrchr", s3_strrchr),
    SH("strstr", s3_strstr),
    SH("__errno", s3___errno),
    SH("sysconf", s3_sysconf),
    SH("__android_log_write", s3_android_log_write),
    SH("__android_log_print", s3_android_log_print),
    SH("__register_atfork", s3_register_atfork),
    SH("syscall", s3_syscall),
    SH("__stack_chk_fail", s3_stack_chk_fail),
    SH("__system_property_get", s3_system_property_get),
    SH("getauxval", s3_getauxval),

    // ---- C++ runtime allocation (the guest's own libc++abi normally defines
    // the rest; anything left undefined is logged and gets the trap stub)
    SH("_Znwm", s3_new),
    SH("_Znam", s3_new_array),
    SH("_ZdlPv", s3_delete),
    SH("_ZdaPv", s3_delete_array),
    SH("_ZdlPvm", s3_delete_sized),
    SH("_ZdaPvm", s3_delete_array_sized),
};
#undef S
#undef SH

static unsigned g_unresolved = 0;
static unsigned g_trap_calls = 0;

extern "C" uintptr_t s3_trap_stub(void)
{
    ++g_trap_calls;
    axiom_log("S3 trap stub called (an unresolved guest symbol was invoked)");
    return 0;
}

static void *resolve_guest_symbol(const char *name, bool weak)
{
    for (size_t i = 0; i < sizeof(g_shims) / sizeof(g_shims[0]); ++i) {
        if (strcmp(g_shims[i].name, name) == 0) {
            return g_shims[i].addr;
        }
    }
    ++g_unresolved;
    axiom_log("S3 unresolved guest symbol: %s -> %s", name,
              weak ? "0 (weak)" : "trap stub");
    return weak ? NULL : (void *)&s3_trap_stub;
}

// ======================================================================
// ELF loader (src/loader.cpp)
// ======================================================================
static axiom::Module *g_guest = NULL;

static void loader_log(const char *line, void *user)
{
    (void)user;
    axiom_log("%s", line);
}

static bool loader_resolve_needed(const char *soname, void *user)
{
    (void)soname;
    (void)user;
    // The S3 guest needs libc/libm/libdl: that is the Orbis process itself
    // plus the shim table, so every NEEDED name is satisfied.
    return true;
}

static void *loader_resolve_symbol(const char *name, bool weak, void *user)
{
    (void)user;
    return resolve_guest_symbol(name, weak);
}

static bool load_guest(const unsigned char *data, size_t len)
{
    axiom_log_step("1 load guest");
    axiom::LoadOptions opts;
    opts.name = "libaxiom_s3_guest.so";
    opts.resolve_symbol = loader_resolve_symbol;
    opts.resolve_needed = loader_resolve_needed;
    opts.log = loader_log;
    opts.run_initializers = true;
    opts.protect_relro = true;
    g_guest = axiom::load_module(data, len, opts);
    return g_guest != NULL;
}

static void *guest_sym(const char *name)
{
    return axiom::find_symbol(g_guest, name);
}


// ======================================================================
// Worker threads
// ======================================================================
struct WorkerArg {
    int id;
    int tls_delta;
    int mutex_iters;
    int pingpong_rounds;
    int do_exception;
    int mutex_rc;
    int pingpong_rc;
    int tls_rc;
    int exception_rc;
    uint64_t canary1;
    uint64_t canary2;
};

static uint64_t (*p_canary)(uint64_t *) = NULL;
static int (*p_tls_bump)(int) = NULL;
static int (*p_mutex_add)(int) = NULL;
static int (*p_pingpong)(int, int) = NULL;
static int (*p_throw_catch)(int) = NULL;

static void *worker_main(void *p)
{
    CanaryGuard canary;
    WorkerArg *a = (WorkerArg *)p;
    uint64_t c1 = 0, c2 = 0;
    p_canary(&c1);
    p_canary(&c2);
    a->canary1 = c1;
    a->canary2 = c2;
    a->tls_rc = p_tls_bump(a->tls_delta);
    a->mutex_rc = p_mutex_add(a->mutex_iters);
    a->pingpong_rc = p_pingpong(a->id, a->pingpong_rounds);
    if (a->do_exception) a->exception_rc = p_throw_catch(a->id + 5);
    // Run this thread's guest TLS destructors while the canary is still
    // installed; the pthread-key destructor would run them after we return.
    run_current_thread_dtors();
    return NULL;
}

// ======================================================================
// main
// ======================================================================
int main(void)
{
    axiom_log_init("S3");
    CanaryGuard canary;
    axiom_log("S3 guest blob: %u bytes", axiom_s3_guest_so_len);

    s3_stdin = stdin;
    s3_stdout = stdout;
    s3_stderr = stderr;

    bool loaded = load_guest(axiom_s3_guest_so, axiom_s3_guest_so_len);
    if (!loaded) {
        axiom_log_result("FAIL", "guest .so did not load", NULL);
        axiom_log_shutdown();
        return 0;
    }

    axiom_log_step("6 resolve exports");
    int (*p_abi)(void) = (int (*)(void))guest_sym("axiom_s3_abi_version");
    int (*p_ctor)(void) = (int (*)(void))guest_sym("axiom_s3_ctor_value");
    p_tls_bump = (int (*)(int))guest_sym("axiom_s3_tls_bump");
    int (*p_tls_dtors)(void) = (int (*)(void))guest_sym("axiom_s3_tls_dtors");
    p_canary = (uint64_t (*)(uint64_t *))guest_sym("axiom_s3_canary");
    p_mutex_add = (int (*)(int))guest_sym("axiom_s3_mutex_add");
    int (*p_counter)(void) = (int (*)(void))guest_sym("axiom_s3_counter");
    p_pingpong = (int (*)(int, int))guest_sym("axiom_s3_pingpong");
    int (*p_pp_done)(void) = (int (*)(void))guest_sym("axiom_s3_pingpong_done");
    p_throw_catch = (int (*)(int))guest_sym("axiom_s3_throw_catch");
    if (!p_abi || !p_ctor || !p_tls_bump || !p_tls_dtors || !p_canary || !p_mutex_add ||
        !p_counter || !p_pingpong || !p_pp_done || !p_throw_catch) {
        axiom_log("S3 FAIL: a required guest export is missing");
        axiom_log_result("FAIL", "missing guest export", NULL);
        axiom_log_shutdown();
        return 0;
    }
    axiom_log("S3 guest ABI version %d", p_abi());

    // ---- static constructors
    axiom_log_step("7 static constructor");
    int ctor = p_ctor();
    bool ctor_ok = ctor == 0x53433354;
    axiom_log("S3 ctor value=0x%08x (%s)", (unsigned)ctor, ctor_ok ? "EXPECTED" : "WRONG");

    // ---- canary on the main thread
    axiom_log_step("8 stack canary");
    uint64_t canary1 = 0, canary2 = 0, host_canary = 0;
    __asm__ __volatile__("movq %%fs:0x28, %0" : "=r"(host_canary));
    p_canary(&canary1);
    p_canary(&canary2);
    bool canary_ok = canary1 != 0 && canary1 == canary2 && canary1 == host_canary;
    axiom_log("S3 main canary: host=0x%016llx guest1=0x%016llx guest2=0x%016llx (%s)",
              (unsigned long long)host_canary, (unsigned long long)canary1,
              (unsigned long long)canary2, canary_ok ? "STABLE" : "MISMATCH/ZERO");

    // ---- TLS on the main thread
    axiom_log_step("9 thread_local main");
    int tls_main1 = p_tls_bump(3);
    int tls_main2 = p_tls_bump(1);
    bool tls_main_ok = (tls_main1 / 1000) == 3 && (tls_main2 / 1000) == 4;
    axiom_log("S3 main TLS bump(3)=%d bump(1)=%d (%s)", tls_main1, tls_main2,
              tls_main_ok ? "EXPECTED 3 then 4" : "WRONG");

    // ---- phase 1: two worker threads (TLS independence, mutex, condvar)
    axiom_log_step("10 worker threads");
    WorkerArg wa = {0, 5, 5000, 100, 0, 0, 0, 0, 0, 0, 0};
    WorkerArg wb = {1, 2, 5000, 100, 0, 0, 0, 0, 0, 0, 0};
    pthread_t ta, tb;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    int rca = pthread_create(&ta, &attr, worker_main, &wa);
    int rcb = pthread_create(&tb, &attr, worker_main, &wb);
    axiom_log("S3 pthread_create: a=%d b=%d", rca, rcb);
    if (rca == 0) pthread_join(ta, NULL);
    if (rcb == 0) pthread_join(tb, NULL);

    bool worker_tls_ok = (wa.tls_rc / 1000) == 5 && (wb.tls_rc / 1000) == 2 &&
                         (tls_main2 / 1000) == 4;
    axiom_log("S3 worker TLS: a=%d b=%d main=%d (%s)", wa.tls_rc, wb.tls_rc, tls_main2,
              worker_tls_ok ? "INDEPENDENT" : "WRONG");
    bool worker_canary_ok = wa.canary1 != 0 && wa.canary1 == wa.canary2 &&
                            wb.canary1 != 0 && wb.canary1 == wb.canary2;
    axiom_log("S3 worker canary: a=0x%016llx b=0x%016llx (%s)",
              (unsigned long long)wa.canary1, (unsigned long long)wb.canary1,
              worker_canary_ok ? "STABLE" : "MISMATCH/ZERO");

    int counter = p_counter();
    bool mutex_ok = wa.mutex_rc == 0 && wb.mutex_rc == 0 && counter == 10000;
    axiom_log("S3 mutex: counter=%d expected=10000 rc a=%d b=%d (%s)", counter,
              wa.mutex_rc, wb.mutex_rc, mutex_ok ? "OK" : "WRONG");

    int pp_done = p_pp_done();
    bool pp_ok = wa.pingpong_rc == 0 && wb.pingpong_rc == 0 && pp_done == 200;
    axiom_log("S3 condvar ping-pong: done=%d expected=200 rc a=%d b=%d (%s)", pp_done,
              wa.pingpong_rc, wb.pingpong_rc, pp_ok ? "OK" : "FAILED");

    // Both worker threads are gone: their thread_local destructors must have
    // run through the pthread-key destructor by now.
    int dtors_phase1 = p_tls_dtors();

    // ---- C++ exceptions: main thread first (a worker crash cannot hide it)
    axiom_log_step("11 C++ exceptions");
    int exc_main = p_throw_catch(7);
    bool exc_main_ok = exc_main == 14;
    axiom_log("S3 exception main: throw/catch(7)=%d expected=14 (%s)", exc_main,
              exc_main_ok ? "OK" : "WRONG");

    // ---- phase 2: exception on an Orbis worker thread (separate, so a crash
    // here cannot hide the phase-1 results already logged above)
    WorkerArg wc = {2, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    pthread_t tc;
    int rcc = pthread_create(&tc, &attr, worker_main, &wc);
    axiom_log("S3 pthread_create (exception worker): %d", rcc);
    if (rcc == 0) pthread_join(tc, NULL);
    pthread_attr_destroy(&attr);
    bool exc_worker_ok = wc.exception_rc == 14;
    axiom_log("S3 exception worker thread: throw/catch(7)=%d expected=14 (%s)",
              wc.exception_rc, exc_worker_ok ? "OK" : "WRONG");
    worker_canary_ok = worker_canary_ok && wc.canary1 != 0 && wc.canary1 == wc.canary2;
    int dtors_phase2 = p_tls_dtors();

    // ---- TLS destructors: workers already exited; main runs now
    run_current_thread_dtors();
    int dtors_after = p_tls_dtors();
    bool dtors_ok = dtors_phase1 == 2 && dtors_phase2 == 3 && dtors_after == 4;
    axiom_log("S3 thread_local destructors: after phase1=%d after phase2=%d after main=%d "
              "expected 2/3/4 (%s)",
              dtors_phase1, dtors_phase2, dtors_after, dtors_ok ? "OK" : "WRONG");

    // ---- verdict
    bool pass = ctor_ok && canary_ok && worker_canary_ok && tls_main_ok && worker_tls_ok &&
                mutex_ok && pp_ok && exc_main_ok && exc_worker_ok && dtors_ok;
    bool conclusive = g_trap_calls == 0 && g_unresolved == 0;
    const char *verdict = pass ? (conclusive ? "PASS" : "INCONCLUSIVE") : "FAIL";
    char kv[800];
    snprintf(kv, sizeof(kv),
             "ctor=%s canary=%s worker_canary=%s main_tls=%s worker_tls=%s mutex=%s cond=%s "
             "exc_main=%s exc_worker=%s tls_dtors=%s unresolved=%u trap_calls=%u",
             ctor_ok ? "ok" : "BAD", canary_ok ? "ok" : "BAD",
             worker_canary_ok ? "ok" : "BAD",
             tls_main_ok ? "ok" : "BAD", worker_tls_ok ? "ok" : "BAD",
             mutex_ok ? "ok" : "BAD", pp_ok ? "ok" : "BAD",
             exc_main_ok ? "ok" : "BAD", exc_worker_ok ? "ok" : "BAD",
             dtors_ok ? "ok" : "BAD", g_unresolved, g_trap_calls);
    axiom_log_result(verdict, kv, NULL);
    axiom_log_shutdown();
    return 0;
}
