// Axiom - runtime and thread-local shims (Phase 2).
//
// These are the pieces the loader and the guest C++ runtime need before any
// libc call: TLS access, thread_local destructors, atexit/atfork, and the
// stack-protector canary the guest reads at %fs:0x28.
#include "internal.h"

#include <pthread.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "loader.h"  // axiom::tls_get_addr

extern "C" int __cxa_atexit(void (*)(void *), void *, void *);
extern "C" void __cxa_finalize(void *);

namespace axiom {
namespace shim {

namespace {

struct AtexitNode {
    void (*func)(void *);
    void *obj;
    AtexitNode *next;
};

struct ThreadCtx {
    AtexitNode *atexit;
};

pthread_key_t g_ctx_key;
pthread_once_t g_ctx_once = PTHREAD_ONCE_INIT;

void ctx_destructor(void *p)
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

void ctx_key_init() { pthread_key_create(&g_ctx_key, ctx_destructor); }

ThreadCtx *ctx_get()
{
    pthread_once(&g_ctx_once, ctx_key_init);
    ThreadCtx *c = (ThreadCtx *)pthread_getspecific(g_ctx_key);
    if (!c) {
        c = (ThreadCtx *)calloc(1, sizeof(*c));
        if (c) pthread_setspecific(g_ctx_key, c);
    }
    return c;
}

uintptr_t g_stack_chk_guard = 0;

uint64_t make_canary()
{
    static uint64_t counter = 0;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t x = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    x ^= (uint64_t)(uintptr_t)pthread_self();
    x ^= (uint64_t)(uintptr_t)&ts;
    x ^= __atomic_add_fetch(&counter, 1, __ATOMIC_RELAXED) * 0x9e3779b97f4a7c15ull;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    x &= ~0xffull;
    return x ? x : 0x9e3779b97f4a7c00ull;
}

}  // namespace

void thread_init()
{
#if defined(__x86_64__)
    uint64_t cur = 0;
    __asm__ __volatile__("movq %%fs:0x28, %0" : "=r"(cur));
    if (!cur) {
        cur = make_canary();
        __asm__ __volatile__("movq %0, %%fs:0x28" ::"r"(cur) : "memory");
    }
    g_stack_chk_guard = (uintptr_t)cur;
#else
    if (!g_stack_chk_guard) g_stack_chk_guard = (uintptr_t)make_canary();
#endif
    ctx_get();
}

void thread_fini()
{
    // Guest-facing pthread-key destructors first: guest thread_local objects
    // may hold the last references the destructors below release.
    pthread_keys_thread_fini();
    pthread_once(&g_ctx_once, ctx_key_init);
    ThreadCtx *c = (ThreadCtx *)pthread_getspecific(g_ctx_key);
    if (!c) return;
    pthread_setspecific(g_ctx_key, nullptr);
    ctx_destructor(c);
}

// ======================================================================
// Symbols
// ======================================================================
namespace {

struct TlsIndex {
    uint64_t ti_module;
    uint64_t ti_offset;
};

extern "C" void *axiom_tls_get_addr(TlsIndex *ti)
{
    void *p = axiom::tls_get_addr(ti->ti_module, ti->ti_offset);
    if (!p)
        detail::logf("__tls_get_addr(module=%llu, offset=%llu) failed",
                     (unsigned long long)ti->ti_module,
                     (unsigned long long)ti->ti_offset);
    return p;
}

extern "C" int axiom_cxa_thread_atexit_impl(void (*func)(void *), void *obj,
                                           void *dso)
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

extern "C" int axiom_register_atfork(void (*prepare)(void), void (*parent)(void),
                                    void (*child)(void), void *dso)
{
    // Bionic's __register_atfork only feeds fork(), which Axiom refuses on
    // Orbis. The old answer handed guest function pointers to the host
    // pthread layer for nothing; ProsperoBlox answers this with a plain
    // success too (src/libc_extra.c: X("__register_atfork", x_zero)). Keep
    // the allocator bootstrap and every other guest init path free of host
    // calls that hold guest pointers.
    (void)prepare;
    (void)parent;
    (void)child;
    (void)dso;
    return 0;
}

extern "C" void axiom_stack_chk_fail()
{
    detail::logf("FATAL: __stack_chk_fail - guest stack canary mismatch");
    abort();
}

const Symbol kRuntimeSymbols[] = {
    AXIOM_SHIM("__tls_get_addr", axiom_tls_get_addr),
    AXIOM_SHIM("__cxa_thread_atexit_impl", axiom_cxa_thread_atexit_impl),
    AXIOM_SHIM("__register_atfork", axiom_register_atfork),
    AXIOM_SHIM("__cxa_atexit", __cxa_atexit),
    AXIOM_SHIM("__cxa_finalize", __cxa_finalize),
    AXIOM_SHIM("__stack_chk_fail", axiom_stack_chk_fail),
    {"__stack_chk_guard", reinterpret_cast<void *>(&g_stack_chk_guard)},
};

}  // namespace

const Symbol *runtime_symbols() { return kRuntimeSymbols; }
size_t runtime_symbol_count()
{
    return sizeof(kRuntimeSymbols) / sizeof(kRuntimeSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
