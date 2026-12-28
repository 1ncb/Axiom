// Axiom - Linux-specific shims: epoll, eventfd, timerfd, prctl, sysinfo,
// scheduling and process control (Phase 2).
//
// Orbis has no epoll/eventfd/timerfd, so epoll and eventfd are emulated on
// poll()/pipe(); timerfd is a logged deferral.  Process creation is refused:
// a Roblox guest must never fork or exec on the console.
#include "internal.h"

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef AXIOM_ORBIS
#include <orbis/libkernel.h>
#endif

namespace axiom {
namespace shim {

namespace detail {

// ======================================================================
// eventfd
// ======================================================================
struct EventFd {
    int fd;
    int wake_write;
    uint64_t counter;
    int flags;
    bool used;
};

EventFd g_eventfds[32];
pthread_mutex_t g_eventfd_lock = PTHREAD_MUTEX_INITIALIZER;

EventFd *eventfd_find(int fd)
{
    for (size_t i = 0; i < 32; ++i)
        if (g_eventfds[i].used && g_eventfds[i].fd == fd) return &g_eventfds[i];
    return nullptr;
}

bool eventfd_read(int fd, void *buf, size_t n, ssize_t *out)
{
    if (n < sizeof(uint64_t) || !buf) return false;
    pthread_mutex_lock(&g_eventfd_lock);
    EventFd *e = eventfd_find(fd);
    if (!e) {
        pthread_mutex_unlock(&g_eventfd_lock);
        return false;
    }
    if (e->counter == 0) {
        bool nonblock = e->flags & AX_EFD_NONBLOCK;
        pthread_mutex_unlock(&g_eventfd_lock);
        if (nonblock) {
            *out = -1;
            *guest_errno() = AX_EAGAIN;
            return true;
        }
        unsigned char c;
        while (read(fd, &c, 1) < 0 && errno == EINTR) {
        }
        pthread_mutex_lock(&g_eventfd_lock);
        e = eventfd_find(fd);
        if (!e) {
            pthread_mutex_unlock(&g_eventfd_lock);
            *out = -1;
            *guest_errno() = AX_EBADF;
            return true;
        }
    }
    uint64_t v = e->counter;
    e->counter = 0;
    pthread_mutex_unlock(&g_eventfd_lock);
    unsigned char c;
    (void)!read(fd, &c, 1);  // consume the readiness byte (non-blocking)
    memcpy(buf, &v, sizeof(v));
    *out = sizeof(v);
    return true;
}

bool eventfd_write(int fd, const void *buf, size_t n, ssize_t *out)
{
    if (n < sizeof(uint64_t) || !buf) return false;
    uint64_t v;
    memcpy(&v, buf, sizeof(v));
    pthread_mutex_lock(&g_eventfd_lock);
    EventFd *e = eventfd_find(fd);
    if (!e) {
        pthread_mutex_unlock(&g_eventfd_lock);
        return false;
    }
    if (v == ~0ull) {
        pthread_mutex_unlock(&g_eventfd_lock);
        *out = -1;
        *guest_errno() = AX_EINVAL;
        return true;
    }
    if (e->counter > ~0ull - 1 - v) {
        pthread_mutex_unlock(&g_eventfd_lock);
        *out = -1;
        *guest_errno() = (e->flags & AX_EFD_NONBLOCK) ? AX_EAGAIN : AX_EAGAIN;
        return true;
    }
    uint64_t old = e->counter;
    e->counter += v;
    int w = e->wake_write;
    pthread_mutex_unlock(&g_eventfd_lock);
    if (old == 0 && w >= 0) {
        unsigned char c = 1;
        (void)!write(w, &c, 1);
    }
    *out = sizeof(v);
    return true;
}

void eventfd_close(int fd)
{
    pthread_mutex_lock(&g_eventfd_lock);
    EventFd *e = eventfd_find(fd);
    if (e) {
        if (e->wake_write >= 0) close(e->wake_write);
        memset(e, 0, sizeof(*e));
    }
    pthread_mutex_unlock(&g_eventfd_lock);
}

}  // namespace detail

namespace {

int axiom_eventfd(unsigned initval, int flags)
{
    int p[2];
    if (pipe(p) != 0) {
        detail::capture_errno();
        return -1;
    }
    fcntl(p[1], F_SETFL, fcntl(p[1], F_GETFL) | O_NONBLOCK);
    if (flags & AX_EFD_NONBLOCK)
        fcntl(p[0], F_SETFL, fcntl(p[0], F_GETFL) | O_NONBLOCK);
#ifdef FD_CLOEXEC
    if (flags & AX_EFD_CLOEXEC) {
        fcntl(p[0], F_SETFD, FD_CLOEXEC);
        fcntl(p[1], F_SETFD, FD_CLOEXEC);
    }
#endif
    pthread_mutex_lock(&detail::g_eventfd_lock);
    for (size_t i = 0; i < 32; ++i) {
        if (!detail::g_eventfds[i].used) {
            detail::g_eventfds[i].used = true;
            detail::g_eventfds[i].fd = p[0];
            detail::g_eventfds[i].wake_write = p[1];
            detail::g_eventfds[i].counter = initval;
            detail::g_eventfds[i].flags = flags;
            if (initval) {
                unsigned char c = 1;
                (void)!write(p[1], &c, 1);
            }
            break;
        }
    }
    pthread_mutex_unlock(&detail::g_eventfd_lock);
    return p[0];
}

// ======================================================================
// epoll
// ======================================================================
struct EpollEntry {
    int fd;
    uint32_t events;
    uint64_t data;
    bool used;
};

struct EpollInstance {
    int fd;
    int keepalive;
    EpollEntry entries[128];
    bool used;
};

EpollInstance g_epolls[16];
pthread_mutex_t g_epoll_lock = PTHREAD_MUTEX_INITIALIZER;

EpollInstance *epoll_find(int fd)
{
    for (size_t i = 0; i < 16; ++i)
        if (g_epolls[i].used && g_epolls[i].fd == fd) return &g_epolls[i];
    return nullptr;
}

uint32_t epoll_guest_to_guest_poll(uint32_t ev)
{
    uint32_t p = 0;
    if (ev & AX_EPOLLIN) p |= AX_POLLIN;
    if (ev & AX_EPOLLOUT) p |= AX_POLLOUT;
    if (ev & AX_EPOLLPRI) p |= AX_POLLPRI;
    if (ev & AX_EPOLLERR) p |= AX_POLLERR;
    if (ev & AX_EPOLLHUP) p |= AX_POLLHUP;
    if (ev & AX_EPOLLNVAL) p |= AX_POLLNVAL;
    if (ev & AX_EPOLLRDNORM) p |= AX_POLLRDNORM;
    if (ev & AX_EPOLLRDBAND) p |= AX_POLLRDBAND;
    if (ev & AX_EPOLLWRNORM) p |= AX_POLLWRNORM;
    if (ev & AX_EPOLLWRBAND) p |= AX_POLLWRBAND;
    if (ev & AX_EPOLLRDHUP) p |= AX_POLLRDHUP;
    return p;
}

uint32_t guest_poll_to_epoll(uint32_t p)
{
    uint32_t ev = 0;
    if (p & AX_POLLIN) ev |= AX_EPOLLIN;
    if (p & AX_POLLOUT) ev |= AX_EPOLLOUT;
    if (p & AX_POLLPRI) ev |= AX_EPOLLPRI;
    if (p & AX_POLLERR) ev |= AX_EPOLLERR;
    if (p & AX_POLLHUP) ev |= AX_EPOLLHUP;
    if (p & AX_POLLNVAL) ev |= AX_EPOLLNVAL;
    if (p & AX_POLLRDNORM) ev |= AX_EPOLLRDNORM;
    if (p & AX_POLLRDBAND) ev |= AX_EPOLLRDBAND;
    if (p & AX_POLLWRNORM) ev |= AX_EPOLLWRNORM;
    if (p & AX_POLLWRBAND) ev |= AX_EPOLLWRBAND;
    if (p & AX_POLLRDHUP) ev |= AX_EPOLLRDHUP;
    if (p & AX_POLLMSG) ev |= AX_EPOLLMSG;
    return ev;
}

int axiom_epoll_create(int size)
{
    (void)size;
    int p[2];
    if (pipe(p) != 0) {
        detail::capture_errno();
        return -1;
    }
    pthread_mutex_lock(&g_epoll_lock);
    for (size_t i = 0; i < 16; ++i) {
        if (!g_epolls[i].used) {
            memset(&g_epolls[i], 0, sizeof(g_epolls[i]));
            g_epolls[i].used = true;
            g_epolls[i].fd = p[0];
            g_epolls[i].keepalive = p[1];
            break;
        }
    }
    pthread_mutex_unlock(&g_epoll_lock);
    return p[0];
}

int axiom_epoll_create1(int flags)
{
    int fd = axiom_epoll_create(0);
#ifdef FD_CLOEXEC
    if (fd >= 0 && (flags & AX_EPOLL_CLOEXEC)) fcntl(fd, F_SETFD, FD_CLOEXEC);
#else
    (void)flags;
#endif
    return fd;
}

int axiom_epoll_ctl(int epfd, int op, int fd, bionic::EpollEvent *event)
{
    pthread_mutex_lock(&g_epoll_lock);
    EpollInstance *e = epoll_find(epfd);
    if (!e) {
        pthread_mutex_unlock(&g_epoll_lock);
        *detail::guest_errno() = AX_EBADF;
        return -1;
    }
    int r = 0;
    if (op == AX_EPOLL_CTL_ADD) {
        EpollEntry *slot = nullptr;
        for (size_t i = 0; i < 128; ++i)
            if (!e->entries[i].used) {
                slot = &e->entries[i];
                break;
            }
        if (!slot) {
            r = -1;
            *detail::guest_errno() = AX_ENOMEM;
        } else {
            slot->used = true;
            slot->fd = fd;
            slot->events = event ? event->events : 0;
            slot->data = event ? event->data : 0;
        }
    } else if (op == AX_EPOLL_CTL_DEL) {
        for (size_t i = 0; i < 128; ++i)
            if (e->entries[i].used && e->entries[i].fd == fd) {
                e->entries[i].used = false;
                break;
            }
    } else if (op == AX_EPOLL_CTL_MOD) {
        for (size_t i = 0; i < 128; ++i)
            if (e->entries[i].used && e->entries[i].fd == fd) {
                e->entries[i].events = event ? event->events : 0;
                e->entries[i].data = event ? event->data : 0;
                break;
            }
    } else {
        r = -1;
        *detail::guest_errno() = AX_EINVAL;
    }
    pthread_mutex_unlock(&g_epoll_lock);
    return r;
}

int axiom_epoll_wait(int epfd, bionic::EpollEvent *events, int maxevents,
                     int timeout)
{
    if (!events || maxevents <= 0) {
        *detail::guest_errno() = AX_EINVAL;
        return -1;
    }
    struct pollfd pfds[128];
    EpollEntry saved[128];
    short requested[128];
    int n = 0;
    pthread_mutex_lock(&g_epoll_lock);
    EpollInstance *e = epoll_find(epfd);
    if (!e) {
        pthread_mutex_unlock(&g_epoll_lock);
        *detail::guest_errno() = AX_EBADF;
        return -1;
    }
    for (size_t i = 0; i < 128; ++i) {
        if (!e->entries[i].used) continue;
        requested[n] = (short)epoll_guest_to_guest_poll(e->entries[i].events);
        pfds[n] = {e->entries[i].fd,
                   detail::poll_events_to_host(requested[n]), 0};
        saved[n] = e->entries[i];
        ++n;
    }
    pthread_mutex_unlock(&g_epoll_lock);

    int r = ::poll(pfds, (nfds_t)n, timeout);
    if (r <= 0) {
        if (r < 0) detail::capture_errno();
        return r;
    }
    int out = 0;
    for (int i = 0; i < n && out < maxevents; ++i) {
        if (!pfds[i].revents) continue;
        short guest_rev = detail::poll_events_to_guest(pfds[i].revents,
                                                       requested[i]);
        uint32_t ev = guest_poll_to_epoll((uint32_t)(unsigned short)guest_rev);
        if (!ev) continue;
        events[out].events = ev;
        events[out].data = saved[i].data;
        ++out;
    }
    return out;
}

// ======================================================================
// timerfd - deferral
// ======================================================================
int axiom_timerfd_create(int clockid, int flags)
{
    (void)clockid;
    (void)flags;
    if (detail::log_once("timerfd_create"))
        detail::logf("timerfd_create deferred (no timerfd on Orbis yet)");
    *detail::guest_errno() = AX_ENOSYS;
    return -1;
}
int axiom_timerfd_settime(int fd, int flags, const void *new_value, void *old_value)
{
    (void)fd;
    (void)flags;
    (void)new_value;
    (void)old_value;
    if (detail::log_once("timerfd_settime"))
        detail::logf("timerfd_settime deferred");
    *detail::guest_errno() = AX_ENOSYS;
    return -1;
}

// ======================================================================
// process / scheduling
// ======================================================================
int axiom_gettid()
{
#ifdef AXIOM_ORBIS
    return (int)(uintptr_t)pthread_self();
#elif defined(SYS_gettid)
    return (int)syscall(SYS_gettid);
#else
    return (int)(uintptr_t)pthread_self();
#endif
}

int axiom_prctl(int option, ...)
{
    va_list ap;
    va_start(ap, option);
    unsigned long a2 = va_arg(ap, unsigned long);
    unsigned long a3 = va_arg(ap, unsigned long);
    unsigned long a4 = va_arg(ap, unsigned long);
    unsigned long a5 = va_arg(ap, unsigned long);
    va_end(ap);
    (void)a3;
    (void)a4;
    (void)a5;

    if (option == AX_PR_SET_NAME) {
        pthread_setname_np(pthread_self(), (const char *)a2);
        return 0;
    }
    if (option == AX_PR_GET_NAME) {
#if (defined(__ANDROID__) || defined(__linux__)) && defined(PR_GET_NAME)
        return ::prctl(PR_GET_NAME, (char *)a2);
#else
        return -1;
#endif
    }
#ifdef AX_PR_SET_DUMPABLE
    if (option == AX_PR_SET_DUMPABLE) return 0;
#endif
#ifdef AX_PR_SET_PDEATHSIG
    if (option == AX_PR_SET_PDEATHSIG) return 0;
#endif
#ifdef AX_PR_SET_KEEPCAPS
    if (option == AX_PR_SET_KEEPCAPS) return 0;
#endif
#ifdef AX_PR_SET_TIMERSLACK
    if (option == AX_PR_SET_TIMERSLACK) return 0;
#endif
    char key[64];
    snprintf(key, sizeof(key), "prctl:%d", option);
    if (detail::log_once(key))
        detail::logf("prctl(%d) not translated", option);
    *detail::guest_errno() = AX_EINVAL;
    return -1;
}

int axiom_sysinfo(bionic::SysInfo *out)
{
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) out->uptime = ts.tv_sec;
    long pages = sysconf(_SC_PHYS_PAGES);
    long avail = sysconf(_SC_AVPHYS_PAGES);
    long page = sysconf(_SC_PAGESIZE);
    if (pages > 0 && page > 0) out->totalram = (uint64_t)pages * (uint64_t)page;
    if (avail > 0 && page > 0) out->freeram = (uint64_t)avail * (uint64_t)page;
    out->mem_unit = 1;
    out->procs = 1;
    return 0;
}

int sched_policy_to_host(int g)
{
#ifdef SCHED_OTHER
    if (g == AX_SCHED_OTHER) return SCHED_OTHER;
#endif
#ifdef SCHED_FIFO
    if (g == AX_SCHED_FIFO) return SCHED_FIFO;
#endif
#ifdef SCHED_RR
    if (g == AX_SCHED_RR) return SCHED_RR;
#endif
#ifdef SCHED_BATCH
    if (g == AX_SCHED_BATCH) return SCHED_BATCH;
#endif
#ifdef SCHED_IDLE
    if (g == AX_SCHED_IDLE) return SCHED_IDLE;
#endif
    return g;
}

int axiom_sched_get_priority_max(int policy)
{
    return sched_get_priority_max(sched_policy_to_host(policy));
}
int axiom_sched_get_priority_min(int policy)
{
    return sched_get_priority_min(sched_policy_to_host(policy));
}
int axiom_sched_setscheduler(int pid, int policy, const struct sched_param *p)
{
    int r = sched_setscheduler(pid, sched_policy_to_host(policy), p);
    if (r != 0) detail::capture_errno();
    return r;
}
int axiom_sched_getscheduler(int pid)
{
    int r = sched_getscheduler(pid);
    if (r < 0) detail::capture_errno();
    return r;
}
int axiom_sched_getparam(int pid, struct sched_param *p)
{
    int r = sched_getparam(pid, p);
    if (r != 0) detail::capture_errno();
    return r;
}
int axiom_sched_getcpu()
{
#if defined(SYS_getcpu)
    unsigned cpu = 0;
    if (syscall(SYS_getcpu, &cpu, nullptr, nullptr) == 0) return (int)cpu;
#endif
    return 0;
}
int axiom_setpriority(int which, int who, int prio)
{
    int r = setpriority(which, who, prio);
    if (r != 0) detail::capture_errno();
    return r;
}
int axiom_getpriority(int which, int who)
{
    errno = 0;
    int r = getpriority(which, who);
    if (errno) detail::capture_errno();
    return r;
}

int axiom_fork()
{
    if (detail::log_once("fork"))
        detail::logf("fork() refused on Orbis");
    *detail::guest_errno() = AX_ENOSYS;
    return -1;
}
int axiom_execv(const char *, char *const[])
{
    if (detail::log_once("execv"))
        detail::logf("execv() refused on Orbis");
    *detail::guest_errno() = AX_ENOSYS;
    return -1;
}
int axiom_execve(const char *, char *const[], char *const[])
{
    if (detail::log_once("execve"))
        detail::logf("execve() refused on Orbis");
    *detail::guest_errno() = AX_ENOSYS;
    return -1;
}
int axiom_waitpid(int, int *, int)
{
    *detail::guest_errno() = AX_ECHILD;
    return -1;
}
long axiom_ptrace(int, int, void *, void *)
{
    *detail::guest_errno() = AX_ENOSYS;
    return -1;
}

const Symbol kLinuxSymbols[] = {
    AXIOM_SHIM("epoll_create", axiom_epoll_create),
    AXIOM_SHIM("epoll_create1", axiom_epoll_create1),
    AXIOM_SHIM("epoll_ctl", axiom_epoll_ctl),
    AXIOM_SHIM("epoll_wait", axiom_epoll_wait),
    AXIOM_SHIM("eventfd", axiom_eventfd),
    AXIOM_SHIM("timerfd_create", axiom_timerfd_create),
    AXIOM_SHIM("timerfd_settime", axiom_timerfd_settime),
    AXIOM_SHIM("gettid", axiom_gettid),
    AXIOM_SHIM("prctl", axiom_prctl),
    AXIOM_SHIM("sysinfo", axiom_sysinfo),
    AXIOM_SHIM("sched_get_priority_max", axiom_sched_get_priority_max),
    AXIOM_SHIM("sched_get_priority_min", axiom_sched_get_priority_min),
    AXIOM_SHIM("sched_setscheduler", axiom_sched_setscheduler),
    AXIOM_SHIM("sched_getscheduler", axiom_sched_getscheduler),
    AXIOM_SHIM("sched_getparam", axiom_sched_getparam),
    AXIOM_SHIM("sched_getcpu", axiom_sched_getcpu),
    AXIOM_SHIM("setpriority", axiom_setpriority),
    AXIOM_SHIM("getpriority", axiom_getpriority),
    AXIOM_SHIM("fork", axiom_fork),
    AXIOM_SHIM("execv", axiom_execv),
    AXIOM_SHIM("execve", axiom_execve),
    AXIOM_SHIM("waitpid", axiom_waitpid),
    AXIOM_SHIM("ptrace", axiom_ptrace),
};

}  // namespace

// Registered through the libc table's owner?  No: linux-specific symbols are
// appended to the runtime table via this accessor, added to the registry.
const Symbol *linux_symbols() { return kLinuxSymbols; }
size_t linux_symbol_count()
{
    return sizeof(kLinuxSymbols) / sizeof(kLinuxSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
