// Axiom - shared internals for the Bionic shim implementation.
#ifndef AXIOM_SHIMS_INTERNAL_H
#define AXIOM_SHIMS_INTERNAL_H

#include <errno.h>
#include <netdb.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#include "bionic_abi.h"
#include "shim.h"

// Host libc types, aliased because the guest has same-named Bionic types.
typedef struct stat axiom_host_stat;
typedef struct statvfs axiom_host_statvfs;
typedef struct sigaction axiom_host_sigaction;
#if defined(AXIOM_ORBIS)
// Orbis libkernel's stack_t is FreeBSD-derived (sp@0, size@8, flags@16),
// while OpenOrbis's <signal.h> declares the musl/glibc order (flags@8,
// size@16). Use the runtime layout explicitly for sigaltstack calls.
struct axiom_host_stack_t {
    void *ss_sp;
    size_t ss_size;
    int ss_flags;
    int ss_align;
};
#else
typedef stack_t axiom_host_stack_t;
#endif
typedef struct addrinfo axiom_host_addrinfo;

// Function pointers are stored as void* in the registry (x86_64 SysV: both
// are plain addresses).  Keep the cast explicit and in one place.
#define AXIOM_FN(fn) (reinterpret_cast<void *>(reinterpret_cast<uintptr_t>(fn)))
#define AXIOM_SHIM(name, fn) {name, AXIOM_FN(fn)}
#define AXIOM_DATA(name) {#name, reinterpret_cast<void *>(&name)}

namespace axiom {
namespace shim {
namespace detail {

void logf(const char *fmt, ...);
// Log a one-time diagnostic for an unimplemented/deferred shim. Returns true
// only for the first call with this key; false means it was already logged.
bool log_once(const char *key);

// Guest-visible thread id used in shim log prefixes and thread_init logs.
long current_tid();

// ---- guest cwd / paths -----------------------------------------------
// Orbis libc's getcwd/readlink are always-failing stubs, so the guest's
// working directory is maintained here and every shim that takes a path
// resolves relative paths against it before calling the host.
constexpr size_t kPathMax = 4096;
bool resolve_path(const char *path, char *out, size_t cap);
bool realpath_guest(const char *path, char *out, size_t cap);
void record_fd_path(int fd, const char *path);
void forget_fd_path(int fd);

// ---- errno -------------------------------------------------------------
int *guest_errno();
int errno_to_guest(int host_errno);
int errno_to_host(int guest_errno);
int signal_to_host(int guest);
int signal_to_guest(int host);
void capture_errno();  // guest_errno() = errno_to_guest(errno)

// ---- FILE* -------------------------------------------------------------
extern unsigned char g_sF[bionic::kFileSize * bionic::kFileCount];
FILE *file_to_host(FILE *f);
FILE *file_from_host(FILE *f);  // inverse for host FILE* that came from __sF

// ---- structure conversion ---------------------------------------------
void stat_to_guest(const axiom_host_stat &in, bionic::Stat *out);
// PS4 kernel stats use the FreeBSD amd64 pre-ino64 120-byte layout, which
// disagrees with OpenOrbis's struct stat declaration.  Translate the raw
// bytes by offset (the same approach as orbis-compat's orbis_stat.cpp).
void raw_stat_to_guest(const void *raw, bionic::Stat *out);
void statvfs_to_guest(const axiom_host_statvfs &in, bionic::StatVfs *out);
void sigaction_to_host(const bionic::SigAction *in, axiom_host_sigaction *out);
void sigaction_to_guest(const axiom_host_sigaction &in, bionic::SigAction *out);
void stack_to_host(const bionic::Stack *in, axiom_host_stack_t *out);
void stack_to_guest(const axiom_host_stack_t &in, bionic::Stack *out);

// guest sigset_t is a single 64-bit mask
uint64_t sigset_to_host_mask(uint64_t guest);
uint64_t sigset_from_host_mask(const void *host_set);

// bionic clock ids -> host clock ids (returns -1 when unknown)
int clock_to_host(int guest_clock);

// guest open(2) flags -> host flags
int open_flags_to_host(int guest_flags);
// guest fcntl command -> host command; *needs_arg tells the caller whether
// the third argument is an integer or a pointer.
int fcntl_cmd_to_host(int guest_cmd);

// guest socket constants
int socket_family_to_host(int guest_family);
int socket_type_to_host(int guest_type);
int socket_level_to_host(int guest_level);
int socket_optname_to_host(int guest_level, int guest_opt);

// ---- DNS resolver backend (net_shims.cpp) ------------------------------
// Resolve a hostname to an IPv4 address in network byte order. Returns 0 on
// success or a guest AX_EAI_* error.  Host tests replace the default backend
// (host getaddrinfo on host builds, libSceNet's resolver on Orbis) to stay
// deterministic and offline; clearing the cache isolates negative-cache tests.
using DnsResolverFn = int (*)(const char *name, uint32_t *addr_net);
void set_dns_resolver_backend(DnsResolverFn fn);
void dns_cache_clear_for_tests();

// Fill the guest addrinfo list.  Returns the guest head (allocated with the
// shim allocator so freeaddrinfo_guest can release it).
struct HostAddrInfo;
bionic::AddrInfo *addrinfo_to_guest(const axiom_host_addrinfo *in);
void free_guest_addrinfo(bionic::AddrInfo *p);

// ---- eventfd emulation hooks (linux_shims.cpp) -------------------------
// Return true when fd is an emulated eventfd and *out holds the result.
bool eventfd_read(int fd, void *buf, size_t n, ssize_t *out);
bool eventfd_write(int fd, const void *buf, size_t n, ssize_t *out);
void eventfd_close(int fd);

// ---- futex syscall (futex_shims.cpp) -----------------------------------
// syscall(202): uaddr, op, val, timeout, uaddr2, val3.  Six raw syscall
// arguments are read as longs by libc_shims.cpp.  Returns the Linux syscall
// result (>=0 success, -1 with guest errno set).
long futex_syscall(long uaddr, long op, long val, long timeout, long uaddr2,
                   long val3);
// Number of waiters currently queued (not yet marked woken) on uaddr.
size_t futex_waiter_count(uintptr_t uaddr);

}  // namespace detail
}  // namespace shim
}  // namespace axiom

// ---- module tables (one per shim translation unit) ----------------------
namespace axiom {
namespace shim {
const Symbol *runtime_symbols();
size_t runtime_symbol_count();
const Symbol *libc_symbols();
size_t libc_symbol_count();
const Symbol *stdio_symbols();
size_t stdio_symbol_count();
const Symbol *pthread_symbols();
size_t pthread_symbol_count();
const Symbol *dl_symbols();
size_t dl_symbol_count();
const Symbol *math_symbols();
size_t math_symbol_count();
const Symbol *android_symbols();
size_t android_symbol_count();
const Symbol *media_symbols();
size_t media_symbol_count();
const Symbol *gles_symbols();
size_t gles_symbol_count();
const Symbol *setjmp_symbols();
const Symbol *linux_symbols();
const Symbol *net_symbols();
size_t setjmp_symbol_count();
size_t linux_symbol_count();
size_t net_symbol_count();
}  // namespace shim
}  // namespace axiom

#endif  // AXIOM_SHIMS_INTERNAL_H
