// Axiom - runtime and thread-local shims (Phase 2).
//
// These are the pieces the loader and the guest C++ runtime need before any
// libc call: TLS access, thread_local destructors, atexit/atfork, and the
// stack-protector canary the guest reads at %fs:0x28.
#include "internal.h"

#include <pthread.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "loader.h"  // axiom::tls_get_addr, module_resolve_address
#include "signal_guard.h"

extern "C" int __cxa_atexit(void (*)(void *), void *, void *);
extern "C" void __cxa_finalize(void *);

// Switching %fs:0x28 between the host and guest canaries must not have a
// compiler stack-protector prologue in the function doing the switch: the
// prologue saves the old canary and the epilogue would compare it against the
// new one.  Host test builds default to -fstack-protector-strong.
#if defined(__clang__) || defined(__GNUC__)
#define AXIOM_NO_STACK_PROTECTOR __attribute__((no_stack_protector))
#else
#define AXIOM_NO_STACK_PROTECTOR
#endif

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
    uint64_t saved_fs_canary;
    bool canary_saved;
    bool start_logged;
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

uint64_t read_fs0()
{
#if defined(__x86_64__)
    uint64_t v = 0;
    __asm__ __volatile__("movq %%fs:0, %0" : "=r"(v));
    return v;
#else
    return 0;
#endif
}

uint64_t read_fs_canary()
{
#if defined(__x86_64__)
    uint64_t v = 0;
    __asm__ __volatile__("movq %%fs:0x28, %0" : "=r"(v));
    return v;
#else
    return 0;
#endif
}

void write_fs_canary(uint64_t v)
{
#if defined(__x86_64__)
    __asm__ __volatile__("movq %0, %%fs:0x28" ::"r"(v) : "memory");
#else
    (void)v;
#endif
}

}  // namespace

namespace detail {
long current_tid()
{
#if defined(AXIOM_ORBIS)
    // Match the guest-visible gettid shim on Orbis.
    return (long)(uintptr_t)pthread_self();
#elif defined(SYS_gettid)
    return (long)syscall(SYS_gettid);
#else
    return (long)(uintptr_t)pthread_self();
#endif
}
}  // namespace detail

namespace {

// Bionic has one process-wide canary shared by libc's __stack_chk_guard
// symbol and every thread's %fs:0x28 slot.  Libroblox uses both forms (the
// global GOT entry in most functions, %fs:0x28 directly in others), so a new
// thread must never replace the process canary while older frames still hold
// it.  Initialize it exactly once and copy that value into every guest thread.
uintptr_t ensure_stack_guard()
{
    uintptr_t g = __atomic_load_n(&g_stack_chk_guard, __ATOMIC_ACQUIRE);
    if (g) return g;
    uintptr_t candidate = (uintptr_t)make_canary();
    uintptr_t expected = 0;
    if (__atomic_compare_exchange_n(&g_stack_chk_guard, &expected, candidate, false,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return candidate;
    return expected ? expected : __atomic_load_n(&g_stack_chk_guard, __ATOMIC_ACQUIRE);
}

}  // namespace

AXIOM_NO_STACK_PROTECTOR void thread_init()
{
    ThreadCtx *c = ctx_get();
    uintptr_t guard = ensure_stack_guard();
    uint64_t old_canary = read_fs_canary();
    if (c && !c->canary_saved) {
        c->saved_fs_canary = old_canary;
        c->canary_saved = true;
    }
    write_fs_canary((uint64_t)guard);
    if (c && !c->start_logged) {
        c->start_logged = true;
        // Report the real stack, not just the requested default. On Orbis
        // pthread_getattr_np is libkernel's pthread_attr_get_np (needs an
        // initialised attr); on the host glibc/Bionic initialise it itself.
        void *stack_addr = nullptr;
        size_t stack_size = 0;
        int stack_rc = -1;
        pthread_attr_t attr;
        memset(&attr, 0, sizeof(attr));
#if defined(AXIOM_ORBIS)
        if (pthread_attr_init(&attr) == 0) {
            stack_rc = pthread_getattr_np(pthread_self(), &attr);
            if (stack_rc == 0) {
                void *sa = nullptr;
                size_t sz = 0;
                if (pthread_attr_getstack(&attr, &sa, &sz) == 0 && sz) {
                    stack_addr = sa;
                    stack_size = sz;
                } else if (pthread_attr_getstacksize(&attr, &sz) == 0) {
                    stack_size = sz;
                }
            }
            pthread_attr_destroy(&attr);
        }
#else
        stack_rc = pthread_getattr_np(pthread_self(), &attr);
        if (stack_rc == 0) {
            void *sa = nullptr;
            size_t sz = 0;
            if (pthread_attr_getstack(&attr, &sa, &sz) == 0 && sz) {
                stack_addr = sa;
                stack_size = sz;
            } else if (pthread_attr_getstacksize(&attr, &sz) == 0) {
                stack_size = sz;
            }
            pthread_attr_destroy(&attr);
        }
#endif
        axiom::ThreadAltStackStatus alt;
        bool alt_ok = axiom::signal_guard_ensure_thread_altstack(&alt);
        long tid = detail::current_tid();
        detail::logf("thread start: tid=%ld self=0x%llx fs0=0x%llx "
                     "fs28_old=0x%llx fs28_new=0x%llx guard=0x%llx errno=%d "
                     "stack=%p size=%llu stack_rc=%d altstack=%s sp=%p "
                     "alt_size=%llu alt_err=%d",
                     tid, (unsigned long long)(uintptr_t)pthread_self(),
                     (unsigned long long)read_fs0(),
                     (unsigned long long)old_canary,
                     (unsigned long long)read_fs_canary(),
                     (unsigned long long)guard, *detail::guest_errno(),
                     stack_addr, (unsigned long long)stack_size, stack_rc,
                     alt_ok ? "ok" : "FAILED", alt.sp,
                     (unsigned long long)alt.size, alt.err);
    }
}

AXIOM_NO_STACK_PROTECTOR void thread_fini()
{
    // Guest-facing pthread-key destructors first: guest thread_local objects
    // may hold the last references the destructors below release.
    pthread_keys_thread_fini();
    pthread_once(&g_ctx_once, ctx_key_init);
    ThreadCtx *c = (ThreadCtx *)pthread_getspecific(g_ctx_key);
    if (!c) return;
    pthread_setspecific(g_ctx_key, nullptr);
    bool restore = c->canary_saved;
    uint64_t saved = c->saved_fs_canary;
    detail::logf("thread exit: tid=%ld self=0x%llx",
                 detail::current_tid(),
                 (unsigned long long)(uintptr_t)pthread_self());
    ctx_destructor(c);
    // Thread trampolines return through host pthread frames.  Restore the
    // host canary those frames were compiled against after guest destructors.
    if (restore) write_fs_canary(saved);
    axiom::signal_guard_release_thread_altstack();
}

// AttachCurrentThread can be called by a thread that was not created through
// the guest pthread shim.  Eagerly initialize its guest TLS state/canary.
extern "C" AXIOM_NO_STACK_PROTECTOR void axiom_shim_thread_init_for_jni()
{
    thread_init();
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
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    const char *caller_mod = "unknown";
    uintptr_t caller_off = 0;
    axiom::module_resolve_address(caller, &caller_mod, &caller_off);
    uint64_t fs0 = read_fs0();
    uint64_t fs28 = read_fs_canary();
    uintptr_t guard = __atomic_load_n(&g_stack_chk_guard, __ATOMIC_ACQUIRE);
    detail::logf("FATAL: __stack_chk_fail - guest stack canary mismatch");
    detail::logf("FATAL: __stack_chk_fail thread: tid=%ld self=0x%llx "
                 "fs0=0x%llx fs28=0x%llx guard=0x%llx errno=%d",
                 detail::current_tid(), (unsigned long long)(uintptr_t)pthread_self(),
                 (unsigned long long)fs0, (unsigned long long)fs28,
                 (unsigned long long)guard, *detail::guest_errno());
    detail::logf("FATAL: __stack_chk_fail caller: module=%s offset=0x%llx raw=0x%llx",
                 caller_mod, (unsigned long long)caller_off,
                 (unsigned long long)caller);
    detail::logf("FATAL: __stack_chk_fail -> abort() (SIGABRT follows)");
    abort();
    _exit(127);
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
