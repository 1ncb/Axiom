// Axiom - Linux futex syscall (x86_64 SYS_futex = 202) shim.
//
// libroblox uses FUTEX_WAIT_PRIVATE / FUTEX_WAKE_PRIVATE and the bitset forms
// (including FUTEX_WAIT_BITSET_PRIVATE | FUTEX_CLOCK_REALTIME).  The guest's
// futex words are ordinary host-process memory, so this implements the Linux
// wait/wake semantics with a global mutex and one host condition variable per
// waiter.  The guest address is the futex key (all threads share one address
// space; the private flag simply means no cross-process sharing is needed).
//
// The wait value check and enqueue happen under the global mutex.  A waker
// does not take that mutex for the guest's store to *uaddr, but it does take
// it before scanning waiters.  If the store happened before the waiter checked
// the word, the waiter observes the mismatch and returns EAGAIN; if it happened
// after the waiter enqueued, the waker finds it and wakes it.  Thus no wakeup
// between the check and sleeping can be lost.
#include "internal.h"

#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>

namespace axiom {
namespace shim {
namespace detail {

namespace {

constexpr int kFutexWait = 0x0;
constexpr int kFutexWake = 0x1;
constexpr int kFutexWaitBitset = 0x9;
constexpr int kFutexWakeBitset = 0xa;
constexpr int kFutexPrivateFlag = 0x80;
constexpr int kFutexClockRealtime = 0x100;
constexpr int kFutexCmdMask = ~(kFutexPrivateFlag | kFutexClockRealtime);
constexpr uint32_t kFutexBitsetMatchAny = 0xffffffffu;
constexpr long kNsPerSec = 1000000000L;

struct FutexWaiter {
    uintptr_t addr;
    uint32_t bitset;
    bool woken;
    pthread_cond_t cond;
    FutexWaiter *prev;
    FutexWaiter *next;
};

pthread_mutex_t g_futex_lock = PTHREAD_MUTEX_INITIALIZER;
FutexWaiter *g_futex_waiters = nullptr;

long futex_fail(int err)
{
    *guest_errno() = err;
    return -1;
}

long futex_unsupported(long op)
{
    char key[64];
    snprintf(key, sizeof(key), "futex-op:0x%lx", (unsigned long)op);
    if (log_once(key))
        logf("syscall(202) futex op 0x%lx not supported -> ENOSYS",
             (unsigned long)op);
    return futex_fail(AX_ENOSYS);
}

bool timespec_valid(const struct timespec *ts)
{
    return ts && ts->tv_sec >= 0 && ts->tv_nsec >= 0 &&
           ts->tv_nsec < kNsPerSec;
}

int host_clock(bool realtime)
{
    int h = clock_to_host(realtime ? AX_CLOCK_REALTIME : AX_CLOCK_MONOTONIC);
#ifdef CLOCK_MONOTONIC
    if (h < 0) h = realtime ? CLOCK_REALTIME : CLOCK_MONOTONIC;
#else
    if (h < 0) h = CLOCK_REALTIME;
#endif
    return h;
}

bool make_deadline(bool realtime, bool relative, const struct timespec *in,
                   struct timespec *out)
{
    if (relative) {
        struct timespec now;
        if (clock_gettime(host_clock(false), &now) != 0) return false;
        const time_t max_sec = (time_t)(INT64_MAX);
        if (now.tv_sec > 0 && in->tv_sec > max_sec - now.tv_sec)
            out->tv_sec = max_sec;
        else
            out->tv_sec = in->tv_sec + now.tv_sec;
        out->tv_nsec = in->tv_nsec + now.tv_nsec;
        if (out->tv_nsec >= kNsPerSec) {
            out->tv_nsec -= kNsPerSec;
            if (out->tv_sec < max_sec) ++out->tv_sec;
        }
    } else {
        *out = *in;
    }
    (void)realtime;
    return true;
}

void waiter_link(FutexWaiter *w)
{
    w->prev = nullptr;
    w->next = g_futex_waiters;
    if (g_futex_waiters) g_futex_waiters->prev = w;
    g_futex_waiters = w;
}

void waiter_unlink(FutexWaiter *w)
{
    if (w->prev)
        w->prev->next = w->next;
    else
        g_futex_waiters = w->next;
    if (w->next) w->next->prev = w->prev;
    w->prev = w->next = nullptr;
}

long futex_wait_impl(uintptr_t addr, uint32_t val, const struct timespec *timeout,
                     bool realtime, bool relative, uint32_t bitset)
{
    if (!bitset) return futex_fail(AX_EINVAL);
    if (!addr) return futex_fail(AX_EFAULT);
    if (addr & 3) return futex_fail(AX_EINVAL);

    struct timespec deadline;
    bool timed = timeout != nullptr;
    if (timed && !make_deadline(realtime, relative, timeout, &deadline))
        return futex_fail(AX_EINVAL);

    FutexWaiter w;
    w.addr = addr;
    w.bitset = bitset;
    w.woken = false;
    w.prev = w.next = nullptr;
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, host_clock(realtime));
    if (pthread_cond_init(&w.cond, &attr) != 0) {
        pthread_condattr_destroy(&attr);
        return futex_fail(AX_ENOMEM);
    }
    pthread_condattr_destroy(&attr);

    int rc = 0;
    pthread_mutex_lock(&g_futex_lock);
    uint32_t cur = __atomic_load_n((uint32_t *)addr, __ATOMIC_ACQUIRE);
    if (cur != val) {
        pthread_mutex_unlock(&g_futex_lock);
        pthread_cond_destroy(&w.cond);
        return futex_fail(AX_EAGAIN);
    }
    waiter_link(&w);
    for (;;) {
        if (w.woken) {
            rc = 0;
            break;
        }
        int r;
        if (timed)
            r = pthread_cond_timedwait(&w.cond, &g_futex_lock, &deadline);
        else
            r = pthread_cond_wait(&w.cond, &g_futex_lock);
        if (r == 0) continue;
        if (r == ETIMEDOUT) {
            if (!w.woken) {
                rc = AX_ETIMEDOUT;
                break;
            }
            continue;
        }
        rc = errno_to_guest(r);
        break;
    }
    waiter_unlink(&w);
    pthread_mutex_unlock(&g_futex_lock);
    pthread_cond_destroy(&w.cond);
    return rc ? futex_fail(rc) : 0;
}

long futex_wake_impl(uintptr_t addr, uint32_t count, uint32_t bitset)
{
    if (!bitset) return futex_fail(AX_EINVAL);
    if (!addr) return futex_fail(AX_EFAULT);
    if (addr & 3) return futex_fail(AX_EINVAL);
    int32_t nr = (int32_t)count;
    if (nr <= 0) return 0;

    int woken = 0;
    pthread_mutex_lock(&g_futex_lock);
    for (FutexWaiter *w = g_futex_waiters;
         w != nullptr && woken < nr;
         w = w->next) {
        if (w->addr != addr || w->woken) continue;
        if ((w->bitset & bitset) == 0) continue;
        w->woken = true;
        pthread_cond_signal(&w->cond);
        ++woken;
    }
    pthread_mutex_unlock(&g_futex_lock);
    return woken;
}

}  // namespace

long futex_syscall(long uaddr_l, long op_l, long val_l, long timeout_l,
                   long uaddr2_l, long val3_l)
{
    (void)uaddr2_l;
    uintptr_t uaddr = (uintptr_t)uaddr_l;
    int op = (int)op_l;
    uint32_t val = (uint32_t)val_l;
    uint32_t val3 = (uint32_t)val3_l;
    const struct timespec *timeout =
        (const struct timespec *)(uintptr_t)timeout_l;
    int cmd = op & kFutexCmdMask;
    bool realtime = (op & kFutexClockRealtime) != 0;

    if (realtime && cmd != kFutexWaitBitset)
        return futex_unsupported((long)op);

    switch (cmd) {
    case kFutexWait:
    case kFutexWaitBitset: {
        struct timespec ts;
        bool has_timeout = false;
        if (timeout) {
            ts = *timeout;
            if (!timespec_valid(&ts)) return futex_fail(AX_EINVAL);
            has_timeout = true;
        }
        bool relative = (cmd == kFutexWait);
        uint32_t bitset = relative ? kFutexBitsetMatchAny : val3;
        return futex_wait_impl(uaddr, val, has_timeout ? &ts : nullptr,
                               realtime, relative, bitset);
    }
    case kFutexWake:
    case kFutexWakeBitset: {
        uint32_t bitset = (cmd == kFutexWake) ? kFutexBitsetMatchAny : val3;
        return futex_wake_impl(uaddr, val, bitset);
    }
    default:
        return futex_unsupported((long)op);
    }
}

size_t futex_waiter_count(uintptr_t uaddr)
{
    size_t n = 0;
    pthread_mutex_lock(&g_futex_lock);
    for (FutexWaiter *w = g_futex_waiters; w; w = w->next)
        if (w->addr == uaddr && !w->woken) ++n;
    pthread_mutex_unlock(&g_futex_lock);
    return n;
}

}  // namespace detail
}  // namespace shim
}  // namespace axiom
