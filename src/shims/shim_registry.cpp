// Axiom - shim registry, resolver and trap thunks (Phase 2).
//
// The registry aggregates one symbol table per translation unit.  Lookup is
// linear on purpose: it runs at load time (a few hundred relocations) and is
// trivial to audit.  A sorted index can replace it later without changing the
// API.
#include "internal.h"

#include <pthread.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

#ifdef AXIOM_ORBIS
#include <orbis/libkernel.h>
#endif

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS 0x1000
#endif
#ifndef MAP_PRIVATE
#define MAP_PRIVATE 0x2
#endif

namespace axiom {
namespace shim {

namespace {

void (*g_logger)(const char *line) = nullptr;

struct UnresolvedEntry {
    char name[128];
    unsigned hits;
};

constexpr size_t kMaxUnresolved = 2048;
UnresolvedEntry g_unresolved[kMaxUnresolved];
size_t g_unresolved_count = 0;
pthread_mutex_t g_unresolved_lock = PTHREAD_MUTEX_INITIALIZER;

struct LogOnceEntry {
    char key[128];
};
constexpr size_t kMaxLogOnce = 256;
LogOnceEntry g_log_once[kMaxLogOnce];
size_t g_log_once_count = 0;
pthread_mutex_t g_log_once_lock = PTHREAD_MUTEX_INITIALIZER;

struct Table {
    const Symbol *syms;
    size_t count;
};

Table g_tables[16];
size_t g_table_count = 0;
pthread_once_t g_tables_once = PTHREAD_ONCE_INIT;

void add_table(const Symbol *s, size_t n)
{
    if (s && n && g_table_count < sizeof(g_tables) / sizeof(g_tables[0]))
        g_tables[g_table_count++] = Table{s, n};
}

void init_tables()
{
    add_table(runtime_symbols(), runtime_symbol_count());
    add_table(libc_symbols(), libc_symbol_count());
    add_table(stdio_symbols(), stdio_symbol_count());
    add_table(pthread_symbols(), pthread_symbol_count());
    add_table(dl_symbols(), dl_symbol_count());
    add_table(math_symbols(), math_symbol_count());
    add_table(android_symbols(), android_symbol_count());
    add_table(media_symbols(), media_symbol_count());
    add_table(gles_symbols(), gles_symbol_count());
    add_table(setjmp_symbols(), setjmp_symbol_count());
    add_table(linux_symbols(), linux_symbol_count());
    add_table(net_symbols(), net_symbol_count());
}

// ---- trap thunks -------------------------------------------------------
// Each unresolved strong import gets a tiny x86_64 trampoline that passes
// its registry index to one C handler.  That is how the log names the exact
// symbol that was called instead of a generic "trap".
constexpr size_t kTrapStride = 16;
constexpr size_t kTrapPoolSize = 64 * 1024;

unsigned char *g_trap_pool = nullptr;
size_t g_trap_used = 0;
pthread_mutex_t g_trap_lock = PTHREAD_MUTEX_INITIALIZER;

extern "C" uintptr_t axiom_trap_handler(uint32_t index)
{
    if (index < g_unresolved_count) {
        unsigned prev =
            __atomic_fetch_add(&g_unresolved[index].hits, 1, __ATOMIC_RELAXED);
        if (prev == 0)
            detail::logf("unresolved import called: %s", g_unresolved[index].name);
    } else if (detail::log_once("trap-bad-index")) {
        detail::logf("unresolved import called: <bad index %u>", index);
    }
    return 0;
}

void *alloc_trap_pool()
{
    void *p = mmap(nullptr, kTrapPoolSize, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p != MAP_FAILED) return p;
#ifdef AXIOM_ORBIS
    void *q = nullptr;
    if (sceKernelMmap(nullptr, kTrapPoolSize, ORBIS_KERNEL_PROT_CPU_ALL,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0, &q) == 0)
        return q;
#endif
    return nullptr;
}

void *make_trap(uint32_t index)
{
    pthread_mutex_lock(&g_trap_lock);
    if (!g_trap_pool) g_trap_pool = (unsigned char *)alloc_trap_pool();
    if (!g_trap_pool || g_trap_used + kTrapStride > kTrapPoolSize) {
        pthread_mutex_unlock(&g_trap_lock);
        return nullptr;
    }
    unsigned char *code = g_trap_pool + g_trap_used;
    g_trap_used += kTrapStride;
    pthread_mutex_unlock(&g_trap_lock);

#if defined(__x86_64__)
    // movl $index, %eax ; jmp axiom_trap_handler
    code[0] = 0xb8;
    memcpy(code + 1, &index, 4);
    code[5] = 0xe9;
    int32_t rel = (int32_t)((uintptr_t)&axiom_trap_handler - ((uintptr_t)code + 10));
    memcpy(code + 6, &rel, 4);
    return code;
#else
    (void)index;
    (void)code;
    return nullptr;
#endif
}

void record_unresolved(const char *name, bool weak, void **out)
{
    pthread_mutex_lock(&g_unresolved_lock);
    size_t i;
    for (i = 0; i < g_unresolved_count; ++i)
        if (strcmp(g_unresolved[i].name, name) == 0) break;
    if (i == g_unresolved_count && g_unresolved_count < kMaxUnresolved) {
        snprintf(g_unresolved[g_unresolved_count].name,
                 sizeof(g_unresolved[0].name), "%s", name);
        g_unresolved_count++;
    }
    pthread_mutex_unlock(&g_unresolved_lock);

    if (weak) {
        *out = nullptr;  // ELF: unresolved weak binds to zero
        return;
    }
    void *trap = make_trap((uint32_t)i);
    if (!trap) {
        if (detail::log_once("trap-pool-exhausted"))
            detail::logf("no trap thunk for %s (pool exhausted); binding to 0",
                         name);
        *out = nullptr;
        return;
    }
    *out = trap;
}

const char *const g_sonames[] = {
    "libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so",
    "libmediandk.so", "libEGL.so", "libGLESv2.so", "libOpenSLES.so",
    "libOpenMAXAL.so", "libvulkan.so",
};

}  // namespace

// ======================================================================
// Public API
// ======================================================================
static void emit_line(const char *buf)
{
    char line[576];
    snprintf(line, sizeof(line), "[tid=%ld] %s", detail::current_tid(), buf);
    if (g_logger) {
        g_logger(line);
    } else {
        fprintf(stderr, "[shim] %s\n", line);
        fflush(stderr);
    }
}

void log(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    emit_line(buf);
}

namespace detail {
bool log_once(const char *key)
{
    if (!key || !*key) return false;
    pthread_mutex_lock(&g_log_once_lock);
    bool first = false;
    size_t i;
    for (i = 0; i < g_log_once_count; ++i)
        if (strcmp(g_log_once[i].key, key) == 0) break;
    if (i == g_log_once_count && g_log_once_count < kMaxLogOnce) {
        snprintf(g_log_once[g_log_once_count].key,
                 sizeof(g_log_once[0].key), "%s", key);
        g_log_once_count++;
        first = true;
    }
    pthread_mutex_unlock(&g_log_once_lock);
    return first;
}

void logf(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ::axiom::shim::emit_line(buf);
}
}  // namespace detail

void set_logger(void (*logger)(const char *line)) { g_logger = logger; }

void *resolve_symbol(const char *name, bool weak, void *user)
{
    (void)user;
    if (!name) return nullptr;
    const Symbol *s = find_symbol(name);
    if (s) return s->addr;
    void *out = nullptr;
    record_unresolved(name, weak, &out);
    return out;
}

bool provides_soname(const char *soname)
{
    if (!soname) return false;
    for (size_t i = 0; i < sizeof(g_sonames) / sizeof(g_sonames[0]); ++i)
        if (strcmp(soname, g_sonames[i]) == 0) return true;
    return false;
}

const Symbol *find_symbol(const char *name)
{
    if (!name) return nullptr;
    pthread_once(&g_tables_once, init_tables);
    for (size_t t = 0; t < g_table_count; ++t)
        for (size_t i = 0; i < g_tables[t].count; ++i)
            if (strcmp(g_tables[t].syms[i].name, name) == 0)
                return &g_tables[t].syms[i];
    return nullptr;
}

size_t symbol_count()
{
    pthread_once(&g_tables_once, init_tables);
    size_t n = 0;
    for (size_t t = 0; t < g_table_count; ++t) n += g_tables[t].count;
    return n;
}

const Symbol *symbol_at(size_t index)
{
    pthread_once(&g_tables_once, init_tables);
    for (size_t t = 0; t < g_table_count; ++t) {
        if (index < g_tables[t].count) return &g_tables[t].syms[index];
        index -= g_tables[t].count;
    }
    return nullptr;
}

size_t unresolved_count() { return g_unresolved_count; }
const char *unresolved_name(size_t index)
{
    return index < g_unresolved_count ? g_unresolved[index].name : "";
}
unsigned unresolved_hits(size_t index)
{
    return index < g_unresolved_count ? g_unresolved[index].hits : 0;
}

}  // namespace shim
}  // namespace axiom
