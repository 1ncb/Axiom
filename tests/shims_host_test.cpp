// Axiom - host-side test for the Phase 2 shim layer.
//
// Builds and runs on the development host (Termux/Ubuntu), not on the console.
// Everything is exercised through the public registry, exactly as the guest
// will see it: no internal function is called by name.  It checks that the
// registry is well formed, that the batch-1 symbols resolve, and that the
// translation helpers work against the host's Bionic or musl headers.
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "bionic_abi.h"
#include "internal.h"
#include "shim.h"

using namespace axiom;

static int g_failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

template <typename T>
static T sym(const char *name)
{
    const shim::Symbol *s = shim::find_symbol(name);
    if (!s) {
        printf("FAIL missing shim symbol %s\n", name);
        ++g_failures;
        return nullptr;
    }
    return (T)(uintptr_t)s->addr;
}

static void test_duplicates()
{
    size_t n = shim::symbol_count();
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = i + 1; j < n; ++j) {
            if (strcmp(shim::symbol_at(i)->name, shim::symbol_at(j)->name) == 0) {
                printf("FAIL duplicate shim symbol: %s\n", shim::symbol_at(i)->name);
                ++g_failures;
            }
        }
    }
    printf("registry: %zu symbols\n", n);
}

static void test_coverage()
{
    FILE *f = fopen("p1_unresolved.txt", "r");
    if (!f) {
        printf("SKIP coverage: p1_unresolved.txt not found (run from tests/)\n");
        return;
    }
    char line[256];
    size_t total = 0, provided = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        // Weak imports for sections that do not exist in this build must stay
        // unresolved (the loader binds them to 0).
        if (strncmp(line, "__start_ls_rbx_dyninit", 22) == 0 ||
            strncmp(line, "__stop_ls_rbx_dyninit", 21) == 0) {
            CHECK(shim::find_symbol(line) == nullptr);
            continue;
        }
        ++total;
        if (shim::find_symbol(line)) {
            ++provided;
        } else {
            printf("  missing: %s\n", line);
        }
    }
    fclose(f);
    printf("coverage: %zu/%zu P1 imports have a shim\n", provided, total);
    // Batches 1-2 cover libc/libm/pthread/dl/fortify/time/locale and the
    // socket ABI. The Android media/GL surface is exercised by its stubs.
    CHECK(total == 0 || provided == total);
}

// These were already provided by the old P1 probe table; they must stay
// resolved now that the probe uses the shared registry.
static void test_previously_resolved()
{
    FILE *f = fopen("p1_resolved.txt", "r");
    if (!f) {
        printf("SKIP previously-resolved list\n");
        return;
    }
    char line[256];
    size_t total = 0, provided = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        ++total;
        if (shim::find_symbol(line)) {
            ++provided;
        } else {
            printf("FAIL regressed: %s\n", line);
            ++g_failures;
        }
    }
    fclose(f);
    printf("previously resolved: %zu/%zu still provided\n", provided, total);
}

static void test_errno()
{
    CHECK(shim::detail::errno_to_guest(EAGAIN) == AX_EAGAIN);
    CHECK(shim::detail::errno_to_host(AX_EAGAIN) == EAGAIN);
    CHECK(shim::detail::errno_to_guest(ENOENT) == AX_ENOENT);
    CHECK(shim::detail::errno_to_guest(EINVAL) == AX_EINVAL);
}

static void test_stat()
{
    const char *path = "shim_test_tmp";
    FILE *f = fopen(path, "wb");
    CHECK(f != nullptr);
    if (!f) return;
    fwrite("hello", 1, 5, f);
    fclose(f);

    auto stat_fn = sym<int (*)(const char *, void *)>("stat");
    bionic::Stat st;
    memset(&st, 0, sizeof(st));
    CHECK(stat_fn && stat_fn(path, &st) == 0);
    CHECK(st.st_size == 5);
    CHECK((st.st_mode & AX_S_IFMT) == AX_S_IFREG);
    unlink(path);
}

static void test_file_mapping()
{
    CHECK(shim::detail::file_to_host((FILE *)shim::detail::g_sF) == stdin);
    CHECK(shim::detail::file_to_host(
              (FILE *)(shim::detail::g_sF + bionic::kFileSize)) == stdout);
    CHECK(shim::detail::file_to_host(
              (FILE *)(shim::detail::g_sF + 2 * bionic::kFileSize)) == stderr);
}

static void test_pthread()
{
    auto lock = sym<int (*)(void *)>("pthread_mutex_lock");
    auto trylock = sym<int (*)(void *)>("pthread_mutex_trylock");
    auto unlock = sym<int (*)(void *)>("pthread_mutex_unlock");
    auto destroy = sym<int (*)(void *)>("pthread_mutex_destroy");
    pthread_mutex_t g = {};
    CHECK(lock(&g) == 0);
    CHECK(trylock(&g) != 0);
    CHECK(unlock(&g) == 0);
    destroy(&g);

    auto sem_init_fn = sym<int (*)(void *, int, unsigned)>("sem_init");
    auto sem_wait_fn = sym<int (*)(void *)>("sem_wait");
    auto sem_post_fn = sym<int (*)(void *)>("sem_post");
    auto sem_destroy_fn = sym<int (*)(void *)>("sem_destroy");
    sem_t s = {};
    CHECK(sem_init_fn(&s, 0, 1) == 0);
    CHECK(sem_wait_fn(&s) == 0);
    CHECK(sem_post_fn(&s) == 0);
    sem_destroy_fn(&s);
}

struct CondArg {
    int (*signal)(void *);
    int (*lock)(void *);
    int (*unlock)(void *);
    void *c;
    void *m;
    int *flag;
};

static void *cond_thread(void *p)
{
    CondArg *a = (CondArg *)p;
    a->lock(a->m);
    *a->flag = 1;
    a->signal(a->c);
    a->unlock(a->m);
    return nullptr;
}

static void test_cond()
{
    auto wait = sym<int (*)(void *, void *)>("pthread_cond_wait");
    auto signal = sym<int (*)(void *)>("pthread_cond_signal");
    auto cinit = sym<int (*)(void *, const void *)>("pthread_cond_init");
    auto cdestroy = sym<int (*)(void *)>("pthread_cond_destroy");
    auto lock = sym<int (*)(void *)>("pthread_mutex_lock");
    auto unlock = sym<int (*)(void *)>("pthread_mutex_unlock");
    auto mdestroy = sym<int (*)(void *)>("pthread_mutex_destroy");

    pthread_cond_t c = {};
    pthread_mutex_t m = {};
    cinit(&c, nullptr);
    int flag = 0;
    CondArg a = {signal, lock, unlock, &c, &m, &flag};
    pthread_t t;
    CHECK(pthread_create(&t, nullptr, cond_thread, &a) == 0);
    lock(&m);
    while (!flag) wait(&c, &m);
    unlock(&m);
    pthread_join(t, nullptr);
    cdestroy(&c);
    mdestroy(&m);
}

static void test_eventfd_epoll()
{
    auto eventfd_fn = sym<int (*)(unsigned, int)>("eventfd");
    auto read_fn = sym<ssize_t (*)(int, void *, size_t)>("read");
    auto write_fn = sym<ssize_t (*)(int, const void *, size_t)>("write");
    auto close_fn = sym<int (*)(int)>("close");
    auto ep_create = sym<int (*)(int)>("epoll_create1");
    auto ep_ctl = sym<int (*)(int, int, int, bionic::EpollEvent *)>("epoll_ctl");
    auto ep_wait = sym<int (*)(int, bionic::EpollEvent *, int, int)>("epoll_wait");

    int efd = eventfd_fn(0, AX_EFD_NONBLOCK);
    CHECK(efd >= 0);
    if (efd < 0) return;
    uint64_t v = 7;
    CHECK(write_fn(efd, &v, sizeof(v)) == (ssize_t)sizeof(v));

    int ep = ep_create(0);
    CHECK(ep >= 0);
    bionic::EpollEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = AX_EPOLLIN;
    ev.data = 0x1234;
    CHECK(ep_ctl(ep, AX_EPOLL_CTL_ADD, efd, &ev) == 0);
    bionic::EpollEvent out[4];
    int n = ep_wait(ep, out, 4, 10);
    CHECK(n == 1);
    if (n == 1) {
        CHECK(out[0].data == 0x1234);
        CHECK(out[0].events & AX_EPOLLIN);
    }
    uint64_t got = 0;
    CHECK(read_fn(efd, &got, sizeof(got)) == (ssize_t)sizeof(got));
    CHECK(got == 7);
    close_fn(efd);
    close_fn(ep);
}

// Orbis is FreeBSD-derived: MAP_ANON requires fd == -1 and offset == 0,
// returning EINVAL otherwise (FreeBSD 9 sys/vm/vm_mmap.c).  Bionic/Linux
// ignores both for anonymous mappings, and the guest allocator in
// libroblox.so calls mmap(NULL, len, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS,
// 0, 0).  Wrap the host mmap here with the Orbis contract so the shim is
// tested against the kernel it actually runs on.
static int g_anon_mmap_rejections;
extern "C" void *__real_mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off);
extern "C" void *__wrap_mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    if ((flags & MAP_ANONYMOUS) && (fd != -1 || off != 0)) {
        ++g_anon_mmap_rejections;
        errno = EINVAL;
        return MAP_FAILED;
    }
    return __real_mmap(addr, len, prot, flags, fd, off);
}

static void test_mmap_anon_guest_contract()
{
    auto mmap_fn = sym<void *(*)(void *, size_t, int, int, int, off_t)>("mmap");
    auto mprotect_fn = sym<int (*)(void *, size_t, int)>("mprotect");
    auto munmap_fn = sym<int (*)(void *, size_t)>("munmap");
    CHECK(mmap_fn && mprotect_fn && munmap_fn);
    if (!mmap_fn || !mprotect_fn || !munmap_fn) return;

    // The exact shape used by the guest allocator's one-time init
    // (libroblox.so+0x2c8c7e0): unaligned request length, PROT_NONE,
    // MAP_PRIVATE|MAP_ANONYMOUS, fd=0, offset=0, then mprotect RW + munmap.
    const size_t raw_len = 0x7b17ff;
    g_anon_mmap_rejections = 0;
    void *p = mmap_fn(nullptr, raw_len, 0,
                      AX_MAP_PRIVATE | AX_MAP_ANONYMOUS, 0, 0);
    CHECK(p != MAP_FAILED);
    CHECK(g_anon_mmap_rejections == 0);
    if (p == MAP_FAILED) return;

    const size_t map_len = (raw_len + 0x3fff) & ~(size_t)0x3fff;
    CHECK(mprotect_fn(p, map_len, 3 /* PROT_READ|PROT_WRITE */) == 0);
    ((volatile char *)p)[0] = 1;
    ((volatile char *)p)[map_len - 1] = 1;
    CHECK(munmap_fn(p, map_len) == 0);
}

static void test_dl()
{
    auto dlopen_fn = sym<void *(*)(const char *, int)>("dlopen");
    auto dlsym_fn = sym<void *(*)(void *, const char *)>("dlsym");
    auto dlerror_fn = sym<char *(*)()>("dlerror");
    auto dlclose_fn = sym<int (*)(void *)>("dlclose");
    void *h = dlopen_fn("libc.so", 0);
    CHECK(h != nullptr);
    CHECK(dlsym_fn(h, "malloc") != nullptr);
    CHECK(dlsym_fn(h, "definitely_not_a_symbol") == nullptr);
    CHECK(dlerror_fn() != nullptr);
    CHECK(dlclose_fn(h) == 0);
}

// The guest-facing pthread keys are Axiom's own table (the Orbis pthread
// layer cannot serve guest code, and jemalloc's bootstrap stores its TSD in
// pthread-specific storage). A key's destructor must run at thread finish,
// with the POSIX up-to-4 rounds when a destructor sets its key again, and a
// deleted key must stop running its destructor.
static int g_key_dtor_calls;
static void *g_key_dtor_last;
static unsigned g_key_rearm;

static void key_dtor_simple(void *p)
{
    ++g_key_dtor_calls;
    g_key_dtor_last = p;
}

static void key_dtor_set_again(void *p)
{
    ++g_key_dtor_calls;
    g_key_dtor_last = p;
    // Round 1 sets the key again: POSIX gives the destructor another round.
    const shim::Symbol *set = shim::find_symbol("pthread_setspecific");
    if (g_key_dtor_calls == 1 && set) {
        ((int (*)(unsigned, const void *))(uintptr_t)set->addr)(g_key_rearm,
                                                                (void *)0x43);
    }
}

struct KeyThreadArg {
    unsigned key;
    void *value;
    int (*set_fn)(unsigned, const void *);
};

static void *key_thread(void *p)
{
    KeyThreadArg *a = (KeyThreadArg *)p;
    CHECK(a->set_fn(a->key, a->value) == 0);
    // The guest trampoline ends every thread with thread_fini(); it runs the
    // pthread-key destructors.
    shim::pthread_keys_thread_fini();
    return nullptr;
}

static void test_pthread_keys()
{
    auto create = sym<int (*)(unsigned *, void (*)(void *))>("pthread_key_create");
    auto del = sym<int (*)(unsigned)>("pthread_key_delete");
    auto get = sym<void *(*)(unsigned)>("pthread_getspecific");
    auto set = sym<int (*)(unsigned, const void *)>("pthread_setspecific");
    CHECK(create && del && get && set);
    if (!create || !del || !get || !set) return;
    void (*fini_fn)() = shim::pthread_keys_thread_fini;

    unsigned k1 = 0xffffffff, k2 = 0xffffffff;
    CHECK(create(&k1, key_dtor_simple) == 0);
    CHECK(create(&k2, nullptr) == 0);
    CHECK(k1 != k2);
    CHECK(k1 < 256 && k2 < 256);
    CHECK(get(k1) == nullptr);
    CHECK(set(k1, (void *)0x42) == 0);
    CHECK(get(k1) == (void *)0x42);
    CHECK(set(k2, (void *)0x77) == 0);
    CHECK(get(k1) == (void *)0x42);  // keys are independent
    CHECK(get(k2) == (void *)0x77);
    CHECK(set(0xffffffff, nullptr) == EINVAL);  // past the table: rejected
    CHECK(get(0xffffffff) == nullptr);
    CHECK(del(k2) == 0);
    CHECK(del(k2) == EINVAL);  // deleting twice fails, as POSIX says

    // This thread must not run k1's destructor in the phases below; only the
    // dedicated threads do.
    CHECK(set(k1, nullptr) == 0);

    // Destructor at thread finish: the value set in a guest thread is
    // released and the destructor saw it.
    g_key_dtor_calls = 0;
    g_key_dtor_last = nullptr;
    KeyThreadArg a = {k1, (void *)0x42, set};
    pthread_t t;
    CHECK(pthread_create(&t, nullptr, key_thread, &a) == 0);
    pthread_join(t, nullptr);
    CHECK(g_key_dtor_calls == 1);
    CHECK(g_key_dtor_last == (void *)0x42);
    CHECK(get(k1) == nullptr);

    // POSIX destructor rounds: a destructor that sets its key again gets
    // another round, at most 4, then the value is dropped.
    unsigned k3 = 0xffffffff;
    CHECK(create(&k3, key_dtor_set_again) == 0);
    g_key_rearm = k3;
    g_key_dtor_calls = 0;
    g_key_dtor_last = nullptr;
    CHECK(set(k3, (void *)0x42) == 0);
    fini_fn();
    CHECK(g_key_dtor_calls == 2);
    CHECK(g_key_dtor_last == (void *)0x43);
    CHECK(get(k3) == nullptr);
    CHECK(del(k3) == 0);

    CHECK(del(k1) == 0);
}

int main()
{
    test_duplicates();
    test_errno();
    test_previously_resolved();
    test_stat();
    test_file_mapping();
    test_pthread();
    test_cond();
    test_pthread_keys();
    test_eventfd_epoll();
    test_mmap_anon_guest_contract();
    test_dl();
    test_coverage();
    if (g_failures) {
        printf("RESULT: FAIL (%d checks)\n", g_failures);
        return 1;
    }
    printf("RESULT: PASS\n");
    return 0;
}
