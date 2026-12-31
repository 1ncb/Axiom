// Axiom - Bionic pthread/sem shims (Phase 2).
//
// Bionic's pthread objects are opaque fixed-size structs with different
// sizes and initializers than the host's.  A guest object (mutex, cond,
// rwlock, semaphore) stores a pointer to a host object in a side table; the
// pointer is installed on first use with a compare-and-swap, so static
// initializers (which are zero, or Bionic bit patterns) work without any
// init call.  Attributes are heap objects pointed to from the guest struct.
#include "internal.h"

#include <pthread.h>
#include <semaphore.h>
#include <sched.h>
#include <stdlib.h>
#include <time.h>

namespace axiom {
namespace shim {

namespace {

pthread_mutex_t g_table_lock = PTHREAD_MUTEX_INITIALIZER;

template <typename Host, size_t N>
struct Pool {
    struct Slot {
        Host host;
        void *guest;
        bool used;
    };
    Slot slots[N];
};

Pool<pthread_mutex_t, 1024> g_mutexes;
Pool<pthread_cond_t, 512> g_conds;
// Run 19 exhausted the old 256-slot rwlock table during startup; guest
// libraries keep many long-lived rwlocks, so match the mutex pool capacity.
Pool<pthread_rwlock_t, 1024> g_rwlocks;
Pool<sem_t, 256> g_sems;

template <typename Host, size_t N>
bool is_slot_ptr(Pool<Host, N> &pool, uintptr_t raw)
{
    uintptr_t begin = (uintptr_t)&pool.slots[0];
    uintptr_t end = (uintptr_t)&pool.slots[N];
    return raw >= begin && raw < end && (raw - begin) % sizeof(typename Pool<Host, N>::Slot) == 0;
}

// Returns the host object for a guest object, creating it on first use.
// `init` receives the extra integer stored in the guest object at creation
// time (mutex type / cond clock).
template <typename Host, size_t N, typename Init>
Host *pool_get(Pool<Host, N> &pool, const char *name, void *guest, Init init)
{
    for (;;) {
        uintptr_t raw = __atomic_load_n((uintptr_t *)guest, __ATOMIC_ACQUIRE);
        if (is_slot_ptr(pool, raw))
            return &pool.slots[(raw - (uintptr_t)&pool.slots[0]) /
                               sizeof(typename Pool<Host, N>::Slot)].host;

        pthread_mutex_lock(&g_table_lock);
        typename Pool<Host, N>::Slot *slot = nullptr;
        size_t used = 0;
        for (size_t i = 0; i < N; ++i) {
            if (pool.slots[i].used) {
                ++used;
            } else if (!slot) {
                slot = &pool.slots[i];
            }
        }
        if (!slot) {
            pthread_mutex_unlock(&g_table_lock);
            detail::logf("pthread side table full pool=%s used=%zu capacity=%zu",
                         name, used, N);
            return nullptr;
        }
        slot->used = true;
        slot->guest = guest;
        init(slot->host);
        Host *host = &slot->host;
        uintptr_t want = (uintptr_t)slot;
        pthread_mutex_unlock(&g_table_lock);

        uintptr_t expected = raw;
        if (__atomic_compare_exchange_n((uintptr_t *)guest, &expected, want, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return host;

        // Another thread installed first: destroy ours and retry.
        pthread_mutex_lock(&g_table_lock);
        slot->used = false;
        slot->guest = nullptr;
        pthread_mutex_unlock(&g_table_lock);
    }
}

template <typename Host, size_t N, typename Destroy>
void pool_put(Pool<Host, N> &pool, void *guest, Destroy destroy)
{
    uintptr_t raw = __atomic_exchange_n((uintptr_t *)guest, 0, __ATOMIC_ACQ_REL);
    if (!is_slot_ptr(pool, raw)) return;
    typename Pool<Host, N>::Slot *slot =
        &pool.slots[(raw - (uintptr_t)&pool.slots[0]) / sizeof(*slot)];
    pthread_mutex_lock(&g_table_lock);
    destroy(slot->host);
    slot->used = false;
    slot->guest = nullptr;
    pthread_mutex_unlock(&g_table_lock);
}

int mutex_type_to_host(int guest_type)
{
    if (guest_type == AX_PTHREAD_MUTEX_RECURSIVE) return PTHREAD_MUTEX_RECURSIVE;
    if (guest_type == AX_PTHREAD_MUTEX_ERRORCHECK) return PTHREAD_MUTEX_ERRORCHECK;
    return PTHREAD_MUTEX_NORMAL;
}

// ---- mutex -------------------------------------------------------------
void init_mutex(pthread_mutex_t &m, int type)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, mutex_type_to_host(type));
    pthread_mutex_init(&m, &a);
    pthread_mutexattr_destroy(&a);
}

pthread_mutex_t *mutex_for(void *g)
{
    return pool_get(g_mutexes, "mutex", g, [](pthread_mutex_t &m) { init_mutex(m, 0); });
}

int axiom_mutex_init(void *g, const void *attr)
{
    int type = attr ? *(const int *)attr : 0;
    // Re-initialising a live mutex is undefined; bionic returns EBUSY for a
    // locked one. We keep it simple: destroy any existing host object.
    pool_put(g_mutexes, g, [](pthread_mutex_t &m) { pthread_mutex_destroy(&m); });
    pthread_mutex_t *h = pool_get(g_mutexes, "mutex", g,
                                 [type](pthread_mutex_t &m) { init_mutex(m, type); });
    return h ? 0 : ENOMEM;
}

int axiom_mutex_destroy(void *g)
{
    pool_put(g_mutexes, g, [](pthread_mutex_t &m) { pthread_mutex_destroy(&m); });
    return 0;
}

int axiom_mutex_lock(void *g)
{
    pthread_mutex_t *h = mutex_for(g);
    return h ? pthread_mutex_lock(h) : EINVAL;
}
int axiom_mutex_trylock(void *g)
{
    pthread_mutex_t *h = mutex_for(g);
    return h ? pthread_mutex_trylock(h) : EINVAL;
}
int axiom_mutex_timedlock(void *g, const struct timespec *ts)
{
    pthread_mutex_t *h = mutex_for(g);
    return h ? pthread_mutex_timedlock(h, ts) : EINVAL;
}
int axiom_mutex_unlock(void *g)
{
    pthread_mutex_t *h = mutex_for(g);
    return h ? pthread_mutex_unlock(h) : EINVAL;
}

// ---- cond --------------------------------------------------------------
void init_cond(pthread_cond_t &c, int clock_id)
{
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    int host_clock = detail::clock_to_host(clock_id);
    if (host_clock >= 0) pthread_condattr_setclock(&a, host_clock);
    pthread_cond_init(&c, &a);
    pthread_condattr_destroy(&a);
}

pthread_cond_t *cond_for(void *g)
{
    return pool_get(g_conds, "cond", g, [](pthread_cond_t &c) { init_cond(c, AX_CLOCK_REALTIME); });
}

int axiom_cond_init(void *g, const void *attr)
{
    int clock_id = attr ? *(const int *)attr : AX_CLOCK_REALTIME;
    pool_put(g_conds, g, [](pthread_cond_t &c) { pthread_cond_destroy(&c); });
    pthread_cond_t *h = pool_get(g_conds, "cond", g,
                                [clock_id](pthread_cond_t &c) { init_cond(c, clock_id); });
    return h ? 0 : ENOMEM;
}

int axiom_cond_destroy(void *g)
{
    pool_put(g_conds, g, [](pthread_cond_t &c) { pthread_cond_destroy(&c); });
    return 0;
}

int axiom_cond_wait(void *g, void *mg)
{
    pthread_cond_t *c = cond_for(g);
    pthread_mutex_t *m = mutex_for(mg);
    return (c && m) ? pthread_cond_wait(c, m) : EINVAL;
}
int axiom_cond_timedwait(void *g, void *mg, const struct timespec *ts)
{
    pthread_cond_t *c = cond_for(g);
    pthread_mutex_t *m = mutex_for(mg);
    return (c && m) ? pthread_cond_timedwait(c, m, ts) : EINVAL;
}
int axiom_cond_signal(void *g)
{
    pthread_cond_t *c = cond_for(g);
    return c ? pthread_cond_signal(c) : EINVAL;
}
int axiom_cond_broadcast(void *g)
{
    pthread_cond_t *c = cond_for(g);
    return c ? pthread_cond_broadcast(c) : EINVAL;
}

// ---- rwlock ------------------------------------------------------------
pthread_rwlock_t *rwlock_for(void *g)
{
    return pool_get(g_rwlocks, "rwlock", g, [](pthread_rwlock_t &l) { pthread_rwlock_init(&l, nullptr); });
}
int axiom_rwlock_init(void *g, const void *)
{
    pthread_rwlock_t *h = rwlock_for(g);
    return h ? 0 : ENOMEM;
}
int axiom_rwlock_destroy(void *g)
{
    pool_put(g_rwlocks, g, [](pthread_rwlock_t &l) { pthread_rwlock_destroy(&l); });
    return 0;
}
int axiom_rwlock_rdlock(void *g)
{
    pthread_rwlock_t *h = rwlock_for(g);
    return h ? pthread_rwlock_rdlock(h) : EINVAL;
}
int axiom_rwlock_wrlock(void *g)
{
    pthread_rwlock_t *h = rwlock_for(g);
    return h ? pthread_rwlock_wrlock(h) : EINVAL;
}
int axiom_rwlock_unlock(void *g)
{
    pthread_rwlock_t *h = rwlock_for(g);
    return h ? pthread_rwlock_unlock(h) : EINVAL;
}

// ---- sem ---------------------------------------------------------------
sem_t *sem_for(void *g)
{
    return pool_get(g_sems, "sem", g, [](sem_t &s) { sem_init(&s, 0, 0); });
}
int axiom_sem_init(void *g, int pshared, unsigned value)
{
    pool_put(g_sems, g, [](sem_t &s) { sem_destroy(&s); });
    sem_t *h = pool_get(g_sems, "sem", g, [pshared, value](sem_t &s) { sem_init(&s, pshared, value); });
    return h ? 0 : ENOMEM;
}
int axiom_sem_destroy(void *g)
{
    pool_put(g_sems, g, [](sem_t &s) { sem_destroy(&s); });
    return 0;
}
int axiom_sem_wait(void *g)
{
    sem_t *h = sem_for(g);
    return h ? sem_wait(h) : EINVAL;
}
int axiom_sem_post(void *g)
{
    sem_t *h = sem_for(g);
    return h ? sem_post(h) : EINVAL;
}

// ---- attributes --------------------------------------------------------
// Guest Bionic attributes are opaque 56-byte objects; the shim stores a
// pointer to this heap record in the first eight bytes. The default guest
// stack is 1 MiB (the same value Bionic's pthread_attr_init reports), which
// must also apply to pthread_create(..., attr=NULL): Orbis's native default
// is only 64 KiB, so leaving attr=NULL to the host produced 64 KiB worker
// threads (P4 run 13). guardsize_set distinguishes an unset guard size (leave
// the host's default guard page alone) from an explicit guest guardsize=0.
constexpr size_t kDefaultGuestStackSize = 1024 * 1024;

struct HostAttr {
    size_t stacksize;
    int detachstate;
    int policy;
    int sched_priority;
    size_t guardsize;
    bool guardsize_set;
};

static_assert(sizeof(HostAttr) <= AX_SIZEOF_PTHREAD_ATTR_T, "pthread_attr_t too small");

HostAttr *attr_for(void *g)
{
    if (!g) return nullptr;
    HostAttr *a = (HostAttr *)__atomic_load_n((HostAttr **)g, __ATOMIC_ACQUIRE);
    return a;
}

int axiom_attr_init(void *g)
{
    HostAttr *a = (HostAttr *)calloc(1, sizeof(*a));
    if (!a) return ENOMEM;
    a->stacksize = kDefaultGuestStackSize;
    a->detachstate = 0;  // PTHREAD_CREATE_JOINABLE
    a->policy = 0;
    a->guardsize = 0;
    a->guardsize_set = false;
    __atomic_store_n((HostAttr **)g, a, __ATOMIC_RELEASE);
    return 0;
}
int axiom_attr_destroy(void *g)
{
    HostAttr *a = (HostAttr *)__atomic_exchange_n((HostAttr **)g, nullptr, __ATOMIC_ACQ_REL);
    free(a);
    return 0;
}
int axiom_attr_setdetachstate(void *g, int state)
{
    HostAttr *a = attr_for(g);
    if (!a) return EINVAL;
    a->detachstate = (state == AX_PTHREAD_CREATE_DETACHED) ? 1 : 0;
    return 0;
}
int axiom_attr_getdetachstate(const void *g, int *state)
{
    HostAttr *a = attr_for((void *)g);
    if (!a) return EINVAL;
    *state = a->detachstate ? AX_PTHREAD_CREATE_DETACHED : AX_PTHREAD_CREATE_JOINABLE;
    return 0;
}
int axiom_attr_setstacksize(void *g, size_t size)
{
    HostAttr *a = attr_for(g);
    if (!a || size < AX_PTHREAD_STACK_MIN) return EINVAL;
    a->stacksize = size;
    return 0;
}
int axiom_attr_getstacksize(const void *g, size_t *size)
{
    HostAttr *a = attr_for((void *)g);
    if (!a) return EINVAL;
    *size = a->stacksize;
    return 0;
}
int axiom_attr_setguardsize(void *g, size_t size)
{
    HostAttr *a = attr_for(g);
    if (!a) return EINVAL;
    a->guardsize = size;
    a->guardsize_set = true;
    return 0;
}
int axiom_attr_getguardsize(const void *g, size_t *size)
{
    HostAttr *a = attr_for((void *)g);
    if (!a || !size) return EINVAL;
    *size = a->guardsize;
    return 0;
}
int axiom_attr_setschedparam(void *g, const struct sched_param *p)
{
    HostAttr *a = attr_for(g);
    if (!a || !p) return EINVAL;
    a->sched_priority = p->sched_priority;
    return 0;
}
int axiom_attr_getschedparam(const void *g, struct sched_param *p)
{
    HostAttr *a = attr_for((void *)g);
    if (!a || !p) return EINVAL;
    memset(p, 0, sizeof(*p));
    p->sched_priority = a->sched_priority;
    return 0;
}
int axiom_attr_getstack(const void *g, void **addr, size_t *size)
{
    HostAttr *a = attr_for((void *)g);
    if (!a) return EINVAL;
    if (addr) *addr = nullptr;  // filled by pthread_getattr_np when known
    if (size) *size = a->stacksize;
    return 0;
}

// ---- thread creation ---------------------------------------------------
struct ThreadStart {
    void *(*fn)(void *);
    void *arg;
};

void *thread_trampoline(void *p)
{
    ThreadStart *t = (ThreadStart *)p;
    thread_init();
    void *r = t->fn(t->arg);
    thread_fini();
    free(t);
    return r;
}

int axiom_pthread_create(uintptr_t *thread, const void *attr, void *(*fn)(void *),
                         void *arg)
{
    ThreadStart *t = (ThreadStart *)malloc(sizeof(*t));
    if (!t) return ENOMEM;
    t->fn = fn;
    t->arg = arg;

    pthread_attr_t ha;
    if (pthread_attr_init(&ha) != 0) {
        free(t);
        return ENOMEM;
    }
    // attr == NULL means the guest's default attributes (1 MiB stack), not
    // the host's native default. attr_for(NULL) would fault.
    HostAttr *a = attr ? attr_for((void *)attr) : nullptr;
    size_t stacksize = (a && a->stacksize) ? a->stacksize : kDefaultGuestStackSize;
    int attr_rc = pthread_attr_setstacksize(&ha, stacksize);
    if (attr_rc == 0 && a && a->guardsize_set)
        attr_rc = pthread_attr_setguardsize(&ha, a->guardsize);
    if (attr_rc == 0 && a) {
        pthread_attr_setdetachstate(&ha,
                                   a->detachstate ? PTHREAD_CREATE_DETACHED
                                                  : PTHREAD_CREATE_JOINABLE);
        if (a->policy || a->sched_priority) {
            struct sched_param sp;
            memset(&sp, 0, sizeof(sp));
            sp.sched_priority = a->sched_priority;
            pthread_attr_setschedparam(&ha, &sp);
        }
    }
    if (attr_rc != 0) {
        pthread_attr_destroy(&ha);
        free(t);
        return attr_rc;
    }
    pthread_t h;
    int rc = pthread_create(&h, &ha, thread_trampoline, t);
    pthread_attr_destroy(&ha);
    if (rc != 0) {
        free(t);
        return rc;
    }
    if (thread) *thread = (uintptr_t)h;
    return 0;
}

uintptr_t axiom_pthread_self() { return (uintptr_t)pthread_self(); }
int axiom_pthread_equal(uintptr_t a, uintptr_t b) { return a == b; }
int axiom_pthread_join(uintptr_t t, void **ret)
{
    return pthread_join((pthread_t)t, ret);
}
int axiom_pthread_detach(uintptr_t t) { return pthread_detach((pthread_t)t); }

int axiom_pthread_setname_np(uintptr_t t, const char *name)
{
#if defined(AXIOM_ORBIS)
    (void)t;
    (void)name;
    return ENOSYS;  // not declared by the OpenOrbis musl headers
#else
    return pthread_setname_np((pthread_t)t, name);
#endif
}

int axiom_pthread_getattr_np(uintptr_t t, void *gattr)
{
    if (!gattr) return EINVAL;
    if (axiom_attr_init(gattr) != 0) return ENOMEM;
    HostAttr *a = attr_for(gattr);
    // libkernel's pthread_attr_get_np is present on Orbis (measured working
    // by orbis-compat); OpenOrbis's macro maps pthread_getattr_np to it and
    // requires an initialised attr. Host pthread_getattr_np initialises it.
    pthread_attr_t ha;
    memset(&ha, 0, sizeof(ha));
#if defined(AXIOM_ORBIS)
    if (pthread_attr_init(&ha) != 0) return 0;
#endif
    if (pthread_getattr_np((pthread_t)t, &ha) != 0) {
#if defined(AXIOM_ORBIS)
        pthread_attr_destroy(&ha);
#endif
        return 0;  // keep defaults
    }
    size_t stacksize = 0;
    void *stackaddr = nullptr;
    if (pthread_attr_getstack(&ha, &stackaddr, &stacksize) != 0 || !stacksize) {
        stacksize = 0;
        pthread_attr_getstacksize(&ha, &stacksize);
    }
    if (a && stacksize) a->stacksize = stacksize;
    int detach = 0;
    pthread_attr_getdetachstate(&ha, &detach);
    if (a) a->detachstate = (detach == PTHREAD_CREATE_DETACHED) ? 1 : 0;
    size_t guardsize = 0;
    if (a && pthread_attr_getguardsize(&ha, &guardsize) == 0) {
        a->guardsize = guardsize;
        a->guardsize_set = true;
    }
    pthread_attr_destroy(&ha);
    return 0;
}

int axiom_pthread_getschedparam(uintptr_t t, int *policy, struct sched_param *p)
{
    return pthread_getschedparam((pthread_t)t, policy, p);
}
int axiom_pthread_setschedparam(uintptr_t t, int policy, const struct sched_param *p)
{
    return pthread_setschedparam((pthread_t)t, policy, p);
}

int axiom_pthread_sigmask(int how, const uint64_t *set, uint64_t *oldset)
{
    sigset_t hset, hold;
    if (set) {
        uint64_t mask = detail::sigset_to_host_mask(*set);
        memset(&hset, 0, sizeof(hset));
        for (int s = 1; s <= 64; ++s)
            if (mask & (1ull << (s - 1))) sigaddset(&hset, s);
    }
    int rc = pthread_sigmask(how, set ? &hset : nullptr, oldset ? &hold : nullptr);
    if (rc == 0 && oldset) *oldset = detail::sigset_from_host_mask(&hold);
    return rc;
}

// ---- misc attributes ---------------------------------------------------
int axiom_mutexattr_init(void *a)
{
    *(int *)a = 0;
    return 0;
}
int axiom_mutexattr_settype(void *a, int type)
{
    *(int *)a = type;
    return 0;
}
int axiom_mutexattr_destroy(void *) { return 0; }

int axiom_condattr_init(void *a)
{
    *(int *)a = AX_CLOCK_REALTIME;
    return 0;
}
int axiom_condattr_setclock(void *a, int clock_id)
{
    *(int *)a = clock_id;
    return 0;
}
int axiom_condattr_destroy(void *) { return 0; }

int axiom_rwlockattr_init(void *a)
{
    *(int *)a = 0;
    return 0;
}
int axiom_rwlockattr_destroy(void *) { return 0; }

// ---- thread-specific keys (guest-facing, Axiom's own table) -------------
//
// Bionic's pthread_key_t is a 32-bit int and musl's is an unsigned - the same
// four bytes on x86_64, so one signature serves both headers.
//
// These symbols are NOT bound to the host any more. The Orbis libkernel's
// pthread-specific storage does not interoperate with guest code: ProsperoBlox
// (which runs this same libroblox.so on the PS5) measured its
// pthread_setspecific reading 0x70 in every thread the guest made and replaced
// the keys with its own table (src/x86_imports.c, x_pthread_key_create).
// jemalloc's one-time bootstrap inside libroblox.so stores its TSD in
// pthread-specific storage and uses it to recognize the bootstrapping thread;
// when pthread_getspecific does not return that record, a nested allocation
// made while malloc_init_hard is in progress cannot be served from the
// bootstrap path and spins for ever on the init guard (P4 run 5: the main
// thread sat in the loser-wait loop at libroblox.so+0x2c826b3 with the guard
// word libroblox.so+0x7467700 stuck at 1). Axiom's own table removes the
// Orbis pthread layer from that path.
//
// The per-thread value array is deliberately NOT thread_local: a .tbss
// section changes the ELF layout in ways OpenOrbis create-fself does not
// cover (the P4 run-4 .bss under-mapping crash). One host pthread key holds
// the array instead - host code may keep using host keys; only the
// guest-facing symbols are served from this table.
constexpr unsigned kMaxKeys = 256;

struct KeyTable {
    pthread_mutex_t lock;
    void (*dtors[kMaxKeys])(void *);
    unsigned char used[kMaxKeys];
};

KeyTable g_keys = {PTHREAD_MUTEX_INITIALIZER, {}, {}};

pthread_key_t g_key_vals_key;
pthread_once_t g_key_vals_once = PTHREAD_ONCE_INIT;
bool g_key_vals_ok = false;

struct KeyVals {
    void *v[kMaxKeys];
};

void key_vals_run_dtors(KeyVals *vals)
{
    if (!vals) return;
    // POSIX: a destructor may set its key again, for up to 4 rounds. The
    // array stays attached to the thread while the rounds run, so a
    // destructor's setspecific lands back in the same array the loop scans.
    for (int round = 0; round < 4; ++round) {
        bool any = false;
        pthread_mutex_lock(&g_keys.lock);
        for (unsigned k = 0; k < kMaxKeys; ++k) {
            if (!g_keys.used[k] || !g_keys.dtors[k]) continue;
            void *v = vals->v[k];
            if (!v) continue;
            vals->v[k] = nullptr;
            void (*d)(void *) = g_keys.dtors[k];
            pthread_mutex_unlock(&g_keys.lock);
            d(v);  // outside the lock: a destructor may create keys
            any = true;
            pthread_mutex_lock(&g_keys.lock);
        }
        pthread_mutex_unlock(&g_keys.lock);
        if (!any) break;
    }
}

void key_vals_destroy(void *p)
{
    KeyVals *vals = (KeyVals *)p;
    if (!vals) return;
    key_vals_run_dtors(vals);
    free(vals);
}

void key_vals_init(void)
{
    g_key_vals_ok = pthread_key_create(&g_key_vals_key, key_vals_destroy) == 0;
}

KeyVals *key_vals_get()
{
    pthread_once(&g_key_vals_once, key_vals_init);
    if (!g_key_vals_ok) return nullptr;
    KeyVals *vals = (KeyVals *)pthread_getspecific(g_key_vals_key);
    if (!vals) {
        vals = (KeyVals *)calloc(1, sizeof(*vals));
        if (!vals) return nullptr;
        pthread_setspecific(g_key_vals_key, vals);
    }
    return vals;
}

int axiom_key_create(unsigned *key, void (*dtor)(void *))
{
    pthread_mutex_lock(&g_keys.lock);
    unsigned slot = kMaxKeys;
    for (unsigned k = 0; k < kMaxKeys; ++k) {
        if (!g_keys.used[k]) {
            slot = k;
            break;
        }
    }
    if (slot == kMaxKeys) {
        pthread_mutex_unlock(&g_keys.lock);
        detail::logf("pthread_key_create: all %u keys in use", kMaxKeys);
        return EAGAIN;
    }
    g_keys.used[slot] = 1;
    g_keys.dtors[slot] = dtor;
    pthread_mutex_unlock(&g_keys.lock);
    if (key) *key = slot;
    return 0;
}

int axiom_key_delete(unsigned key)
{
    if (key >= kMaxKeys) return EINVAL;
    pthread_mutex_lock(&g_keys.lock);
    if (!g_keys.used[key]) {
        pthread_mutex_unlock(&g_keys.lock);
        return EINVAL;
    }
    g_keys.used[key] = 0;
    g_keys.dtors[key] = nullptr;
    pthread_mutex_unlock(&g_keys.lock);
    return 0;
}

void *axiom_getspecific(unsigned key)
{
    if (key >= kMaxKeys) return nullptr;
    KeyVals *vals = key_vals_get();
    return vals ? vals->v[key] : nullptr;
}

int axiom_setspecific(unsigned key, const void *value)
{
    if (key >= kMaxKeys) return EINVAL;
    KeyVals *vals = key_vals_get();
    if (!vals) return ENOMEM;
    vals->v[key] = (void *)value;
    return 0;
}

void key_vals_thread_fini()
{
    pthread_once(&g_key_vals_once, key_vals_init);
    if (!g_key_vals_ok) return;
    KeyVals *vals = (KeyVals *)pthread_getspecific(g_key_vals_key);
    if (!vals) return;
    // Detach only after the rounds: a destructor's setspecific must reach the
    // same array the loop is scanning.
    key_vals_run_dtors(vals);
    pthread_setspecific(g_key_vals_key, nullptr);
    free(vals);
}

// jemalloc's bootstrap calls pthread_atfork during malloc_init_hard. On
// Bionic it feeds fork(), which Axiom refuses on Orbis anyway; handing guest
// function pointers to the host pthread layer buys nothing, and the
// unresolved-import trap would log from inside the allocator bootstrap.
// Answer with a plain success, as ProsperoBlox does (src/linux_abi.c:
// L("pthread_atfork", l_zero)).
int axiom_atfork(void (*prepare)(void), void (*parent)(void), void (*child)(void))
{
    (void)prepare;
    (void)parent;
    (void)child;
    return 0;
}

[[noreturn]] static void axiom_pthread_exit(void *retval)
{
    detail::logf("pthread_exit(%p): guest thread is ending (tid=%ld)", retval,
                 detail::current_tid());
    ::pthread_exit(retval);
}

const Symbol kPthreadSymbols[] = {
    AXIOM_SHIM("pthread_create", axiom_pthread_create),
    AXIOM_SHIM("pthread_self", axiom_pthread_self),
    AXIOM_SHIM("pthread_equal", axiom_pthread_equal),
    AXIOM_SHIM("pthread_join", axiom_pthread_join),
    AXIOM_SHIM("pthread_detach", axiom_pthread_detach),
    AXIOM_SHIM("pthread_exit", axiom_pthread_exit),
    AXIOM_SHIM("pthread_setname_np", axiom_pthread_setname_np),
    AXIOM_SHIM("pthread_getattr_np", axiom_pthread_getattr_np),
    AXIOM_SHIM("pthread_getschedparam", axiom_pthread_getschedparam),
    AXIOM_SHIM("pthread_setschedparam", axiom_pthread_setschedparam),
    AXIOM_SHIM("pthread_sigmask", axiom_pthread_sigmask),

    AXIOM_SHIM("pthread_attr_init", axiom_attr_init),
    AXIOM_SHIM("pthread_attr_destroy", axiom_attr_destroy),
    AXIOM_SHIM("pthread_attr_setdetachstate", axiom_attr_setdetachstate),
    AXIOM_SHIM("pthread_attr_getdetachstate", axiom_attr_getdetachstate),
    AXIOM_SHIM("pthread_attr_setstacksize", axiom_attr_setstacksize),
    AXIOM_SHIM("pthread_attr_getstacksize", axiom_attr_getstacksize),
    AXIOM_SHIM("pthread_attr_setguardsize", axiom_attr_setguardsize),
    AXIOM_SHIM("pthread_attr_getguardsize", axiom_attr_getguardsize),
    AXIOM_SHIM("pthread_attr_setschedparam", axiom_attr_setschedparam),
    AXIOM_SHIM("pthread_attr_getschedparam", axiom_attr_getschedparam),
    AXIOM_SHIM("pthread_attr_getstack", axiom_attr_getstack),

    AXIOM_SHIM("pthread_mutex_init", axiom_mutex_init),
    AXIOM_SHIM("pthread_mutex_destroy", axiom_mutex_destroy),
    AXIOM_SHIM("pthread_mutex_lock", axiom_mutex_lock),
    AXIOM_SHIM("pthread_mutex_trylock", axiom_mutex_trylock),
    AXIOM_SHIM("pthread_mutex_timedlock", axiom_mutex_timedlock),
    AXIOM_SHIM("pthread_mutex_unlock", axiom_mutex_unlock),

    AXIOM_SHIM("pthread_cond_init", axiom_cond_init),
    AXIOM_SHIM("pthread_cond_destroy", axiom_cond_destroy),
    AXIOM_SHIM("pthread_cond_wait", axiom_cond_wait),
    AXIOM_SHIM("pthread_cond_timedwait", axiom_cond_timedwait),
    AXIOM_SHIM("pthread_cond_signal", axiom_cond_signal),
    AXIOM_SHIM("pthread_cond_broadcast", axiom_cond_broadcast),

    AXIOM_SHIM("pthread_rwlock_init", axiom_rwlock_init),
    AXIOM_SHIM("pthread_rwlock_destroy", axiom_rwlock_destroy),
    AXIOM_SHIM("pthread_rwlock_rdlock", axiom_rwlock_rdlock),
    AXIOM_SHIM("pthread_rwlock_wrlock", axiom_rwlock_wrlock),
    AXIOM_SHIM("pthread_rwlock_unlock", axiom_rwlock_unlock),

    AXIOM_SHIM("pthread_mutexattr_init", axiom_mutexattr_init),
    AXIOM_SHIM("pthread_mutexattr_settype", axiom_mutexattr_settype),
    AXIOM_SHIM("pthread_mutexattr_destroy", axiom_mutexattr_destroy),
    AXIOM_SHIM("pthread_condattr_init", axiom_condattr_init),
    AXIOM_SHIM("pthread_condattr_setclock", axiom_condattr_setclock),
    AXIOM_SHIM("pthread_condattr_destroy", axiom_condattr_destroy),
    AXIOM_SHIM("pthread_rwlockattr_init", axiom_rwlockattr_init),
    AXIOM_SHIM("pthread_rwlockattr_destroy", axiom_rwlockattr_destroy),

    AXIOM_SHIM("sem_init", axiom_sem_init),
    AXIOM_SHIM("sem_destroy", axiom_sem_destroy),
    AXIOM_SHIM("sem_wait", axiom_sem_wait),
    AXIOM_SHIM("sem_post", axiom_sem_post),

    // pthread_once is a plain CAS/store protocol on the guest's control word,
    // which the host implementation matches; the keys below are Axiom's own
    // table (see the block above for why the host's are not usable here).
    AXIOM_SHIM("pthread_once", pthread_once),
    AXIOM_SHIM("pthread_key_create", axiom_key_create),
    AXIOM_SHIM("pthread_key_delete", axiom_key_delete),
    AXIOM_SHIM("pthread_getspecific", axiom_getspecific),
    AXIOM_SHIM("pthread_setspecific", axiom_setspecific),
    AXIOM_SHIM("pthread_atfork", axiom_atfork),

    // Bionic's internal aliases used by older libc++/NDK objects
    AXIOM_SHIM("__pthread_mutex_lock", axiom_mutex_lock),
    AXIOM_SHIM("__pthread_mutex_unlock", axiom_mutex_unlock),
    AXIOM_SHIM("__pthread_mutex_trylock", axiom_mutex_trylock),
    AXIOM_SHIM("__pthread_mutex_timedlock", axiom_mutex_timedlock),
    AXIOM_SHIM("__pthread_mutex_init", axiom_mutex_init),
    AXIOM_SHIM("__pthread_mutex_destroy", axiom_mutex_destroy),
    AXIOM_SHIM("__pthread_cond_wait", axiom_cond_wait),
    AXIOM_SHIM("__pthread_cond_timedwait", axiom_cond_timedwait),
    AXIOM_SHIM("__pthread_cond_signal", axiom_cond_signal),
    AXIOM_SHIM("__pthread_cond_broadcast", axiom_cond_broadcast),
    AXIOM_SHIM("__pthread_cond_init", axiom_cond_init),
    AXIOM_SHIM("__pthread_cond_destroy", axiom_cond_destroy),
};

}  // namespace

void pthread_keys_thread_fini() { key_vals_thread_fini(); }

const Symbol *pthread_symbols() { return kPthreadSymbols; }
size_t pthread_symbol_count()
{
    return sizeof(kPthreadSymbols) / sizeof(kPthreadSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
