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

// guest open(2) flags -> host flags and the inverse for F_GETFL
int open_flags_to_host(int guest_flags);
int open_flags_to_guest(int host_flags);
// Translate the third argument of fcntl(F_SETFL). F_SETFL changes file
// status flags only: strip the immutable access-mode bits (and open-only
// flags) that the FreeBSD-shaped PS4 kernel rejects with EACCES.
int fcntl_setfl_arg_to_host(int guest_flags);
// guest fcntl command -> host command; *needs_arg tells the caller whether
// the third argument is an integer or a pointer.
int fcntl_cmd_to_host(int guest_cmd);

// guest socket constants
int socket_family_to_host(int guest_family);
int socket_type_to_host(int guest_type);
int socket_level_to_host(int guest_level);
// Returns the host option number, or -1 when the option is not mapped for
// this host (AXIOM_ORBIS refuses unverified IP/TCP/IPv6 option numbers).
int socket_optname_to_host(int guest_level, int guest_opt);
// Pure PS4/FreeBSD kernel mappings used by the shims and host tests.
int ps4_socket_optname_to_kernel(int guest_level, int guest_opt);

// guest MSG_* flag translation.  On Linux/Android host the values agree; on
// Orbis the kernel is FreeBSD-shaped while the guest/headers are Linux.
int ps4_msg_flags_to_kernel(int guest_flags);
int ps4_msg_flags_to_guest(int kernel_flags);
int msg_flags_to_host(int guest_flags);
int msg_flags_to_guest(int host_flags);

// guest poll(2) event bit translation (Linux -> FreeBSD/PS4 and back).
short ps4_poll_events_to_kernel(short guest_events);
short ps4_poll_events_to_guest(short kernel_revents, short guest_requested);
short poll_events_to_host(short guest_events);
short poll_events_to_guest(short host_revents, short guest_requested);

// guest/Bionic <-> PS4 kernel cmsg control-message buffers.  Guest cmsghdr
// is 16 bytes (size_t cmsg_len@0, level@8, type@12, payload@16, 8-byte
// aligned) while the PS4 kernel is FreeBSD-shaped (uint32 cmsg_len@0,
// level@4, type@8, payload@16, same CMSG_LEN/alignment).  Levels/types are
// also translated (SOL_SOCKET 1 <-> 0xffff, SO_TIMESTAMP 29 <-> 0x400).
// Return the converted length, or -1 for a malformed/unsupported message.
ssize_t guest_cmsgs_to_kernel(const void *src, size_t srclen,
                              void *dst, size_t dstcap);
ssize_t kernel_cmsgs_to_guest(const void *src, size_t srclen,
                              void *dst, size_t dstcap, bool *truncated);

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

// ---- network helpers shared with libc_shims.cpp -------------------------
// Route fortified __sendto_chk through the translated sendto implementation
// (address conversion, MSG translation and guest errno capture).
ssize_t sendto_guest(int fd, const void *buf, size_t n, int flags,
                     const struct sockaddr *addr, socklen_t len);
// TLS record observability for sockets reached through read()/write().
void net_tls_observe_out(int fd, const void *buf, size_t n);
void net_tls_observe_in(int fd, const void *buf, size_t n);

// ---- per-fd non-blocking socket state (net_shims.cpp) -------------------
// The PS4 kernel rejects fcntl(F_SETFL) on sockets with EACCES.  Track the
// guest-requested non-blocking state per socket fd, try the kernel methods
// (stripped F_SETFL, then FreeBSD FIONBIO), and fall back to shadow state
// with MSG_DONTWAIT on every I/O call when both are refused.
void net_register_socket(int fd);
void net_forget_fd(int fd);
bool net_is_socket(int fd);
bool net_is_nonblock(int fd);
void net_note_nonblock(int fd, bool on);
int net_effective_msg_flags(int fd, int guest_flags);
// Returns 0 on success and sets *method to "fcntl", "fionbio" or "shadow".
// On failure returns -1 with guest errno set and *method="none".
int net_set_nonblock_fd(int fd, bool on, const char **method,
                        int *fallback_guest_errno);
// Returns 1 when a background non-stream/nonblocking connect has completed
// with a pending result for getsockopt(SO_ERROR); 0 otherwise.
int net_async_connect_poll_state(int fd, int *guest_error);
// Returns true while a background non-blocking connect is still running.
bool net_async_connect_pending(int fd);
// Waits up to timeout_ms for a pending background connect to publish its
// result (poll uses this to avoid returning readiness before SO_ERROR state).
void net_async_connect_wait_pending(int fd, int timeout_ms);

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
