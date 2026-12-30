// Axiom - Bionic to Orbis ABI translation (Phase 2).
//
// Everything here is about the *shape* of data crossing the guest/host
// boundary: errno numbering, FILE* identity, struct stat/dirent/sigaction/
// statvfs/sysinfo/addrinfo layouts, and the flag/constant namespaces
// (open, fcntl, clock, signal, socket).  The shim functions themselves live
// in the other translation units and call these helpers.
#include "internal.h"

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>

namespace axiom {
namespace shim {
namespace detail {

// ======================================================================
// errno
// ======================================================================
namespace {

struct ErrnoMap {
    int host;
    int guest;
};

const ErrnoMap kErrnoMap[] = {
#include "errno_map.inc"
};

thread_local int g_guest_errno = 0;

struct SigMap {
    int host;
    int guest;
};

#if !defined(AXIOM_ORBIS)
const SigMap kSigMap[] = {
#include "signal_map.inc"
};
#endif

}  // namespace

int *guest_errno() { return &g_guest_errno; }

int errno_to_guest(int host_errno)
{
    if (host_errno <= 0) return 0;
    for (size_t i = 0; i < sizeof(kErrnoMap) / sizeof(kErrnoMap[0]); ++i)
        if (kErrnoMap[i].host == host_errno) return kErrnoMap[i].guest;
    return host_errno;  // best effort: low-numbered POSIX errnos agree
}

void capture_errno() { g_guest_errno = errno_to_guest(errno); }

int errno_to_host(int guest_errno)
{
    if (guest_errno <= 0) return 0;
    for (size_t i = 0; i < sizeof(kErrnoMap) / sizeof(kErrnoMap[0]); ++i)
        if (kErrnoMap[i].guest == guest_errno) return kErrnoMap[i].host;
    return guest_errno;
}

static int signal_to_host_impl(int guest)
{
#if defined(AXIOM_ORBIS)
    // Guest is Bionic/Linux numbering; host is Orbis's FreeBSD-derived
    // numbering (run 5: SIGBUS=10, SIGUSR1=30 on the console, not 7/10).
    switch (guest) {
    case AX_SIGBUS:   return 10;
    case AX_SIGUSR1:  return 30;
    case AX_SIGUSR2:  return 31;
    case AX_SIGCHLD:  return 20;
    case AX_SIGCONT:  return 19;
    case AX_SIGSTOP:  return 17;
    case AX_SIGTSTP:  return 18;
    case AX_SIGURG:   return 16;
    case AX_SIGIO:    return 23;
    case AX_SIGPWR:   return 29;
    case AX_SIGSYS:   return 12;
    case AX_SIGTRAP:  return 5;
    default:          return guest;
    }
#else
    for (size_t i = 0; i < sizeof(kSigMap) / sizeof(kSigMap[0]); ++i)
        if (kSigMap[i].guest == guest) return kSigMap[i].host;
    return guest;
#endif
}

static int signal_to_guest_impl(int host)
{
#if defined(AXIOM_ORBIS)
    switch (host) {
    case 10: return AX_SIGBUS;
    case 30: return AX_SIGUSR1;
    case 31: return AX_SIGUSR2;
    case 20: return AX_SIGCHLD;
    case 19: return AX_SIGCONT;
    case 17: return AX_SIGSTOP;
    case 18: return AX_SIGTSTP;
    case 16: return AX_SIGURG;
    case 23: return AX_SIGIO;
    case 29: return AX_SIGPWR;
    case 12: return AX_SIGSYS;
    default: return host;
    }
#else
    for (size_t i = 0; i < sizeof(kSigMap) / sizeof(kSigMap[0]); ++i)
        if (kSigMap[i].host == host) return kSigMap[i].guest;
    return host;
#endif
}

// ======================================================================
// FILE*
// ======================================================================
FILE *file_to_host(FILE *f)
{
    uintptr_t p = (uintptr_t)f;
    uintptr_t base = (uintptr_t)g_sF;
    if (p < base || p >= base + sizeof(g_sF)) return f;  // already a host FILE*
    size_t index = (p - base) / bionic::kFileSize;
    switch (index) {
    case 0: return stdin;
    case 1: return stdout;
    case 2: return stderr;
    default: return f;
    }
}

FILE *file_from_host(FILE *f)
{
    if (f == stdin) return (FILE *)(g_sF + 0 * bionic::kFileSize);
    if (f == stdout) return (FILE *)(g_sF + 1 * bionic::kFileSize);
    if (f == stderr) return (FILE *)(g_sF + 2 * bionic::kFileSize);
    return f;
}

// ======================================================================
// struct stat / statvfs
// ======================================================================
void stat_to_guest(const axiom_host_stat &in, bionic::Stat *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->st_dev = (uint64_t)in.st_dev;
    out->st_ino = (uint64_t)in.st_ino;
    out->st_nlink = (uint64_t)in.st_nlink;
    out->st_mode = (uint32_t)in.st_mode;
    out->st_uid = (uint32_t)in.st_uid;
    out->st_gid = (uint32_t)in.st_gid;
    out->st_rdev = (uint64_t)in.st_rdev;
    out->st_size = (int64_t)in.st_size;
    out->st_blksize = (int64_t)in.st_blksize;
    out->st_blocks = (int64_t)in.st_blocks;
    out->st_atim_sec = (int64_t)in.st_atim.tv_sec;
    out->st_atim_nsec = (int64_t)in.st_atim.tv_nsec;
    out->st_mtim_sec = (int64_t)in.st_mtim.tv_sec;
    out->st_mtim_nsec = (int64_t)in.st_mtim.tv_nsec;
    out->st_ctim_sec = (int64_t)in.st_ctim.tv_sec;
    out->st_ctim_nsec = (int64_t)in.st_ctim.tv_nsec;
}

void raw_stat_to_guest(const void *raw_ptr, bionic::Stat *out)
{
    if (!raw_ptr || !out) return;
    const unsigned char *raw = (const unsigned char *)raw_ptr;
    auto field = [raw](size_t off, auto *dst) {
        memcpy(dst, raw + off, sizeof(*dst));
    };
    memset(out, 0, sizeof(*out));
    uint32_t dev = 0, ino = 0, uid = 0, gid = 0, rdev = 0, blksize = 0;
    uint16_t mode = 0, nlink = 0;
    int64_t asec = 0, ansec = 0, msec = 0, mnsec = 0, csec = 0, cnsec = 0;
    int64_t size = 0, blocks = 0;
    field(0x00, &dev);
    field(0x04, &ino);
    field(0x08, &mode);
    field(0x0a, &nlink);
    field(0x0c, &uid);
    field(0x10, &gid);
    field(0x14, &rdev);
    field(0x18, &asec);
    field(0x20, &ansec);
    field(0x28, &msec);
    field(0x30, &mnsec);
    field(0x38, &csec);
    field(0x40, &cnsec);
    field(0x48, &size);
    field(0x50, &blocks);
    field(0x58, &blksize);
    out->st_dev = dev;
    out->st_ino = ino;
    out->st_nlink = nlink;
    out->st_mode = mode;
    out->st_uid = uid;
    out->st_gid = gid;
    out->st_rdev = rdev;
    out->st_size = size;
    out->st_blksize = blksize;
    out->st_blocks = blocks;
    out->st_atim_sec = asec;
    out->st_atim_nsec = ansec;
    out->st_mtim_sec = msec;
    out->st_mtim_nsec = mnsec;
    out->st_ctim_sec = csec;
    out->st_ctim_nsec = cnsec;
}

void statvfs_to_guest(const axiom_host_statvfs &in, bionic::StatVfs *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->f_bsize = in.f_bsize;
    out->f_frsize = in.f_frsize;
    out->f_blocks = in.f_blocks;
    out->f_bfree = in.f_bfree;
    out->f_bavail = in.f_bavail;
    out->f_files = in.f_files;
    out->f_ffree = in.f_ffree;
    out->f_favail = in.f_favail;
    out->f_fsid = in.f_fsid;
    out->f_flag = in.f_flag;
    out->f_namemax = in.f_namemax;
}

// ======================================================================
// signal
// ======================================================================
namespace {

int sa_flags_to_host(int g)
{
#if defined(AXIOM_ORBIS)
    // Orbis signal flags are FreeBSD's, not OpenOrbis's Linux-style macros.
    int h = 0;
    if (g & AX_SA_ONSTACK)  h |= 0x0001;
    if (g & AX_SA_RESTART)  h |= 0x0002;
    if (g & AX_SA_RESETHAND) h |= 0x0004;
    if (g & AX_SA_NOCLDSTOP) h |= 0x0008;
    if (g & AX_SA_NODEFER)   h |= 0x0010;
    if (g & AX_SA_NOCLDWAIT) h |= 0x0020;
    if (g & AX_SA_SIGINFO)   h |= 0x0040;
    return h;
#else
    int h = 0;
#define AX_SA_FLAG(bit) \
    if (g & AX_SA_##bit) { \
        _Pragma("GCC diagnostic push") \
        _Pragma("GCC diagnostic ignored \"-Wundef\"") \
        h |= SA_##bit; \
        _Pragma("GCC diagnostic pop") \
    }
    AX_SA_FLAG(NOCLDSTOP)
    AX_SA_FLAG(NOCLDWAIT)
    AX_SA_FLAG(SIGINFO)
    AX_SA_FLAG(ONSTACK)
    AX_SA_FLAG(RESTART)
    AX_SA_FLAG(NODEFER)
    AX_SA_FLAG(RESETHAND)
#undef AX_SA_FLAG
    return h;
#endif
}

int sa_flags_to_guest(int h)
{
#if defined(AXIOM_ORBIS)
    int g = 0;
    if (h & 0x0001) g |= AX_SA_ONSTACK;
    if (h & 0x0002) g |= AX_SA_RESTART;
    if (h & 0x0004) g |= AX_SA_RESETHAND;
    if (h & 0x0008) g |= AX_SA_NOCLDSTOP;
    if (h & 0x0010) g |= AX_SA_NODEFER;
    if (h & 0x0020) g |= AX_SA_NOCLDWAIT;
    if (h & 0x0040) g |= AX_SA_SIGINFO;
    return g;
#else
    int g = 0;
#define AX_SA_FLAG(bit) if (h & SA_##bit) g |= AX_SA_##bit;
    AX_SA_FLAG(NOCLDSTOP)
    AX_SA_FLAG(NOCLDWAIT)
    AX_SA_FLAG(SIGINFO)
    AX_SA_FLAG(ONSTACK)
    AX_SA_FLAG(RESTART)
    AX_SA_FLAG(NODEFER)
    AX_SA_FLAG(RESETHAND)
#undef AX_SA_FLAG
    return g;
#endif
}

}  // namespace

int signal_to_host(int guest) { return signal_to_host_impl(guest); }
int signal_to_guest(int host) { return signal_to_guest_impl(host); }

uint64_t sigset_to_host_mask(uint64_t guest)
{
    uint64_t host = 0;
    for (int s = 1; s <= 64; ++s) {
        if (!(guest & (1ull << (s - 1)))) continue;
        int hs = signal_to_host_impl(s);
        if (hs >= 1 && hs <= 64) host |= 1ull << (hs - 1);
    }
    return host;
}

uint64_t sigset_from_host_mask(const void *host_set)
{
    const sigset_t *set = (const sigset_t *)host_set;
    uint64_t guest = 0;
    for (int s = 1; s <= 64; ++s) {
        if (!sigismember(set, s)) continue;
        int gs = signal_to_guest_impl(s);
        if (gs >= 1 && gs <= 64) guest |= 1ull << (gs - 1);
    }
    return guest;
}

void sigaction_to_host(const bionic::SigAction *in, axiom_host_sigaction *out)
{
    memset(out, 0, sizeof(*out));
    if (!in) return;
    out->sa_handler = in->sa_handler_fn;
    out->sa_flags = sa_flags_to_host(in->sa_flags_bits);
    sigemptyset(&out->sa_mask);
    for (int s = 1; s <= 64; ++s) {
        if (!(in->sa_mask_bits & (1ull << (s - 1)))) continue;
        int hs = signal_to_host_impl(s);
        if (hs > 0) sigaddset(&out->sa_mask, hs);
    }
}

void sigaction_to_guest(const axiom_host_sigaction &in, bionic::SigAction *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->sa_handler_fn = in.sa_handler;
    out->sa_flags_bits = sa_flags_to_guest(in.sa_flags);
    out->sa_mask_bits = sigset_from_host_mask(&in.sa_mask);
}

void stack_to_host(const bionic::Stack *in, axiom_host_stack_t *out)
{
#if defined(AXIOM_ORBIS)
    static_assert(sizeof(axiom_host_stack_t) == 24, "Orbis stack_t size");
    static_assert(offsetof(axiom_host_stack_t, ss_size) == 8, "Orbis ss_size offset");
    static_assert(offsetof(axiom_host_stack_t, ss_flags) == 16, "Orbis ss_flags offset");
#endif
    memset(out, 0, sizeof(*out));
    if (!in) return;
    out->ss_sp = in->ss_sp;
    out->ss_size = in->ss_size;
    out->ss_flags = in->ss_flags;
#if defined(AXIOM_ORBIS)
    out->ss_align = 0;
#endif
}

void stack_to_guest(const axiom_host_stack_t &in, bionic::Stack *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->ss_sp = in.ss_sp;
    out->ss_flags = in.ss_flags;
    out->ss_size = in.ss_size;
}

// ======================================================================
// clock ids
// ======================================================================
int clock_to_host(int guest)
{
#if defined(AXIOM_ORBIS)
    // OpenOrbis <time.h> carries Linux/Android clock ids, but the Orbis
    // libkernel clock ABI is FreeBSD's: 0 is realtime and 4 is wall-clock
    // monotonic, while id 1 is process virtual/CPU time.  Passing the header
    // constant through made "monotonic" stop while a thread slept (run 5).
    switch (guest) {
    case AX_CLOCK_REALTIME:
    case AX_CLOCK_REALTIME_COARSE:
        return 0;
    case AX_CLOCK_MONOTONIC:
    case AX_CLOCK_MONOTONIC_RAW:
    case AX_CLOCK_MONOTONIC_COARSE:
    case AX_CLOCK_BOOTTIME:
        return 4;
    default:
        return -1;
    }
#else
#ifdef CLOCK_REALTIME
    if (guest == AX_CLOCK_REALTIME) return CLOCK_REALTIME;
#endif
#ifdef CLOCK_MONOTONIC
    if (guest == AX_CLOCK_MONOTONIC) return CLOCK_MONOTONIC;
#endif
#ifdef CLOCK_PROCESS_CPUTIME_ID
    if (guest == AX_CLOCK_PROCESS_CPUTIME_ID) return CLOCK_PROCESS_CPUTIME_ID;
#endif
#ifdef CLOCK_THREAD_CPUTIME_ID
    if (guest == AX_CLOCK_THREAD_CPUTIME_ID) return CLOCK_THREAD_CPUTIME_ID;
#endif
#ifdef CLOCK_MONOTONIC_RAW
    if (guest == AX_CLOCK_MONOTONIC_RAW) return CLOCK_MONOTONIC_RAW;
#endif
#ifdef CLOCK_REALTIME_COARSE
    if (guest == AX_CLOCK_REALTIME_COARSE) return CLOCK_REALTIME_COARSE;
#endif
#ifdef CLOCK_MONOTONIC_COARSE
    if (guest == AX_CLOCK_MONOTONIC_COARSE) return CLOCK_MONOTONIC_COARSE;
#endif
#ifdef CLOCK_BOOTTIME
    if (guest == AX_CLOCK_BOOTTIME) return CLOCK_BOOTTIME;
#endif
    return -1;
#endif  // AXIOM_ORBIS
}

// ======================================================================
// open/fcntl flags
// ======================================================================
int open_flags_to_host(int g)
{
    int h = g & AX_O_ACCMODE;  // O_RDONLY/O_WRONLY/O_RDWR agree
#define AX_O_FLAG(name) \
    if (g & AX_O_##name) { \
        _Pragma("GCC diagnostic push") \
        _Pragma("GCC diagnostic ignored \"-Wundef\"") \
        h |= O_##name; \
        _Pragma("GCC diagnostic pop") \
    }
#ifdef O_CREAT
    AX_O_FLAG(CREAT)
#endif
#ifdef O_EXCL
    AX_O_FLAG(EXCL)
#endif
#ifdef O_NOCTTY
    AX_O_FLAG(NOCTTY)
#endif
#ifdef O_TRUNC
    AX_O_FLAG(TRUNC)
#endif
#ifdef O_APPEND
    AX_O_FLAG(APPEND)
#endif
#ifdef O_NONBLOCK
    AX_O_FLAG(NONBLOCK)
#endif
#ifdef O_DSYNC
    AX_O_FLAG(DSYNC)
#endif
#ifdef O_ASYNC
    AX_O_FLAG(ASYNC)
#endif
#ifdef O_DIRECT
    AX_O_FLAG(DIRECT)
#endif
#ifdef O_DIRECTORY
    AX_O_FLAG(DIRECTORY)
#endif
#ifdef O_NOFOLLOW
    AX_O_FLAG(NOFOLLOW)
#endif
#ifdef O_NOATIME
    AX_O_FLAG(NOATIME)
#endif
#ifdef O_CLOEXEC
    AX_O_FLAG(CLOEXEC)
#endif
#ifdef O_SYNC
    AX_O_FLAG(SYNC)
#endif
#undef AX_O_FLAG
    return h;
}

int open_flags_to_guest(int h)
{
    int g = h & AX_O_ACCMODE;
#define AX_H_FLAG(name) \
    if (h & O_##name) g |= AX_O_##name;
#ifdef O_CREAT
    AX_H_FLAG(CREAT)
#endif
#ifdef O_EXCL
    AX_H_FLAG(EXCL)
#endif
#ifdef O_NOCTTY
    AX_H_FLAG(NOCTTY)
#endif
#ifdef O_TRUNC
    AX_H_FLAG(TRUNC)
#endif
#ifdef O_APPEND
    AX_H_FLAG(APPEND)
#endif
#ifdef O_NONBLOCK
    AX_H_FLAG(NONBLOCK)
#endif
#ifdef O_DSYNC
    AX_H_FLAG(DSYNC)
#endif
#ifdef O_ASYNC
    AX_H_FLAG(ASYNC)
#endif
#ifdef O_DIRECT
    AX_H_FLAG(DIRECT)
#endif
#ifdef O_DIRECTORY
    AX_H_FLAG(DIRECTORY)
#endif
#ifdef O_NOFOLLOW
    AX_H_FLAG(NOFOLLOW)
#endif
#ifdef O_NOATIME
    AX_H_FLAG(NOATIME)
#endif
#ifdef O_CLOEXEC
    AX_H_FLAG(CLOEXEC)
#endif
#ifdef O_SYNC
    AX_H_FLAG(SYNC)
#endif
#undef AX_H_FLAG
    return g;
}

int fcntl_setfl_arg_to_host(int g)
{
    // F_SETFL only accepts file status flags.  Linux callers commonly pass
    // the current open flags (e.g. O_RDWR | O_NONBLOCK) rather than masking
    // out the access mode; Linux ignores those bits, but the PS4/FreeBSD
    // kernel rejects an access-mode bit with EACCES.  Keep only the settable
    // status bits and translate those to host values.
    const int status_mask = AX_O_APPEND | AX_O_NONBLOCK | AX_O_DSYNC |
                            AX_O_ASYNC | AX_O_DIRECT | AX_O_NOATIME |
                            AX_O_SYNC;
    return open_flags_to_host(g & status_mask);
}

int fcntl_cmd_to_host(int g)
{
#ifdef F_DUPFD
    if (g == AX_F_DUPFD) return F_DUPFD;
#endif
#ifdef F_GETFD
    if (g == AX_F_GETFD) return F_GETFD;
#endif
#ifdef F_SETFD
    if (g == AX_F_SETFD) return F_SETFD;
#endif
#ifdef F_GETFL
    if (g == AX_F_GETFL) return F_GETFL;
#endif
#ifdef F_SETFL
    if (g == AX_F_SETFL) return F_SETFL;
#endif
#ifdef F_GETLK
    if (g == AX_F_GETLK) return F_GETLK;
#endif
#ifdef F_SETLK
    if (g == AX_F_SETLK) return F_SETLK;
#endif
#ifdef F_SETLKW
    if (g == AX_F_SETLKW) return F_SETLKW;
#endif
#ifdef F_GETOWN
    if (g == AX_F_GETOWN) return F_GETOWN;
#endif
#ifdef F_SETOWN
    if (g == AX_F_SETOWN) return F_SETOWN;
#endif
    return -1;
}

// ======================================================================
// socket constants
// ======================================================================
int socket_family_to_host(int g)
{
    if (g == AX_AF_UNSPEC) return AF_UNSPEC;
    if (g == AX_AF_UNIX) return AF_UNIX;
    if (g == AX_AF_INET) return AF_INET;
    if (g == AX_AF_INET6) return AF_INET6;
    return g;
}

int socket_type_to_host(int g)
{
    int h = g & 0xf;  // STREAM/DGRAM/RAW/SEQPACKET
#ifdef SOCK_CLOEXEC
    if (g & AX_SOCK_CLOEXEC) h |= SOCK_CLOEXEC;
#endif
#ifdef SOCK_NONBLOCK
    if (g & AX_SOCK_NONBLOCK) h |= SOCK_NONBLOCK;
#endif
    return h;
}

int socket_level_to_host(int g)
{
    if (g == AX_SOL_SOCKET) return SOL_SOCKET;
    if (g == AX_IPPROTO_IP) return IPPROTO_IP;
    if (g == AX_IPPROTO_TCP) return IPPROTO_TCP;
    if (g == AX_IPPROTO_UDP) return IPPROTO_UDP;
    if (g == AX_IPPROTO_IPV6) return IPPROTO_IPV6;
    return g;
}

// PS4/FreeBSD kernel socket option numbers.  OpenOrbis's <sys/socket.h>
// already uses FreeBSD's SO_* numbers, but its <netinet/in.h> and
// <netinet/tcp.h> carry Linux option numbers.  ps4-kit's overlay confirms
// the SO_* set and IPV6_V6ONLY=27.  The PS4 kernel's TCP keepalive numbers
// are the FreeBSD 9.3 kernel numbers from sys/netinet/tcp.h (TCP_KEEPIDLE=256,
// TCP_KEEPINTVL=512, TCP_KEEPCNT=1024); OpenOrbis/orbis-compat headers expose
// Linux's 4/5/6 instead.  Only mappings backed by this evidence (or the
// Linux-compatible TCP_NODELAY=1) are forwarded.  Unknown options return -1
// so the caller fails with a logged ENOPROTOOPT instead of passing a raw
// Linux option number to the FreeBSD-shaped kernel.
int ps4_socket_optname_to_kernel(int guest_level, int guest_opt)
{
    if (guest_level == AX_SOL_SOCKET) {
        switch (guest_opt) {
        case AX_SO_DEBUG: return 0x0001;
        case AX_SO_REUSEADDR: return 0x0004;
        case AX_SO_TYPE: return 0x1008;
        case AX_SO_ERROR: return 0x1007;
        case AX_SO_DONTROUTE: return 0x0010;
        case AX_SO_BROADCAST: return 0x0020;
        case AX_SO_SNDBUF: return 0x1001;
        case AX_SO_RCVBUF: return 0x1002;
        case AX_SO_KEEPALIVE: return 0x0008;
        case AX_SO_OOBINLINE: return 0x0100;
        case AX_SO_LINGER: return 0x0080;
        case AX_SO_REUSEPORT: return 0x0200;
        case AX_SO_RCVLOWAT: return 0x1004;
        case AX_SO_SNDLOWAT: return 0x1003;
        case AX_SO_RCVTIMEO: return 0x1006;
        case AX_SO_SNDTIMEO: return 0x1005;
        case AX_SO_TIMESTAMP: return 0x0400;
        case AX_SO_ACCEPTCONN: return 0x0002;
        default: return -1;
        }
    }
    if (guest_level == AX_IPPROTO_TCP) {
        switch (guest_opt) {
        case AX_TCP_NODELAY: return 1;
        case AX_TCP_KEEPIDLE: return 256;   // FreeBSD TCP_KEEPIDLE
        case AX_TCP_KEEPINTVL: return 512;  // FreeBSD TCP_KEEPINTVL
        case AX_TCP_KEEPCNT: return 1024;   // FreeBSD TCP_KEEPCNT
        default: return -1;
        }
    }
    if (guest_level == AX_IPPROTO_IPV6) {
        // PS4 kernel uses FreeBSD's IPV6_V6ONLY=27 (ps4-kit overlay); guest
        // Linux ABI and OpenOrbis's header both say 26.
        if (guest_opt == 26) return 27;
        return -1;
    }
    // IP-level and remaining IPv6 options are not evidenced against the
    // PS4 kernel; refuse them rather than passing Linux option numbers.
    if (guest_level == AX_IPPROTO_IP) return -1;
    return -1;
}

int socket_optname_to_host(int guest_level, int g)
{
#ifdef AXIOM_ORBIS
    return ps4_socket_optname_to_kernel(guest_level, g);
#else
    if (guest_level == AX_SOL_SOCKET) {
#define AX_SO_OPT(name) if (g == AX_SO_##name) return SO_##name;
#ifdef SO_REUSEADDR
        AX_SO_OPT(REUSEADDR)
#endif
#ifdef SO_KEEPALIVE
        AX_SO_OPT(KEEPALIVE)
#endif
#ifdef SO_DONTROUTE
        AX_SO_OPT(DONTROUTE)
#endif
#ifdef SO_BROADCAST
        AX_SO_OPT(BROADCAST)
#endif
#ifdef SO_LINGER
        AX_SO_OPT(LINGER)
#endif
#ifdef SO_OOBINLINE
        AX_SO_OPT(OOBINLINE)
#endif
#ifdef SO_SNDBUF
        AX_SO_OPT(SNDBUF)
#endif
#ifdef SO_RCVBUF
        AX_SO_OPT(RCVBUF)
#endif
#ifdef SO_SNDLOWAT
        AX_SO_OPT(SNDLOWAT)
#endif
#ifdef SO_RCVLOWAT
        AX_SO_OPT(RCVLOWAT)
#endif
#ifdef SO_SNDTIMEO
        AX_SO_OPT(SNDTIMEO)
#endif
#ifdef SO_RCVTIMEO
        AX_SO_OPT(RCVTIMEO)
#endif
#ifdef SO_ERROR
        AX_SO_OPT(ERROR)
#endif
#ifdef SO_TYPE
        AX_SO_OPT(TYPE)
#endif
#ifdef SO_REUSEPORT
        AX_SO_OPT(REUSEPORT)
#endif
#ifdef SO_DEBUG
        AX_SO_OPT(DEBUG)
#endif
#ifdef SO_ACCEPTCONN
        AX_SO_OPT(ACCEPTCONN)
#endif
#ifdef SO_TIMESTAMP
        AX_SO_OPT(TIMESTAMP)
#endif
#undef AX_SO_OPT
    } else if (guest_level == AX_IPPROTO_TCP) {
#ifdef TCP_NODELAY
        if (g == AX_TCP_NODELAY) return TCP_NODELAY;
#endif
#ifdef TCP_KEEPIDLE
        if (g == AX_TCP_KEEPIDLE) return TCP_KEEPIDLE;
#endif
#ifdef TCP_KEEPINTVL
        if (g == AX_TCP_KEEPINTVL) return TCP_KEEPINTVL;
#endif
#ifdef TCP_KEEPCNT
        if (g == AX_TCP_KEEPCNT) return TCP_KEEPCNT;
#endif
    }
    return -1;
#endif
}

// ======================================================================
// socket message flags and poll event bits
//
// Guest Bionic and OpenOrbis's headers use Linux values, but the PS4 kernel
// is FreeBSD-derived.  The numbers below are the kernel ABI from ps4-kit's
// libc overlay (MSG_NOSIGNAL=0x20000, MSG_NBIO=0x4000, ...).  Never pass a
// raw Linux MSG_* or POLL* value to the kernel under AXIOM_ORBIS.
// ======================================================================
namespace {
constexpr int kMsgOob = 0x0001;
constexpr int kMsgPeek = 0x0002;
constexpr int kMsgDontRoute = 0x0004;
constexpr int kMsgEor = 0x0008;
constexpr int kMsgTrunc = 0x0010;
constexpr int kMsgCtrunc = 0x0020;
constexpr int kMsgWaitAll = 0x0040;
constexpr int kMsgDontWait = 0x0080;
constexpr int kMsgEof = 0x0100;
constexpr int kMsgNbio = 0x4000;
constexpr int kMsgNoSignal = 0x20000;

constexpr int kPs4MsgKnownInput =
    AX_MSG_OOB | AX_MSG_PEEK | AX_MSG_DONTROUTE | AX_MSG_CTRUNC |
    AX_MSG_TRUNC | AX_MSG_DONTWAIT | AX_MSG_EOR | AX_MSG_WAITALL |
    AX_MSG_NOSIGNAL | AX_MSG_MORE | AX_MSG_WAITFORONE |
    AX_MSG_CMSG_CLOEXEC | AX_MSG_FIN | AX_MSG_SYN | AX_MSG_CONFIRM |
    AX_MSG_RST | AX_MSG_ERRQUEUE | AX_MSG_FASTOPEN | AX_MSG_BATCH;
}  // namespace

int ps4_msg_flags_to_kernel(int guest_flags)
{
    int k = 0;
    if (guest_flags & AX_MSG_OOB) k |= kMsgOob;
    if (guest_flags & AX_MSG_PEEK) k |= kMsgPeek;
    if (guest_flags & AX_MSG_DONTROUTE) k |= kMsgDontRoute;
    if (guest_flags & AX_MSG_TRUNC) k |= kMsgTrunc;
    if (guest_flags & AX_MSG_DONTWAIT) k |= kMsgDontWait;
    if (guest_flags & AX_MSG_EOR) k |= kMsgEor;
    if (guest_flags & AX_MSG_WAITALL) k |= kMsgWaitAll;
    if (guest_flags & AX_MSG_NOSIGNAL) k |= kMsgNoSignal;
    // MSG_MORE, MSG_WAITFORONE and MSG_CMSG_CLOEXEC have no PS4 kernel
    // equivalent (or are handled in the shim); strip them rather than
    // letting their Linux bit patterns collide with FreeBSD flags.
    int unsupported = guest_flags & ~kPs4MsgKnownInput;
    if (unsupported && log_once("msg-flags-unsupported"))
        logf("net: unsupported guest MSG bits 0x%x stripped", (unsigned)unsupported);
    return k;
}

int ps4_msg_flags_to_guest(int kernel_flags)
{
    int g = 0;
    if (kernel_flags & kMsgOob) g |= AX_MSG_OOB;
    if (kernel_flags & kMsgPeek) g |= AX_MSG_PEEK;
    if (kernel_flags & kMsgDontRoute) g |= AX_MSG_DONTROUTE;
    if (kernel_flags & kMsgEor) g |= AX_MSG_EOR;
    if (kernel_flags & kMsgWaitAll) g |= AX_MSG_WAITALL;
    if (kernel_flags & kMsgTrunc) g |= AX_MSG_TRUNC;
    if (kernel_flags & kMsgCtrunc) g |= AX_MSG_CTRUNC;
    if (kernel_flags & kMsgDontWait) g |= AX_MSG_DONTWAIT;
    if (kernel_flags & kMsgEof) g |= AX_MSG_EOF;
    if (kernel_flags & kMsgNbio) g |= AX_MSG_DONTWAIT;
    if (kernel_flags & kMsgNoSignal) g |= AX_MSG_NOSIGNAL;
    return g;
}

int msg_flags_to_host(int guest_flags)
{
#ifdef AXIOM_ORBIS
    return ps4_msg_flags_to_kernel(guest_flags);
#else
    // Linux host: guest Linux values are already the host values, but strip
    // recvmmsg-only MSG_WAITFORONE before calling send/recv single-message
    // entry points (the callers handle it themselves).
    return guest_flags & ~AX_MSG_WAITFORONE;
#endif
}

int msg_flags_to_guest(int host_flags)
{
#ifdef AXIOM_ORBIS
    return ps4_msg_flags_to_guest(host_flags);
#else
    return host_flags;
#endif
}

short ps4_poll_events_to_kernel(short g)
{
    short k = 0;
    if (g & AX_POLLIN) k |= 0x001;
    if (g & AX_POLLPRI) k |= 0x002;
    if (g & AX_POLLOUT) k |= 0x004;
    if (g & AX_POLLERR) k |= 0x008;
    if (g & AX_POLLHUP) k |= 0x010;
    if (g & AX_POLLNVAL) k |= 0x020;
    if (g & AX_POLLRDNORM) k |= 0x040;
    if (g & AX_POLLRDBAND) k |= 0x080;
    // FreeBSD's poll.h (ps4-kit overlay): POLLWRNORM is 0x004 (same as
    // POLLOUT) and POLLWRBAND is 0x100; PS4 has no POLLRDHUP/POLLMSG.
    if (g & AX_POLLWRNORM) k |= 0x004;
    if (g & AX_POLLWRBAND) k |= 0x100;
    return k;
}

short ps4_poll_events_to_guest(short k, short requested)
{
    short g = 0;
    if (k & 0x001) g |= AX_POLLIN;
    if (k & 0x002) g |= AX_POLLPRI;
    if (k & 0x004) {
        g |= AX_POLLOUT;
        if (requested & AX_POLLWRNORM) g |= AX_POLLWRNORM;
    }
    if (k & 0x008) g |= AX_POLLERR;
    if (k & 0x010) {
        g |= AX_POLLHUP;
        if (requested & AX_POLLRDHUP) g |= AX_POLLRDHUP;
    }
    if (k & 0x020) g |= AX_POLLNVAL;
    if (k & 0x040) {
        g |= AX_POLLRDNORM;
        if (requested & AX_POLLIN) g |= AX_POLLIN;
    }
    if (k & 0x080) {
        g |= AX_POLLRDBAND;
        if (requested & AX_POLLPRI) g |= AX_POLLPRI;
    }
    if (k & 0x100) {
        g |= AX_POLLWRBAND;
        if (requested & AX_POLLOUT) g |= AX_POLLOUT;
    }
    return g;
}

short poll_events_to_host(short guest_events)
{
#ifdef AXIOM_ORBIS
    return ps4_poll_events_to_kernel(guest_events);
#else
    return guest_events;
#endif
}

short poll_events_to_guest(short host_revents, short guest_requested)
{
#ifdef AXIOM_ORBIS
    return ps4_poll_events_to_guest(host_revents, guest_requested);
#else
    (void)guest_requested;
    return host_revents;
#endif
}

// ======================================================================
// addrinfo
// ======================================================================
bionic::AddrInfo *addrinfo_to_guest(const struct addrinfo *in)
{
    if (!in) return nullptr;
    bionic::AddrInfo *head = nullptr;
    bionic::AddrInfo **tail = &head;
    for (const axiom_host_addrinfo *p = in; p; p = p->ai_next) {
        bionic::AddrInfo *n = (bionic::AddrInfo *)calloc(1, sizeof(*n));
        if (!n) break;
        n->ai_flags = p->ai_flags;
        n->ai_family = p->ai_family;
        n->ai_socktype = p->ai_socktype;
        n->ai_protocol = p->ai_protocol;
        n->ai_addrlen = (uint32_t)p->ai_addrlen;
        if (p->ai_addr && p->ai_addrlen) {
            n->ai_addr = (struct sockaddr *)malloc(p->ai_addrlen);
            if (n->ai_addr) memcpy(n->ai_addr, p->ai_addr, p->ai_addrlen);
        }
        if (p->ai_canonname) {
            size_t len = strlen(p->ai_canonname) + 1;
            n->ai_canonname = (char *)malloc(len);
            if (n->ai_canonname) memcpy(n->ai_canonname, p->ai_canonname, len);
        }
        *tail = n;
        tail = &n->ai_next;
    }
    return head;
}

void free_guest_addrinfo(bionic::AddrInfo *p)
{
    while (p) {
        bionic::AddrInfo *next = p->ai_next;
        free(p->ai_addr);
        free(p->ai_canonname);
        free(p);
        p = next;
    }
}

}  // namespace detail
}  // namespace shim
}  // namespace axiom
