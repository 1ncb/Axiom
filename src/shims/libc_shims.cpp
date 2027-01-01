// Axiom - Bionic libc shims (Phase 2, batch 1).
//
// Three kinds of entry live here:
//   * direct ABI-identical mappings (string/memory, most of stdlib and time),
//   * translation wrappers (struct stat/dirent, open flags, fcntl commands,
//     clock ids, signal numbers, errno),
//   * deliberate, logging deferrals for things Phase 5 owns (terminal
//     attributes, socket address translation) or that must never run on the
//     console (fork/exec/system).
#include "internal.h"

#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <getopt.h>
#include <langinfo.h>
#include <locale.h>
#include <malloc.h>
#include <math.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <setjmp.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <type_traits>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>
#include <pthread.h>
#include <wchar.h>
#include <wctype.h>

#if defined(AXIOM_ORBIS)
#include <sys/statfs.h>
// The OpenOrbis dirent.h defines d_fileno as a macro for d_ino, but the
// structure member is the real d_fileno; drop the broken alias locally.
#undef d_fileno
#endif

extern "C" char **environ;

#ifdef AXIOM_ORBIS
// libkernel exports.  sceKernelStat/_fstat are chosen because the hardware
// and unemups4 both bind them (unlike sceKernelFstat).  They write raw
// FreeBSD stat bytes, not OpenOrbis's declared struct stat.
extern "C" int sceKernelStat(const char *path, void *out);
extern "C" int _fstat(int fd, void *out);
extern "C" int sceKernelFutimes(int fd, const void *times);
#endif

namespace axiom {
namespace shim {

// ======================================================================
// Guest working directory and path resolution
// ======================================================================
// Orbis libc's getcwd/readlink are stubs that always fail (and Axiom maps
// host calls such as chdir/stat/open onto libkernel exports), so the guest
// cwd cannot come from the host kernel directory state.  Keep it here and
// resolve every relative path shim-side before calling the host.
namespace detail {
#ifdef AXIOM_ORBIS
void set_guest_errno_from_sce(int rc)
{
    uint32_t u = (uint32_t)rc;
    if ((u & 0xffff0000u) == 0x80020000u) {
        *guest_errno() = errno_to_guest((int)(u & 0xffffu));
        return;
    }
    // libkernel POSIX entry points return -1 (or sometimes -errno) with
    // errno set; accept that too so _fstat/sceKernelFutimes both work.
    if (errno > 0) {
        *guest_errno() = errno_to_guest(errno);
        return;
    }
    int neg = -(int)rc;
    if (neg > 1 && neg < 0x10000) {
        *guest_errno() = errno_to_guest(neg);
        return;
    }
    *guest_errno() = AX_EIO;
}
#endif

int stat_path(const char *resolved, bionic::Stat *out)
{
    if (!resolved || !out) {
        *guest_errno() = AX_EFAULT;
        return -1;
    }
#ifdef AXIOM_ORBIS
    unsigned char raw[256] = {};
    errno = 0;
    int rc = sceKernelStat(resolved, raw);
    if (rc != 0) {
        set_guest_errno_from_sce(rc);
        return -1;
    }
    raw_stat_to_guest(raw, out);
    return 0;
#else
    axiom_host_stat st;
    if (::stat(resolved, &st) != 0) {
        capture_errno();
        return -1;
    }
    stat_to_guest(st, out);
    return 0;
#endif
}

int lstat_path(const char *resolved, bionic::Stat *out)
{
    if (!resolved || !out) {
        *guest_errno() = AX_EFAULT;
        return -1;
    }
#ifdef AXIOM_ORBIS
    // PS4 filesystems carry no symlinks, and OpenOrbis libc.a's lstat is a
    // dead fstatat stub (ENOSYS).  Follow the path's stat instead.
    return stat_path(resolved, out);
#else
    axiom_host_stat st;
    errno = 0;
    if (::lstat(resolved, &st) != 0) {
        if (errno != ENOSYS) {
            capture_errno();
            return -1;
        }
        // Model the console: when lstat is an ENOSYS stub, stat answers for
        // ordinary files/directories.
        if (::stat(resolved, &st) != 0) {
            capture_errno();
            return -1;
        }
    }
    stat_to_guest(st, out);
    return 0;
#endif
}

int fstat_fd(int fd, bionic::Stat *out)
{
    if (!out) {
        *guest_errno() = AX_EFAULT;
        return -1;
    }
#ifdef AXIOM_ORBIS
    unsigned char raw[256] = {};
    errno = 0;
    int rc = _fstat(fd, raw);
    if (rc != 0) {
        set_guest_errno_from_sce(rc);
        return -1;
    }
    raw_stat_to_guest(raw, out);
    return 0;
#else
    axiom_host_stat st;
    if (::fstat(fd, &st) != 0) {
        capture_errno();
        return -1;
    }
    stat_to_guest(st, out);
    return 0;
#endif
}

ssize_t readlink_path(const char *resolved, char *buf, size_t bufsiz)
{
    if (!resolved || !buf) {
        *guest_errno() = AX_EFAULT;
        return -1;
    }
    errno = 0;
    ssize_t r = ::readlink(resolved, buf, bufsiz);
    if (r >= 0) return r;
    int e = errno;
    if (e == ENOSYS) {
        // Console libc.a's readlink is an always-fail ENOSYS stub and there
        // are no symlinks.  Report EINVAL for an existing non-symlink and the
        // stat error for a missing path instead of leaking host ENOSYS.
        bionic::Stat st;
        if (lstat_path(resolved, &st) != 0) return -1;
        *guest_errno() = AX_EINVAL;
        return -1;
    }
    *guest_errno() = errno_to_guest(e);
    return -1;
}

namespace {

pthread_mutex_t g_cwd_lock = PTHREAD_MUTEX_INITIALIZER;
char g_cwd[kPathMax];
bool g_cwd_ready = false;

struct FdPathEntry {
    bool used;
    int fd;
    char path[kPathMax];
};
FdPathEntry g_fd_paths[64];
pthread_mutex_t g_fd_path_lock = PTHREAD_MUTEX_INITIALIZER;

#ifdef AXIOM_ORBIS
bool is_dir_writable(const char *path)
{
    bionic::Stat st;
    if (stat_path(path, &st) != 0) return false;
    if ((st.st_mode & AX_S_IFMT) != AX_S_IFDIR) return false;
    return ::access(path, W_OK) == 0;
}
#endif

void init_cwd_locked()
{
    if (g_cwd_ready) return;
    g_cwd_ready = true;
    g_cwd[0] = '/';
    g_cwd[1] = '\0';
#ifdef AXIOM_ORBIS
    static const char *const kCandidates[] = {
        "/data/axiom/files", "/data/axiom/cache", "/data/axiom"};
    for (size_t i = 0; i < sizeof(kCandidates) / sizeof(kCandidates[0]); ++i) {
        if (is_dir_writable(kCandidates[i])) {
            snprintf(g_cwd, sizeof(g_cwd), "%s", kCandidates[i]);
            return;
        }
    }
#endif
    // Development host fallback (and last resort on console): the host
    // getcwd works on Linux/Android hosts.  Under AXIOM_ORBIS it is a stub,
    // so if no /data/axiom directory exists we keep "/".
#ifndef AXIOM_ORBIS
    char host_cwd[kPathMax];
    if (::getcwd(host_cwd, sizeof(host_cwd)) != nullptr) {
        snprintf(g_cwd, sizeof(g_cwd), "%s", host_cwd);
    }
#endif
}

bool make_absolute(const char *path, char *out, size_t cap)
{
    if (!path) {
        *guest_errno() = AX_EFAULT;
        return false;
    }
    if (!*path) {
        *guest_errno() = AX_ENOENT;
        return false;
    }
    if (path[0] == '/') {
        size_t len = strlen(path);
        if (len + 1 > cap) {
            *guest_errno() = AX_ENAMETOOLONG;
            return false;
        }
        memcpy(out, path, len + 1);
        return true;
    }
    char cwd[kPathMax];
    pthread_mutex_lock(&g_cwd_lock);
    init_cwd_locked();
    memcpy(cwd, g_cwd, sizeof(cwd));
    pthread_mutex_unlock(&g_cwd_lock);
    int n = snprintf(out, cap, "%s%s%s", cwd,
                     (cwd[0] == '/' && cwd[1] == '\0') ? "" : "/", path);
    if (n < 0 || (size_t)n >= cap) {
        *guest_errno() = AX_ENAMETOOLONG;
        return false;
    }
    return true;
}

}  // namespace

bool resolve_path(const char *path, char *out, size_t cap)
{
    return make_absolute(path, out, cap);
}

bool copy_cwd(char *out, size_t cap)
{
    pthread_mutex_lock(&g_cwd_lock);
    init_cwd_locked();
    size_t len = strlen(g_cwd);
    if (len + 1 > cap) {
        pthread_mutex_unlock(&g_cwd_lock);
        *guest_errno() = AX_ENAMETOOLONG;
        return false;
    }
    memcpy(out, g_cwd, len + 1);
    pthread_mutex_unlock(&g_cwd_lock);
    return true;
}

bool realpath_guest(const char *path, char *out, size_t cap)
{
    if (!path) {
        *guest_errno() = AX_EFAULT;
        return false;
    }
    if (!*path) {
        *guest_errno() = AX_ENOENT;
        return false;
    }
    char work[kPathMax];
    if (!make_absolute(path, work, sizeof(work))) return false;
    bool trailing_slash = work[strlen(work) - 1] == '/';

    char resolved[kPathMax];
    resolved[0] = '/';
    resolved[1] = '\0';
    size_t rlen = 1;
    unsigned links = 0;

    for (;;) {
        const char *p = work;
        bool restart = false;
        while (*p) {
            while (*p == '/') ++p;
            if (!*p) break;
            const char *start = p;
            while (*p && *p != '/') ++p;
            size_t clen = (size_t)(p - start);
            if (clen == 1 && start[0] == '.') continue;
            if (clen == 2 && start[0] == '.' && start[1] == '.') {
                if (rlen > 1) {
                    size_t i = rlen - 1;
                    while (i > 0 && resolved[i] != '/') --i;
                    rlen = i == 0 ? 1 : i;
                    resolved[rlen] = '\0';
                }
                continue;
            }
            char candidate[kPathMax];
            int n = snprintf(candidate, sizeof(candidate), "%s%s%.*s",
                             resolved, rlen == 1 ? "" : "/", (int)clen,
                             start);
            if (n < 0 || (size_t)n >= sizeof(candidate)) {
                *guest_errno() = AX_ENAMETOOLONG;
                return false;
            }
            bionic::Stat gst;
            if (lstat_path(candidate, &gst) != 0) return false;
            if ((gst.st_mode & AX_S_IFMT) == AX_S_IFLNK) {
                char target[kPathMax];
                ssize_t tl =
                    readlink_path(candidate, target, sizeof(target) - 1);
                if (tl >= 0) {
                    if (++links > 40) {
                        *guest_errno() = AX_ELOOP;
                        return false;
                    }
                    target[tl] = '\0';
                    char next[kPathMax];
                    if (target[0] == '/') {
                        resolved[0] = '/';
                        resolved[1] = '\0';
                        rlen = 1;
                    }
                    int nn = snprintf(next, sizeof(next), "%s%s", target, p);
                    if (nn < 0 || (size_t)nn >= sizeof(next)) {
                        *guest_errno() = AX_ENAMETOOLONG;
                        return false;
                    }
                    memcpy(work, next, (size_t)nn + 1);
                    restart = true;
                    break;
                }
                // Host readlink is an ENOSYS stub: treat the entry as a
                // non-symlink/unavailable and keep resolving the path.
                if (*guest_errno() != AX_EINVAL) return false;
            }
            if (rlen == 1) {
                n = snprintf(resolved + 1, sizeof(resolved) - 1, "%.*s",
                             (int)clen, start);
                if (n < 0 || (size_t)n >= sizeof(resolved) - 1) {
                    *guest_errno() = AX_ENAMETOOLONG;
                    return false;
                }
                rlen = 1 + (size_t)n;
            } else {
                n = snprintf(resolved + rlen, sizeof(resolved) - rlen,
                             "/%.*s", (int)clen, start);
                if (n < 0 || (size_t)n >= sizeof(resolved) - rlen) {
                    *guest_errno() = AX_ENAMETOOLONG;
                    return false;
                }
                rlen += (size_t)n;
            }
        }
        if (!restart) break;
    }

    bionic::Stat final_st;
    if (stat_path(resolved, &final_st) != 0) return false;
    if (trailing_slash &&
        (final_st.st_mode & AX_S_IFMT) != AX_S_IFDIR) {
        *guest_errno() = AX_ENOTDIR;
        return false;
    }
    size_t len = strlen(resolved);
    if (len + 1 > cap) {
        *guest_errno() = AX_ENAMETOOLONG;
        return false;
    }
    memcpy(out, resolved, len + 1);
    return true;
}

int set_cwd_from_path(const char *path)
{
    char canon[kPathMax];
    if (!realpath_guest(path, canon, sizeof(canon))) return -1;
    bionic::Stat st;
    if (stat_path(canon, &st) != 0) return -1;
    if ((st.st_mode & AX_S_IFMT) != AX_S_IFDIR) {
        *guest_errno() = AX_ENOTDIR;
        return -1;
    }
    if (::access(canon, X_OK) != 0) {
        capture_errno();
        return -1;
    }
    pthread_mutex_lock(&g_cwd_lock);
    snprintf(g_cwd, sizeof(g_cwd), "%s", canon);
    g_cwd_ready = true;
    pthread_mutex_unlock(&g_cwd_lock);
    return 0;
}

void record_fd_path(int fd, const char *path)
{
    if (fd < 0 || !path) return;
    pthread_mutex_lock(&g_fd_path_lock);
    int slot = -1;
    for (size_t i = 0; i < sizeof(g_fd_paths) / sizeof(g_fd_paths[0]); ++i) {
        if (g_fd_paths[i].used && g_fd_paths[i].fd == fd) {
            slot = (int)i;
            break;
        }
        if (!g_fd_paths[i].used && slot < 0) slot = (int)i;
    }
    if (slot >= 0) {
        g_fd_paths[slot].used = true;
        g_fd_paths[slot].fd = fd;
        snprintf(g_fd_paths[slot].path, sizeof(g_fd_paths[slot].path), "%s",
                 path);
    }
    pthread_mutex_unlock(&g_fd_path_lock);
}

void forget_fd_path(int fd)
{
    if (fd < 0) return;
    pthread_mutex_lock(&g_fd_path_lock);
    for (size_t i = 0; i < sizeof(g_fd_paths) / sizeof(g_fd_paths[0]); ++i) {
        if (g_fd_paths[i].used && g_fd_paths[i].fd == fd) {
            g_fd_paths[i].used = false;
            break;
        }
    }
    pthread_mutex_unlock(&g_fd_path_lock);
}

bool lookup_fd_path(int fd, char *out, size_t cap)
{
    bool found = false;
    pthread_mutex_lock(&g_fd_path_lock);
    for (size_t i = 0; i < sizeof(g_fd_paths) / sizeof(g_fd_paths[0]); ++i) {
        if (g_fd_paths[i].used && g_fd_paths[i].fd == fd) {
            size_t len = strlen(g_fd_paths[i].path);
            if (len + 1 <= cap) {
                memcpy(out, g_fd_paths[i].path, len + 1);
                found = true;
            }
            break;
        }
    }
    pthread_mutex_unlock(&g_fd_path_lock);
    return found;
}

}  // namespace detail

namespace {

// ======================================================================
// Fortify (_FORTIFY_SOURCE) entry points
// ======================================================================
[[noreturn]] void chk_fail(const char *fn)
{
    detail::logf("FATAL: %s buffer overflow detected", fn);
    abort();
}

void *axiom_memcpy_chk(void *dst, const void *src, size_t n, size_t dstlen)
{
    if (n > dstlen) chk_fail("__memcpy_chk");
    return memcpy(dst, src, n);
}
void *axiom_memmove_chk(void *dst, const void *src, size_t n, size_t dstlen)
{
    if (n > dstlen) chk_fail("__memmove_chk");
    return memmove(dst, src, n);
}
void *axiom_memset_chk(void *dst, int c, size_t n, size_t dstlen)
{
    if (n > dstlen) chk_fail("__memset_chk");
    return memset(dst, c, n);
}
size_t axiom_strlen_chk(const char *s, size_t maxlen)
{
    size_t n = strnlen(s, maxlen);
    if (n == maxlen && s[n]) chk_fail("__strlen_chk");
    return n;
}
char *axiom_strcpy_chk(char *dst, const char *src, size_t dstlen)
{
    if (strlen(src) + 1 > dstlen) chk_fail("__strcpy_chk");
    return strcpy(dst, src);
}
char *axiom_strcat_chk(char *dst, const char *src, size_t dstlen)
{
    if (strlen(dst) + strlen(src) + 1 > dstlen) chk_fail("__strcat_chk");
    return strcat(dst, src);
}
char *axiom_strncpy_chk(char *dst, const char *src, size_t n, size_t dstlen)
{
    if (n > dstlen) chk_fail("__strncpy_chk");
    return strncpy(dst, src, n);
}
char *axiom_strncpy_chk2(char *dst, const char *src, size_t n, size_t dstlen,
                         size_t srclen)
{
    (void)srclen;
    return axiom_strncpy_chk(dst, src, n, dstlen);
}
char *axiom_strchr_chk(const char *s, int c, size_t slen)
{
    const char *r = (const char *)memchr(s, c, slen);
    return (char *)r;
}
ssize_t axiom_read_chk(int fd, void *buf, size_t n, size_t buflen)
{
    if (n > buflen) chk_fail("__read_chk");
    ssize_t r = read(fd, buf, n);
    if (r < 0) detail::capture_errno();
    return r;
}
ssize_t axiom_write_chk(int fd, const void *buf, size_t n, size_t buflen)
{
    if (n > buflen) chk_fail("__write_chk");
    ssize_t r = write(fd, buf, n);
    if (r < 0) detail::capture_errno();
    return r;
}
ssize_t axiom_pread_chk(int fd, void *buf, size_t n, off_t off, size_t buflen)
{
    if (n > buflen) chk_fail("__pread_chk");
    ssize_t r = pread(fd, buf, n, off);
    if (r < 0) detail::capture_errno();
    return r;
}
ssize_t axiom_readlink_chk(const char *path, char *buf, size_t n, size_t buflen)
{
    if (n > buflen) chk_fail("__readlink_chk");
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
    return detail::readlink_path(resolved, buf, n);
}
ssize_t axiom_sendto_chk(int fd, const void *buf, size_t n, int flags,
                         const struct sockaddr *addr, socklen_t alen,
                         size_t buflen)
{
    if (n > buflen) chk_fail("__sendto_chk");
    return detail::sendto_guest(fd, buf, n, flags, addr, alen);
}
void axiom_FD_SET_chk(int fd, fd_set *set, size_t setlen)
{
    if (fd < 0 || (size_t)fd >= setlen * 8) chk_fail("__FD_SET_chk");
    FD_SET(fd, set);
}
void axiom_FD_CLR_chk(int fd, fd_set *set, size_t setlen)
{
    if (fd < 0 || (size_t)fd >= setlen * 8) chk_fail("__FD_CLR_chk");
    FD_CLR(fd, set);
}
int axiom_FD_ISSET_chk(int fd, const fd_set *set, size_t setlen)
{
    if (fd < 0 || (size_t)fd >= setlen * 8) return 0;
    return FD_ISSET(fd, set);
}

// ======================================================================
// File descriptors, stat, dirent
// ======================================================================
int axiom_open(const char *path, int flags, ...)
{
    int mode = 0;
    if (flags & AX_O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
    int r = ::open(resolved, detail::open_flags_to_host(flags), mode);
    if (r < 0) {
        detail::capture_errno();
        return r;
    }
    detail::record_fd_path(r, resolved);
    return r;
}

int axiom_open_2(const char *path, int flags) { return axiom_open(path, flags, 0); }

int axiom_close(int fd)
{
    detail::eventfd_close(fd);
    int r = close(fd);
    detail::forget_fd_path(fd);
    detail::net_forget_fd(fd);
    if (r < 0) detail::capture_errno();
    return r;
}

ssize_t axiom_read(int fd, void *buf, size_t n)
{
    ssize_t emu;
    if (detail::eventfd_read(fd, buf, n, &emu)) return emu;
    ssize_t r;
    bool sock = detail::net_is_socket(fd);
    if (detail::net_is_nonblock(fd)) {
        int hflags = detail::msg_flags_to_host(AX_MSG_DONTWAIT);
        r = ::recv(fd, buf, n, hflags);
    } else {
        r = read(fd, buf, n);
    }
    if (r < 0) detail::capture_errno();
    if (r > 0 && sock) detail::net_tls_observe_in(fd, buf, (size_t)r);
    return r;
}
ssize_t axiom_write(int fd, const void *buf, size_t n)
{
    ssize_t emu;
    if (detail::eventfd_write(fd, buf, n, &emu)) return emu;
    ssize_t r;
    bool sock = detail::net_is_socket(fd);
    if (detail::net_is_nonblock(fd)) {
        int hflags = detail::msg_flags_to_host(AX_MSG_DONTWAIT);
        r = ::send(fd, buf, n, hflags);
    } else {
        r = write(fd, buf, n);
    }
    if (r < 0) detail::capture_errno();
    if (r > 0 && sock) detail::net_tls_observe_out(fd, buf, (size_t)r);
    return r;
}
ssize_t axiom_pread(int fd, void *buf, size_t n, off_t off)
{
    ssize_t r = pread(fd, buf, n, off);
    if (r < 0) detail::capture_errno();
    return r;
}
ssize_t axiom_pwrite(int fd, const void *buf, size_t n, off_t off)
{
    ssize_t r = pwrite(fd, buf, n, off);
    if (r < 0) detail::capture_errno();
    return r;
}
off_t axiom_lseek(int fd, off_t off, int whence)
{
    off_t r = lseek(fd, off, whence);
    if (r < 0) detail::capture_errno();
    return r;
}
int axiom_ftruncate(int fd, off_t len)
{
    int r = ftruncate(fd, len);
    if (r != 0) detail::capture_errno();
    return r;
}
// POSIX returns an error number directly and does not set errno.  OpenOrbis
// libc.a's posix_fallocate is an unconditional -1/ENOSYS stub, so translate
// its result into the guest error-number contract and log the limitation.
int axiom_posix_fallocate(int fd, off_t offset, off_t len)
{
    errno = 0;
    int r = ::posix_fallocate(fd, offset, len);
    if (r == 0) return 0;
    int e;
#ifdef AXIOM_ORBIS
    if (r == -1)
        e = errno ? errno : ENOSYS;
    else
        e = r;
    e = detail::errno_to_guest(e);
    if (e == AX_ENOSYS && detail::log_once("posix_fallocate"))
        detail::logf("posix_fallocate: OpenOrbis host is an ENOSYS stub; "
                     "guest call returns ENOSYS");
#else
    if (r > 0)
        e = detail::errno_to_guest(r);
    else
        e = detail::errno_to_guest(errno ? errno : EIO);
#endif
    return e;
}
int axiom_fsync(int fd)
{
    int r = fsync(fd);
    if (r != 0) detail::capture_errno();
    return r;
}
int axiom_fchmod(int fd, mode_t m)
{
    int r = fchmod(fd, m);
    if (r != 0) detail::capture_errno();
    return r;
}
int axiom_fchown(int fd, uid_t u, gid_t g)
{
    int r = fchown(fd, u, g);
    if (r != 0) {
        detail::capture_errno();
#ifdef AXIOM_ORBIS
        if (*detail::guest_errno() == AX_ENOSYS &&
            detail::log_once("fchown"))
            detail::logf("fchown: OpenOrbis host has only an ENOSYS stub; "
                         "guest chown/fchown fail");
#endif
    }
    return r;
}

int axiom_stat(const char *path, void *out)
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
    return detail::stat_path(resolved, (bionic::Stat *)out);
}
int axiom_lstat(const char *path, void *out)
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
    return detail::lstat_path(resolved, (bionic::Stat *)out);
}
int axiom_fstat(int fd, void *out)
{
    return detail::fstat_fd(fd, (bionic::Stat *)out);
}
int axiom_statvfs(const char *path, void *out)
{
    if (!out) {
        *detail::guest_errno() = AX_EFAULT;
        return -1;
    }
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
#ifdef AXIOM_ORBIS
    // OpenOrbis libc.a's statvfs calls statfs into a temporary and never
    // fills its output (and its struct statvfs layout is musl's).  Go to the
    // kernel through _fstatfs and translate the fields ourselves.
    int fd = ::open(resolved, O_RDONLY);
    if (fd < 0) {
        detail::capture_errno();
        return -1;
    }
    struct statfs sfs;
    memset(&sfs, 0, sizeof(sfs));
    errno = 0;
    int r = ::fstatfs(fd, &sfs);
    int saved = errno;
    ::close(fd);
    if (r != 0) {
        *detail::guest_errno() = detail::errno_to_guest(saved ? saved : EIO);
        return -1;
    }
    bionic::StatVfs *dst = (bionic::StatVfs *)out;
    memset(dst, 0, sizeof(*dst));
    dst->f_bsize = (uint64_t)sfs.f_bsize;
    dst->f_frsize = (uint64_t)sfs.f_bsize;
    dst->f_blocks = (uint64_t)sfs.f_blocks;
    dst->f_bfree = (uint64_t)sfs.f_bfree;
    dst->f_bavail = sfs.f_bavail > 0 ? (uint64_t)sfs.f_bavail : 0;
    dst->f_files = (uint64_t)sfs.f_files;
    dst->f_ffree = sfs.f_ffree > 0 ? (uint64_t)sfs.f_ffree : 0;
    dst->f_favail = dst->f_ffree;
    dst->f_fsid = (uint64_t)sfs.f_fsid;
    dst->f_flag = 0;
    dst->f_namemax = (uint64_t)sfs.f_namemax;
    return 0;
#else
    axiom_host_statvfs st;
    int r = ::statvfs(resolved, &st);
    if (r != 0) {
        detail::capture_errno();
        return r;
    }
    detail::statvfs_to_guest(st, (bionic::StatVfs *)out);
    return 0;
#endif
}

int axiom_fcntl(int fd, int cmd, ...)
{
    // Bionic/glibc declare fcntl variadic; callers omit the third argument for
    // pure getter commands.  Do not read a register that was never passed.
    long arg = 0;
    switch (cmd) {
    case AX_F_GETFD:
    case AX_F_GETFL:
    case AX_F_GETOWN:
    case AX_F_GETSIG:
    case AX_F_GETPIPE_SZ:
    case AX_F_GET_SEALS:
        break;
    default: {
        va_list ap;
        va_start(ap, cmd);
        arg = va_arg(ap, long);
        va_end(ap);
        break;
    }
    }
    long guest_arg = arg;

#if defined(F_DUPFD) && defined(F_SETFD)
    if (cmd == AX_F_DUPFD_CLOEXEC) {
        // OpenOrbis/libc headers expose Linux's F_DUPFD_CLOEXEC=1030 but the
        // PS4 kernel is FreeBSD-shaped; emulate it with F_DUPFD + FD_CLOEXEC.
        int r = ::fcntl(fd, F_DUPFD, arg);
        if (r < 0) {
            detail::capture_errno();
            int err = *detail::guest_errno();
            detail::logf("fcntl fd=%d cmd=%d arg=0x%lx result=-1 errno=%d",
                         fd, cmd, (unsigned long)guest_arg, err);
            return -1;
        }
        if (::fcntl(r, F_SETFD, FD_CLOEXEC) < 0) {
            int saved = errno;
            ::close(r);
            *detail::guest_errno() = detail::errno_to_guest(saved);
            detail::logf("fcntl fd=%d cmd=%d arg=0x%lx result=-1 errno=%d",
                         fd, cmd, (unsigned long)guest_arg,
                         *detail::guest_errno());
            return -1;
        }
        detail::logf("fcntl fd=%d cmd=%d arg=0x%lx result=%d errno=0",
                     fd, cmd, (unsigned long)guest_arg, r);
        return r;
    }
#endif
    int hcmd = detail::fcntl_cmd_to_host(cmd);
    if (hcmd < 0) {
        char key[64];
        snprintf(key, sizeof(key), "fcntl-cmd:%d", cmd);
        if (detail::log_once(key))
            detail::logf("fcntl: guest command %d not translated", cmd);
        *detail::guest_errno() = AX_EINVAL;
        detail::logf("fcntl fd=%d cmd=%d arg=0x%lx result=-1 errno=%d",
                     fd, cmd, (unsigned long)guest_arg, AX_EINVAL);
        return -1;
    }
#ifdef F_GETLK
    if (hcmd == F_GETLK || hcmd == F_SETLK || hcmd == F_SETLKW) {
        char key[64];
        snprintf(key, sizeof(key), "fcntl-lock:%d", cmd);
        if (detail::log_once(key))
            detail::logf("fcntl: file locks (guest cmd %d) deferred to Phase 5",
                         cmd);
        *detail::guest_errno() = AX_ENOSYS;
        detail::logf("fcntl fd=%d cmd=%d arg=0x%lx result=-1 errno=%d",
                     fd, cmd, (unsigned long)guest_arg, AX_ENOSYS);
        return -1;
    }
#endif
#ifdef F_SETFL
    if (hcmd == F_SETFL) {
        int harg = detail::fcntl_setfl_arg_to_host((int)guest_arg);
        bool want_nb = (guest_arg & AX_O_NONBLOCK) != 0;
        int r = ::fcntl(fd, F_SETFL, harg);
        if (r == 0) {
            if (detail::net_is_socket(fd)) detail::net_note_nonblock(fd, want_nb);
            detail::logf("fcntl fd=%d cmd=%d arg=0x%lx result=0 errno=0 "
                         "method=fcntl",
                         fd, cmd, (unsigned long)guest_arg);
            return 0;
        }
        int fcntl_host_errno = errno;
        const char *method = "none";
        int fallback = 0;
        int first_err = detail::errno_to_guest(fcntl_host_errno);
        if (detail::net_set_nonblock_fd(fd, want_nb, &method, &fallback) == 0) {
            detail::logf("fcntl fd=%d cmd=%d arg=0x%lx result=0 errno=0 "
                         "method=%s fcntl_errno=%d fallback_errno=%d",
                         fd, cmd, (unsigned long)guest_arg, method, first_err,
                         fallback);
            return 0;
        }
        int err = detail::errno_to_guest(fcntl_host_errno ? fcntl_host_errno
                                                           : errno);
        *detail::guest_errno() = err;
        detail::logf("fcntl fd=%d cmd=%d arg=0x%lx result=-1 errno=%d "
                     "method=%s fcntl_errno=%d fallback_errno=%d",
                     fd, cmd, (unsigned long)guest_arg, err, method,
                     first_err, fallback);
        return -1;
    }
#endif
    int r = ::fcntl(fd, hcmd, arg);
    if (r < 0) {
        detail::capture_errno();
        int err = *detail::guest_errno();
        detail::logf("fcntl fd=%d cmd=%d arg=0x%lx result=-1 errno=%d",
                     fd, cmd, (unsigned long)guest_arg, err);
        return -1;
    }
#ifdef F_GETFL
    if (hcmd == F_GETFL) {
        r = detail::open_flags_to_guest(r);
        bool sock = detail::net_is_socket(fd);
        if (sock) {
            if (detail::net_is_nonblock(fd))
                r |= AX_O_NONBLOCK;
            else
                r &= ~AX_O_NONBLOCK;
        }
        detail::logf("fcntl fd=%d cmd=%d arg=0x%lx result=%d errno=0 "
                     "method=%s",
                     fd, cmd, (unsigned long)guest_arg, r,
                     sock ? "socket-state" : "kernel");
        return r;
    }
#endif
    detail::logf("fcntl fd=%d cmd=%d arg=0x%lx result=%d errno=0",
                 fd, cmd, (unsigned long)guest_arg, r);
    return r;
}

int axiom_ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);

    // Roblox's guest Linux FIONBIO value is handled by the shared socket
    // non-blocking helper (F_SETFL -> FreeBSD FIONBIO -> shadow state), so
    // the PS4 kernel never sees the Linux request number.
    if (req == AX_FIONBIO) {
        if (!arg) {
            *detail::guest_errno() = AX_EFAULT;
            detail::logf("ioctl fd=%d req=0x%lx result=-1 errno=%d",
                         fd, req, AX_EFAULT);
            return -1;
        }
        int on = *(const int *)arg != 0;
        const char *method = "none";
        int fallback = 0;
        if (detail::net_set_nonblock_fd(fd, on, &method, &fallback) != 0) {
            detail::logf("ioctl fd=%d req=0x%lx result=-1 errno=%d method=%s",
                         fd, req, *detail::guest_errno(), method);
            return -1;
        }
        detail::logf("ioctl fd=%d req=0x%lx result=0 errno=0 method=%s "
                     "fallback_errno=%d",
                     fd, req, method, fallback);
        return 0;
    }

    constexpr unsigned long kSiocGifConf = 0x8912;
    constexpr unsigned long kSiocGifFlags = 0x8913;
    constexpr unsigned long kSiocGifAddr = 0x8915;
    int hreq = -1;
    if (req == AX_FIONREAD) {
#ifdef AXIOM_ORBIS
        // FreeBSD-derived request (ps4-kit's libc overlay / orbis-compat);
        // OpenOrbis's <sys/ioctl.h> only declares the Linux 0x541b value.
        hreq = 0x4004667f;
#elif defined(FIONREAD)
        hreq = FIONREAD;
#endif
    }
#ifndef AXIOM_ORBIS
#ifdef TIOCGWINSZ
    if (req == AX_TIOCGWINSZ) hreq = TIOCGWINSZ;
#endif
#ifdef TIOCSWINSZ
    if (req == AX_TIOCSWINSZ) hreq = TIOCSWINSZ;
#endif
    if (req == kSiocGifConf || req == kSiocGifFlags || req == kSiocGifAddr)
        hreq = (int)req;
#else
    if ((req == kSiocGifConf || req == kSiocGifFlags ||
         req == kSiocGifAddr) && hreq < 0) {
        char key[64];
        snprintf(key, sizeof(key), "ioctl-sioc-unsupported:0x%lx", req);
        if (detail::log_once(key))
            detail::logf("ioctl: request 0x%lx unsupported on Orbis", req);
        *detail::guest_errno() = AX_ENOTTY;
        detail::logf("ioctl fd=%d req=0x%lx result=-1 errno=%d",
                     fd, req, AX_ENOTTY);
        return -1;
    }
#endif
    if (hreq < 0) {
        char key[64];
        snprintf(key, sizeof(key), "ioctl-req:0x%lx", req);
        if (detail::log_once(key))
            detail::logf("ioctl: request 0x%lx deferred to Phase 5", req);
        *detail::guest_errno() = AX_ENOTTY;
        detail::logf("ioctl fd=%d req=0x%lx result=-1 errno=%d",
                     fd, req, AX_ENOTTY);
        return -1;
    }
    int r = ::ioctl(fd, hreq, arg);
    if (r < 0) {
        detail::capture_errno();
        detail::logf("ioctl fd=%d req=0x%lx result=-1 errno=%d",
                     fd, req, *detail::guest_errno());
        return -1;
    }
    detail::logf("ioctl fd=%d req=0x%lx result=%d errno=0", fd, req, r);
    return r;
}

ssize_t axiom_writev(int fd, const struct iovec *iov, int iovcnt)
{
    bool sock = detail::net_is_socket(fd);
    ssize_t r = ::writev(fd, iov, iovcnt);
    if (r < 0) detail::capture_errno();
    if (r > 0 && sock && iov && iovcnt > 0) {
        size_t left = (size_t)r;
        for (int i = 0; i < iovcnt && left > 0; ++i) {
            size_t take = iov[i].iov_len < left ? iov[i].iov_len : left;
            if (take && iov[i].iov_base)
                detail::net_tls_observe_out(fd, iov[i].iov_base, take);
            left -= take;
        }
    }
    return r;
}

int axiom_poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
    int saved_guest = *detail::guest_errno();
    int first_fd = (fds && nfds > 0) ? fds[0].fd : -1;
    struct PollLogState {
        bool in_timeout;
        uint64_t sig;
        size_t nfds;
        int fd0;
        int timeout;
        unsigned suppressed;
        unsigned long total_suppressed;
    };
    static thread_local PollLogState s_poll_log = {};
    constexpr unsigned kPollSummaryEvery = 32;
    auto flush_poll_summary = [&]() {
        if (s_poll_log.in_timeout && s_poll_log.suppressed) {
            detail::logf("poll-timeout-summary nfds=%zu fd0=%d timeout=%d "
                         "result=0 errno=0 suppressed=%u total=%lu",
                         s_poll_log.nfds, s_poll_log.fd0, s_poll_log.timeout,
                         s_poll_log.suppressed, s_poll_log.total_suppressed);
            s_poll_log.suppressed = 0;
        }
    };
    if (nfds > 0 && !fds) {
        flush_poll_summary();
        s_poll_log.in_timeout = false;
        s_poll_log.suppressed = 0;
        s_poll_log.total_suppressed = 0;
        *detail::guest_errno() = AX_EFAULT;
        detail::logf("poll nfds=%zu fd0=%d timeout=%d result=-1 errno=%d",
                     (size_t)nfds, first_fd, timeout, AX_EFAULT);
        return -1;
    }
    short stack_req[64];
    short *req = stack_req;
    if (nfds > 64) {
        req = (short *)malloc((size_t)nfds * sizeof(short));
        if (!req) {
            flush_poll_summary();
            s_poll_log.in_timeout = false;
            s_poll_log.suppressed = 0;
            s_poll_log.total_suppressed = 0;
            *detail::guest_errno() = AX_ENOMEM;
            detail::logf("poll nfds=%zu fd0=%d timeout=%d result=-1 errno=%d",
                         (size_t)nfds, first_fd, timeout, AX_ENOMEM);
            return -1;
        }
    }
    uint64_t sig = 1469598103934665603ULL;
    auto mix_sig = [&](uint64_t v) {
        sig ^= v;
        sig *= 1099511628211ULL;
    };
    mix_sig((uint64_t)nfds);
    for (nfds_t i = 0; i < nfds; ++i) {
        req[i] = fds[i].events;
        mix_sig((uint32_t)fds[i].fd);
        mix_sig((uint16_t)req[i]);
        fds[i].events = detail::poll_events_to_host(req[i]);
    }
    bool force_no_wait = false;
    for (nfds_t i = 0; i < nfds; ++i) {
        int async_err = 0;
        if (detail::net_async_connect_poll_state(fds[i].fd, &async_err)) {
            if (async_err ||
                (req[i] & (AX_POLLOUT | AX_POLLWRNORM)) != 0)
                force_no_wait = true;
        }
    }
    int poll_timeout = force_no_wait ? 0 : timeout;
    int r = ::poll(fds, nfds, poll_timeout);
    if (r < 0) {
        int saved = errno;
        for (nfds_t i = 0; i < nfds; ++i) fds[i].events = req[i];
        if (req != stack_req) free(req);
        flush_poll_summary();
        s_poll_log.in_timeout = false;
        s_poll_log.suppressed = 0;
        s_poll_log.total_suppressed = 0;
        int guest_err = detail::errno_to_guest(saved);
        *detail::guest_errno() = guest_err;
        detail::logf("poll nfds=%zu fd0=%d timeout=%d result=-1 errno=%d",
                     (size_t)nfds, first_fd, timeout, guest_err);
        return -1;
    }
    short kNbOut = detail::poll_events_to_host(AX_POLLOUT);
    short kNbErr = detail::poll_events_to_host(AX_POLLERR);
    int visible = 0;
    for (nfds_t i = 0; i < nfds; ++i) {
        short host_revents = fds[i].revents;
        int async_err = 0;
        bool async_ready =
            detail::net_async_connect_poll_state(fds[i].fd, &async_err);
        if (!async_ready && host_revents != 0 &&
            detail::net_async_connect_pending(fds[i].fd)) {
            // The kernel can report connect readiness a moment before the
            // background thread publishes its result.  Wait briefly so a
            // following getsockopt(SO_ERROR) sees the stored guest errno
            // instead of racing ahead of the state update.
            detail::net_async_connect_wait_pending(fds[i].fd, 50);
            async_ready =
                detail::net_async_connect_poll_state(fds[i].fd, &async_err);
            if (!async_ready && detail::net_async_connect_pending(fds[i].fd))
                host_revents = 0;
        }
        if (async_ready) {
            short extra = 0;
            if ((req[i] & (AX_POLLOUT | AX_POLLWRNORM)) != 0)
                extra |= kNbOut;
            if (async_err) extra |= kNbErr;
            host_revents |= extra;
        }
        fds[i].events = req[i];
        fds[i].revents =
            detail::poll_events_to_guest(host_revents, req[i]);
        if (fds[i].revents != 0) ++visible;
    }
    if (req != stack_req) free(req);
    r = visible;
    bool timeout_noevent = (r == 0);
    if (timeout_noevent && s_poll_log.in_timeout &&
        s_poll_log.sig == sig && s_poll_log.nfds == (size_t)nfds &&
        s_poll_log.fd0 == first_fd && s_poll_log.timeout == timeout) {
        s_poll_log.suppressed++;
        s_poll_log.total_suppressed++;
        if (s_poll_log.suppressed >= kPollSummaryEvery) {
            detail::logf("poll-timeout-summary nfds=%zu fd0=%d timeout=%d "
                         "result=0 errno=0 suppressed=%u total=%lu",
                         (size_t)nfds, first_fd, timeout,
                         s_poll_log.suppressed, s_poll_log.total_suppressed);
            s_poll_log.suppressed = 0;
        }
    } else {
        flush_poll_summary();
        if (timeout_noevent) {
            s_poll_log.in_timeout = true;
            s_poll_log.sig = sig;
            s_poll_log.nfds = (size_t)nfds;
            s_poll_log.fd0 = first_fd;
            s_poll_log.timeout = timeout;
            s_poll_log.suppressed = 0;
            s_poll_log.total_suppressed = 0;
        } else {
            s_poll_log.in_timeout = false;
            s_poll_log.suppressed = 0;
            s_poll_log.total_suppressed = 0;
        }
        detail::logf("poll nfds=%zu fd0=%d timeout=%d result=%d errno=0",
                     (size_t)nfds, first_fd, timeout, r);
    }
    *detail::guest_errno() = saved_guest;
    return r;
}

int axiom_select(int nfds, fd_set *readfds, fd_set *writefds,
                 fd_set *exceptfds, struct timeval *timeout)
{
    int r = ::select(nfds, readfds, writefds, exceptfds, timeout);
    if (r < 0) detail::capture_errno();
    return r;
}

DIR *axiom_opendir(const char *path)
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return nullptr;
    DIR *d = ::opendir(resolved);
    if (!d) {
        detail::capture_errno();
        return nullptr;
    }
    detail::record_fd_path(::dirfd(d), resolved);
    return d;
}
int axiom_closedir(DIR *d)
{
    if (!d) {
        *detail::guest_errno() = AX_EBADF;
        return -1;
    }
    detail::forget_fd_path(::dirfd(d));
    int r = ::closedir(d);
    if (r != 0) detail::capture_errno();
    return r;
}

bionic::Dirent *axiom_readdir(DIR *d)
{
    static thread_local bionic::Dirent out;
    struct dirent *e = readdir(d);
    if (!e) return nullptr;
    memset(&out, 0, sizeof(out));
#if defined(AXIOM_ORBIS)
    out.d_ino = (uint64_t)e->d_fileno;
#else
    out.d_ino = (uint64_t)e->d_ino;
#ifdef _DIRENT_HAVE_D_OFF
    out.d_off = (int64_t)e->d_off;
#endif
#endif
    out.d_reclen = (uint16_t)sizeof(out);
    out.d_type = (uint8_t)e->d_type;
#if defined(AXIOM_ORBIS)
    size_t namlen = e->d_namlen;
    if (namlen >= sizeof(out.d_name)) namlen = sizeof(out.d_name) - 1;
    memcpy(out.d_name, e->d_name, namlen);
    out.d_name[namlen] = '\0';
#else
    snprintf(out.d_name, sizeof(out.d_name), "%s", e->d_name);
#endif
    return &out;
}

// ======================================================================
// cwd and path-taking filesystem calls (Bionic/Linux semantics)
// ======================================================================
char *axiom_getcwd(char *buf, size_t size)
{
    char cwd[detail::kPathMax];
    if (!detail::copy_cwd(cwd, sizeof(cwd))) return nullptr;
    size_t len = strlen(cwd) + 1;

    if (!buf) {
        if (size == 0) {
            char *out = (char *)::malloc(len);
            if (!out) {
                *detail::guest_errno() = AX_ENOMEM;
                return nullptr;
            }
            memcpy(out, cwd, len);
            return out;
        }
        if (len > size) {
            *detail::guest_errno() = AX_ERANGE;
            return nullptr;
        }
        char *out = (char *)::malloc(size);
        if (!out) {
            *detail::guest_errno() = AX_ENOMEM;
            return nullptr;
        }
        memcpy(out, cwd, len);
        return out;
    }

    if (size == 0) {
        *detail::guest_errno() = AX_EINVAL;
        return nullptr;
    }
    if (len > size) {
        *detail::guest_errno() = AX_ERANGE;
        return nullptr;
    }
    memcpy(buf, cwd, len);
    return buf;
}

int axiom_chdir(const char *path)
{
    return detail::set_cwd_from_path(path);
}

int axiom_fchdir(int fd)
{
    bionic::Stat st;
    if (detail::fstat_fd(fd, &st) != 0) return -1;
    if ((st.st_mode & AX_S_IFMT) != AX_S_IFDIR) {
        *detail::guest_errno() = AX_ENOTDIR;
        return -1;
    }
    char path[detail::kPathMax];
    if (!detail::lookup_fd_path(fd, path, sizeof(path))) {
        char proc[64];
        snprintf(proc, sizeof(proc), "/proc/self/fd/%d", fd);
        ssize_t n = detail::readlink_path(proc, path, sizeof(path) - 1);
        if (n < 0) return -1;
        path[n] = '\0';
    }
    return detail::set_cwd_from_path(path);
}

int axiom_access(const char *path, int mode)
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
    int r = ::access(resolved, mode);
    if (r != 0) detail::capture_errno();
    return r;
}

int axiom_unlink(const char *path)
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
    int r = ::unlink(resolved);
    if (r != 0) detail::capture_errno();
    return r;
}

int axiom_rmdir(const char *path)
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
    int r = ::rmdir(resolved);
    if (r != 0) detail::capture_errno();
    return r;
}

int axiom_mkdir(const char *path, mode_t mode)
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
    int r = ::mkdir(resolved, mode);
    if (r != 0) detail::capture_errno();
    return r;
}

int axiom_remove(const char *path)
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
    // OpenOrbis libc.a's remove only retries rmdir when unlink fails with
    // EISDIR, while the PS4 kernel can report EPERM for a directory.  Look at
    // the type first so removing a directory is predictable.
    bionic::Stat st;
    if (detail::lstat_path(resolved, &st) != 0) return -1;
    int r;
    if ((st.st_mode & AX_S_IFMT) == AX_S_IFDIR)
        r = ::rmdir(resolved);
    else
        r = ::unlink(resolved);
    if (r != 0) detail::capture_errno();
    return r;
}

int axiom_rename(const char *oldpath, const char *newpath)
{
    char old_resolved[detail::kPathMax];
    char new_resolved[detail::kPathMax];
    if (!detail::resolve_path(oldpath, old_resolved, sizeof(old_resolved))) return -1;
    if (!detail::resolve_path(newpath, new_resolved, sizeof(new_resolved))) return -1;
    int r = ::rename(old_resolved, new_resolved);
    if (r != 0) detail::capture_errno();
    return r;
}

#ifdef AXIOM_ORBIS
// OpenOrbis libc.a's utime/utimes reach utimensat(), which is an unconditional
// ENOSYS stub.  The kernel does export sceKernelFutimes(fd, timeval[2]), so
// implement both path calls as open + futimes + close.
int utimes_resolved(const char *resolved, const struct timeval times[2])
{
    struct timeval now[2];
    if (!times) {
        struct timeval tv;
        if (::gettimeofday(&tv, nullptr) != 0) {
            detail::capture_errno();
            return -1;
        }
        now[0] = tv;
        now[1] = tv;
        times = now;
    }
    int fd = ::open(resolved, O_RDONLY);
    if (fd < 0) {
        detail::capture_errno();
        return -1;
    }
    errno = 0;
    int rc = sceKernelFutimes(fd, times);
    int saved = errno;
    ::close(fd);
    if (rc != 0) {
        // set_guest_errno_from_sce reads host errno for POSIX-style results;
        // preserve the errno from the call (close may have changed it).
        errno = saved;
        detail::set_guest_errno_from_sce(rc);
        return -1;
    }
    return 0;
}
#endif

int axiom_utime(const char *path, const struct utimbuf *times)
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
#ifdef AXIOM_ORBIS
    struct timeval tv[2];
    if (times) {
        tv[0].tv_sec = times->actime;
        tv[0].tv_usec = 0;
        tv[1].tv_sec = times->modtime;
        tv[1].tv_usec = 0;
    }
    return utimes_resolved(resolved, times ? tv : nullptr);
#else
    int r = ::utime(resolved, times);
    if (r != 0) detail::capture_errno();
    return r;
#endif
}

int axiom_utimes(const char *path, const struct timeval times[2])
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
#ifdef AXIOM_ORBIS
    return utimes_resolved(resolved, times);
#else
    int r = ::utimes(resolved, times);
    if (r != 0) detail::capture_errno();
    return r;
#endif
}

ssize_t axiom_readlink(const char *path, char *buf, size_t bufsiz)
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return -1;
    return detail::readlink_path(resolved, buf, bufsiz);
}

char *axiom_realpath(const char *path, char *resolved)
{
    char canon[detail::kPathMax];
    if (!detail::realpath_guest(path, canon, sizeof(canon))) return nullptr;
    size_t len = strlen(canon) + 1;
    if (!resolved) {
        char *out = (char *)::malloc(len);
        if (!out) {
            *detail::guest_errno() = AX_ENOMEM;
            return nullptr;
        }
        memcpy(out, canon, len);
        return out;
    }
    memcpy(resolved, canon, len);
    return resolved;
}

// ======================================================================
// signal
// ======================================================================
static const char *guarded_signal_name(int host_sig)
{
#if defined(AXIOM_ORBIS)
    // Host_sig is in Orbis's FreeBSD-derived numbering (SIGBUS=10, not 7).
    switch (host_sig) {
    case 4: return "SIGILL";
    case 11: return "SIGSEGV";
    case 10: return "SIGBUS";
    case 8: return "SIGFPE";
    case 6: return "SIGABRT";
    default: return nullptr;
    }
#else
    switch (host_sig) {
    case SIGILL: return "SIGILL";
    case SIGSEGV: return "SIGSEGV";
    case SIGBUS: return "SIGBUS";
    case SIGFPE: return "SIGFPE";
    case SIGABRT: return "SIGABRT";
    default: return nullptr;
    }
#endif
}

int axiom_sigaction(int sig, const bionic::SigAction *act, bionic::SigAction *old)
{
    axiom_host_sigaction ha, hold;
    int hs = detail::signal_to_host(sig);
    if (act) {
        detail::sigaction_to_host(act, &ha);
        void *h = (void *)act->sa_handler_fn;
        detail::logf("sigaction(%d -> host %d) handler=%p flags=0x%x", sig, hs, h,
                     (unsigned)act->sa_flags_bits);
        const char *g = guarded_signal_name(hs);
        if (g && h != (void *)SIG_IGN && h != (void *)SIG_DFL)
            detail::logf("WARNING: guest installs its own %s handler %p - "
                         "Axiom's signal guard is replaced from now on", g, h);
        else if (g)
            detail::logf("WARNING: guest resets %s to %s - "
                         "Axiom's signal guard is replaced from now on", g,
                         h == (void *)SIG_IGN ? "SIG_IGN" : "SIG_DFL");
    }
    int r = ::sigaction(hs, act ? &ha : nullptr, old ? &hold : nullptr);
    if (r != 0) {
        detail::capture_errno();
        return r;
    }
    if (old) detail::sigaction_to_guest(hold, old);
    return 0;
}

void (*axiom_signal(int sig, void (*handler)(int)))(int)
{
    int hs = detail::signal_to_host(sig);
    detail::logf("signal(%d -> host %d) handler=%p", sig, hs, (void *)handler);
    const char *g = guarded_signal_name(hs);
    if (g && handler != SIG_IGN && handler != SIG_DFL)
        detail::logf("WARNING: guest installs its own %s handler %p - "
                     "Axiom's signal guard is replaced from now on", g, (void *)handler);
    else if (g)
        detail::logf("WARNING: guest resets %s to %s - "
                     "Axiom's signal guard is replaced from now on", g,
                     handler == SIG_IGN ? "SIG_IGN" : "SIG_DFL");
    void (*r)(int) = ::signal(hs, handler);
    if (r == SIG_ERR) detail::capture_errno();
    return r;
}

int axiom_raise(int sig)
{
    int hs = detail::signal_to_host(sig);
    detail::logf("raise(%d -> host %d)", sig, hs);
    int r = ::raise(hs);
    if (r != 0) detail::capture_errno();
    return r;
}

int axiom_sigemptyset(uint64_t *set)
{
    if (set) *set = 0;
    return 0;
}
int axiom_sigfillset(uint64_t *set)
{
    if (set) *set = ~0ull;
    return 0;
}
int axiom_sigaltstack(const bionic::Stack *ss, bionic::Stack *old)
{
    axiom_host_stack_t hs, hold;
    if (ss) detail::stack_to_host(ss, &hs);
    detail::logf("sigaltstack(%s) sp=%p size=%llu flags=0x%x",
                 ss ? "install" : "query", ss ? ss->ss_sp : nullptr,
                 (unsigned long long)(ss ? ss->ss_size : 0),
                 ss ? ss->ss_flags : 0);
    int r = ::sigaltstack(ss ? (const stack_t *)&hs : nullptr,
                          old ? (stack_t *)&hold : nullptr);
    if (r != 0) {
        detail::capture_errno();
        return r;
    }
    if (old) detail::stack_to_guest(hold, old);
    return 0;
}

// Process-ending paths. Without these the guest can end the run and leave no
// trace (a normal close with no SIGNAL line and no result block).
[[noreturn]] void axiom_exit(int status)
{
    detail::logf("exit(%d): guest is ending the process (tid=%ld)", status,
                 detail::current_tid());
    ::exit(status);
}
[[noreturn]] void axiom__exit(int status)
{
    detail::logf("_exit(%d): guest is ending the process (tid=%ld)", status,
                 detail::current_tid());
    ::_exit(status);
}
[[noreturn]] void axiom__Exit(int status)
{
    detail::logf("_Exit(%d): guest is ending the process (tid=%ld)", status,
                 detail::current_tid());
    ::_Exit(status);
}
[[noreturn]] void axiom_abort()
{
    detail::logf("abort(): guest is aborting (SIGABRT follows) (tid=%ld)",
                 detail::current_tid());
    ::abort();
}
[[noreturn]] void axiom_quick_exit(int status)
{
    detail::logf("quick_exit(%d): guest is ending the process (tid=%ld)",
                 status, detail::current_tid());
    ::quick_exit(status);
}
int axiom_at_quick_exit(void (*fn)(void))
{
    return ::at_quick_exit(fn);
}

// ======================================================================
// time
// ======================================================================
char *g_tzname[2] = {(char *)"UTC", (char *)"UTC"};
int g_daylight = 0;
long g_timezone = 0;

void axiom_tzset()
{
    ::tzset();
    time_t t = ::time(nullptr);
    struct tm lt;
    if (::localtime_r(&t, &lt)) {
        static char zone[2][32];
        ::strftime(zone[0], sizeof(zone[0]), "%Z", &lt);
        g_tzname[0] = zone[0];
        g_tzname[1] = zone[0];
        g_timezone = -(long)lt.tm_gmtoff;
        g_daylight = lt.tm_isdst > 0;
    }
}

int axiom_clock_gettime(int clk, struct timespec *ts)
{
    int h = detail::clock_to_host(clk);
    if (h < 0) {
        char key[64];
        snprintf(key, sizeof(key), "clock_gettime:%d", clk);
        if (detail::log_once(key))
            detail::logf("clock_gettime: guest clock %d not translated", clk);
        *detail::guest_errno() = AX_EINVAL;
        return -1;
    }
    int r = ::clock_gettime(h, ts);
    if (r != 0) detail::capture_errno();
    return r;
}

// ======================================================================
// locale / wide chars
// ======================================================================
locale_t axiom_newlocale(int mask, const char *name, locale_t base)
{
    locale_t l = ::newlocale(mask, name, base);
    if (!l) detail::capture_errno();
    return l;
}

int axiom_strcoll_l(const char *a, const char *b, locale_t) { return strcoll(a, b); }
size_t axiom_strxfrm_l(char *a, const char *b, size_t n, locale_t) { return strxfrm(a, b, n); }
int axiom_wcscoll_l(const wchar_t *a, const wchar_t *b, locale_t) { return wcscoll(a, b); }
size_t axiom_wcsxfrm_l(wchar_t *a, const char *b, size_t n, locale_t)
{
    if (!b) return 0;
    size_t len = strlen(b) + 1;
    wchar_t *wide = new wchar_t[len];
    mbstate_t state{};
    const char *src_ptr = b;
    size_t converted = mbsrtowcs(wide, &src_ptr, len, &state);
    size_t out = (converted == static_cast<size_t>(-1)) ? 0 : wcsxfrm(a, wide, n);
    delete[] wide;
    return out;
}
size_t axiom_strftime_l(char *s, size_t n, const char *fmt, const struct tm *tm, locale_t)
{
    return strftime(s, n, fmt, tm);
}
long long axiom_strtoll_l(const char *s, char **e, int base, locale_t) { return strtoll(s, e, base); }
unsigned long long axiom_strtoull_l(const char *s, char **e, int base, locale_t)
{
    return strtoull(s, e, base);
}
long double axiom_strtold_l(const char *s, char **e, locale_t) { return strtold(s, e); }

int axiom_iswlower_l(wint_t c, locale_t) { return iswlower(c); }
int axiom_iswspace_l(wint_t c, locale_t) { return iswspace(c); }
int axiom_iswprint_l(wint_t c, locale_t) { return iswprint(c); }
int axiom_iswblank_l(wint_t c, locale_t) { return iswblank(c); }
int axiom_iswcntrl_l(wint_t c, locale_t) { return iswcntrl(c); }
int axiom_iswupper_l(wint_t c, locale_t) { return iswupper(c); }
int axiom_iswalpha_l(wint_t c, locale_t) { return iswalpha(c); }
int axiom_iswdigit_l(wint_t c, locale_t) { return iswdigit(c); }
int axiom_iswpunct_l(wint_t c, locale_t) { return iswpunct(c); }
int axiom_iswxdigit_l(wint_t c, locale_t) { return iswxdigit(c); }
wint_t axiom_towupper_l(wint_t c, locale_t) { return towupper(c); }
wint_t axiom_towlower_l(wint_t c, locale_t) { return towlower(c); }

int axiom___ctype_get_mb_cur_max() { return MB_CUR_MAX; }

// ======================================================================
// misc libc
// ======================================================================
void axiom_assert(const char *file, int line, const char *expr)
{
    detail::logf("FATAL: assertion failed: %s:%d: %s", file ? file : "?", line,
                 expr ? expr : "?");
    detail::logf("FATAL: assertion failed -> abort() (SIGABRT follows)");
    abort();
}

int axiom_system(const char *cmd)
{
    if (detail::log_once("system"))
        detail::logf("system(\"%s\") refused on Orbis", cmd ? cmd : "");
    *detail::guest_errno() = AX_ENOSYS;
    return -1;
}

int axiom_getentropy(void *buf, size_t len)
{
    if (len > 256) {
        *detail::guest_errno() = AX_EIO;
        return -1;
    }
    errno = 0;
    FILE *f = ::fopen("/dev/urandom", "rb");
    int open_errno = f ? 0 : errno;
    if (f) {
        size_t n = ::fread(buf, 1, len, f);
        int read_errno = ferror(f) ? errno : 0;
        ::fclose(f);
        if (n == len) {
            if (detail::log_once("entropy-urandom-ok"))
                detail::logf("entropy: getentropy source=/dev/urandom "
                             "status=ok len=%zu", len);
            return 0;
        }
        if (detail::log_once("entropy-urandom-short"))
            detail::logf("entropy: getentropy source=/dev/urandom "
                         "status=short read=%zu/%zu errno=%d "
                         "fallback=deterministic",
                         n, len, read_errno);
    } else if (detail::log_once("entropy-urandom-open")) {
        detail::logf("entropy: getentropy source=/dev/urandom "
                     "status=fopen_failed errno=%d fallback=deterministic",
                     open_errno);
    }
    // Fallback: mix time, stack and a counter (never the only source on a
    // real Orbis, where /dev/urandom exists; keeps the host test hermetic).
    static uint64_t counter = 0;
    struct timespec ts;
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t x = (uint64_t)ts.tv_nsec ^ (uint64_t)(uintptr_t)buf ^
                 __atomic_add_fetch(&counter, 1, __ATOMIC_RELAXED) *
                     0x9e3779b97f4a7c15ull;
    unsigned char *p = (unsigned char *)buf;
    for (size_t i = 0; i < len; ++i) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        p[i] = (unsigned char)(x >> 24);
    }
    return 0;
}

void axiom_arc4random_buf(void *buf, size_t n)
{
    if (!buf || n == 0) return;
    unsigned char *p = (unsigned char *)buf;
    while (n > 0) {
        size_t chunk = n > 256 ? 256 : n;
        // getentropy(2) caps a request at 256 bytes; arc4random_buf has no
        // such cap.  Fill the whole caller buffer in legal chunks.
        (void)axiom_getentropy(p, chunk);
        p += chunk;
        n -= chunk;
    }
}

struct BionicMallinfo {
    int arena, ordblks, smblks, hblks, hblkhd;
    int usmblks, fsmblks, uordblks, fordblks, keepcost;
};
BionicMallinfo axiom_mallinfo()
{
    BionicMallinfo m = {};
    if (detail::log_once("mallinfo"))
        detail::logf("mallinfo: returning zeros (not meaningful on Orbis)");
    return m;
}

char *axiom_gnu_strerror_r(int e, char *buf, size_t len)
{
    if (!buf || !len) return buf;
    snprintf(buf, len, "%s", strerror(detail::errno_to_host(e)));
    return buf;
}
template <typename R>
int strerror_result(R r)
{
    if constexpr (std::is_same<R, char *>::value) {
        (void)r;
        return 0;  // GNU strerror_r already wrote the message
    } else {
        return (int)r;
    }
}
int axiom_strerror_r(int e, char *buf, size_t len)
{
    return strerror_result(::strerror_r(detail::errno_to_host(e), buf, len));
}
char *axiom_strerror(int e) { return ::strerror(detail::errno_to_host(e)); }

int axiom_uname(void *out)
{
    bionic::UtsName *u = (bionic::UtsName *)out;
    if (!u) return -1;
    memset(u, 0, sizeof(*u));
    snprintf(u->sysname, sizeof(u->sysname), "Android");
    snprintf(u->nodename, sizeof(u->nodename), "localhost");
    snprintf(u->release, sizeof(u->release), "3.10.0");
    snprintf(u->version, sizeof(u->version), "Axiom");
    snprintf(u->machine, sizeof(u->machine), "x86_64");
    snprintf(u->domainname, sizeof(u->domainname), "localdomain");
    return 0;
}

// OpenOrbis libc.a's uname() is an ENOSYS stub and gethostname() is built on
// it, so the host gethostname always failed.  Return the same nodename as
// axiom_uname() instead.
int axiom_gethostname(char *name, size_t len)
{
    static const char kHost[] = "localhost";
    if (!name || len == 0) {
        *detail::guest_errno() = AX_EINVAL;
        return -1;
    }
    if (len < sizeof(kHost)) {
        *detail::guest_errno() = AX_ENAMETOOLONG;
        return -1;
    }
    memcpy(name, kHost, sizeof(kHost));
    return 0;
}

int axiom_tcgetattr(int, void *)
{
    if (detail::log_once("tcgetattr"))
        detail::logf("tcgetattr deferred (Bionic termios layout, Phase 5)");
    *detail::guest_errno() = AX_ENOSYS;
    return -1;
}
int axiom_tcsetattr(int, int, const void *)
{
    if (detail::log_once("tcsetattr"))
        detail::logf("tcsetattr deferred (Bionic termios layout, Phase 5)");
    *detail::guest_errno() = AX_ENOSYS;
    return -1;
}

int axiom_madvise(void *addr, size_t len, int advice)
{
#ifdef MADV_DONTNEED
    if (advice == AX_MADV_DONTNEED) advice = MADV_DONTNEED;
#endif
#ifdef MADV_NORMAL
    if (advice == AX_MADV_NORMAL) advice = MADV_NORMAL;
#endif
#ifdef MADV_RANDOM
    if (advice == AX_MADV_RANDOM) advice = MADV_RANDOM;
#endif
#ifdef MADV_SEQUENTIAL
    if (advice == AX_MADV_SEQUENTIAL) advice = MADV_SEQUENTIAL;
#endif
#ifdef MADV_WILLNEED
    if (advice == AX_MADV_WILLNEED) advice = MADV_WILLNEED;
#endif
    int r = ::madvise(addr, len, advice);
    if (r != 0) detail::capture_errno();
    return r;
}

void *axiom_mremap(void *old, size_t old_size, size_t new_size, int flags,
                   void *new_addr)
{
    (void)flags;
    if (new_size <= old_size) return old;
    void *p = new_addr ? new_addr
                       : mmap(nullptr, new_size, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        detail::capture_errno();
        return MAP_FAILED;
    }
    if (old && old_size) memcpy(p, old, old_size);
    if (old && old_size && !new_addr) munmap(old, old_size);
    return p;
}

const struct in6_addr axiom_in6addr_any = IN6ADDR_ANY_INIT;
const struct in6_addr axiom_in6addr_loopback = IN6ADDR_LOOPBACK_INIT;

void *axiom_memchr(const void *s, int c, size_t n) { return (void *)memchr(s, c, n); }
void *axiom_memrchr(const void *s, int c, size_t n)
{
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = n; i > 0; --i)
        if (p[i - 1] == (unsigned char)c) return (void *)(p + i - 1);
    return nullptr;
}
char *axiom_strchr(const char *s, int c) { return (char *)strchr(s, c); }
char *axiom_strrchr(const char *s, int c) { return (char *)strrchr(s, c); }
char *axiom_strstr(const char *h, const char *n) { return (char *)strstr(h, n); }
char *axiom_strpbrk(const char *h, const char *n) { return (char *)strpbrk(h, n); }
wchar_t *axiom_wmemchr(const wchar_t *s, wchar_t c, size_t n) { return (wchar_t *)wmemchr(s, c, n); }

void *axiom_cmsg_nxthdr(void *msg, void *cmsg)
{
    return CMSG_NXTHDR((struct msghdr *)msg, (struct cmsghdr *)cmsg);
}

void axiom_noop() {}
void axiom_gcov_dump()
{
    if (detail::log_once("__gcov_dump")) detail::logf("__gcov_dump: no-op");
}
void axiom_gcov_flush()
{
    if (detail::log_once("__gcov_flush")) detail::logf("__gcov_flush: no-op");
}

// ======================================================================
// mmap / munmap / mprotect (Bionic -> Orbis, 16 KB granularity)
//
// Two ABI details matter here:
//   * Bionic/Linux ignore fd and offset for MAP_ANONYMOUS, and the guest
//     allocator calls mmap(..., MAP_PRIVATE|MAP_ANONYMOUS, 0, 0).  The
//     FreeBSD-derived Orbis kernel rejects MAP_ANON unless fd == -1 and
//     offset == 0 with EINVAL (FreeBSD 9 sys/vm/vm_mmap.c sys_mmap), so
//     anonymous mappings must be normalized before the host call.
//   * Orbis mappings are 16 KB-granular.  Guest code may map a range and
//     later commit or trim sub-ranges, so guest mappings must start 16 KB
//     aligned and this table must stay in step with the host mappings.
//
// Invariants kept here:
//   * every guest mmap returns a 16 KB-aligned base spanning a multiple of
//     16 KB: one extra 16 KB page is mapped up front and the head/tail
//     slack is unmapped before the guest ever sees the base, so guest-side
//     16 KB arithmetic can never leave the mapping;
//   * MAP_FIXED keeps the guest's exact address and records what the host
//     actually mapped (page-rounded length);
//   * the table tracks the mappings exactly (shrunk, split or dropped as
//     munmap consumes them), so mprotect and munmap never touch pages
//     outside a live mapping.  Memory the shim did not map (the loader's
//     image, host stacks) is foreign: those calls pass through at host page
//     rounding.
// ======================================================================
struct MapRecord {
    void *addr;
    size_t len;
    bool used;
};
constexpr size_t kMapCount = 2048;
MapRecord g_maps[kMapCount];
pthread_mutex_t g_maps_lock = PTHREAD_MUTEX_INITIALIZER;

constexpr uintptr_t kGran = 0x4000;  // 16 KB: the Orbis granularity unit

uintptr_t align_up_16k(uintptr_t v) { return (v + kGran - 1) & ~(kGran - 1); }
uintptr_t align_down_16k(uintptr_t v) { return v & ~(kGran - 1); }

long host_page_size()
{
    static long ps = ::sysconf(_SC_PAGESIZE);
    return ps > 0 ? ps : 4096;
}

uintptr_t align_up_ps(uintptr_t v)
{
    const uintptr_t ps = (uintptr_t)host_page_size();
    return (v + ps - 1) & ~(ps - 1);
}

int mmap_flags_to_host(int g)
{
    int h = 0;
    if (g & AX_MAP_SHARED) h |= MAP_SHARED;
    if (g & AX_MAP_PRIVATE) h |= MAP_PRIVATE;
    if (g & AX_MAP_FIXED) h |= MAP_FIXED;
    if (g & AX_MAP_ANONYMOUS) h |= MAP_ANONYMOUS;
#ifdef MAP_NORESERVE
    if (g & AX_MAP_NORESERVE) h |= MAP_NORESERVE;
#endif
#ifdef MAP_POPULATE
    if (g & AX_MAP_POPULATE) h |= MAP_POPULATE;
#endif
#ifdef MAP_STACK
    if (g & AX_MAP_STACK) h |= MAP_STACK;
#endif
    return h;
}

// Table lock held.
void map_record_locked(void *addr, size_t len)
{
    for (size_t i = 0; i < kMapCount; ++i)
        if (!g_maps[i].used) {
            g_maps[i] = {addr, len, true};
            return;
        }
    static bool warned;
    if (!warned) {
        warned = true;
        detail::logf("mmap: tracking table full (%zu) - later mprotect/munmap "
                     "on new mappings runs untracked", kMapCount);
    }
}

// Table lock held.  The record that fully contains [start, end), if any.
MapRecord *map_containing_locked(uintptr_t start, uintptr_t end)
{
    for (size_t i = 0; i < kMapCount; ++i)
        if (g_maps[i].used && (uintptr_t)g_maps[i].addr <= start &&
            end <= (uintptr_t)g_maps[i].addr + g_maps[i].len)
            return &g_maps[i];
    return nullptr;
}

// Table lock held.  Drop [addr, end) from the record that holds it: shrink,
// split, or remove it, so the table keeps matching the host mappings.
void map_consume_locked(uintptr_t addr, uintptr_t end)
{
    for (size_t i = 0; i < kMapCount; ++i) {
        MapRecord &r = g_maps[i];
        if (!r.used) continue;
        const uintptr_t start = (uintptr_t)r.addr, stop = start + r.len;
        if (addr < start || end > stop) continue;
        if (addr == start && end == stop) {
            r.used = false;
        } else if (addr == start) {
            r.addr = (void *)end;
            r.len = stop - end;
        } else if (end == stop) {
            r.len = addr - start;
        } else {
            // Interior hole: the head keeps this slot and the tail needs one.
            r.len = addr - start;
            bool kept_tail = false;
            for (size_t j = 0; j < kMapCount; ++j)
                if (!g_maps[j].used) {
                    g_maps[j] = {(void *)end, stop - end, true};
                    kept_tail = true;
                    break;
                }
            if (!kept_tail)
                detail::logf("mmap: no slot for the tail of a split mapping "
                             "(0x%zx..0x%zx now untracked)", end, stop);
        }
        return;
    }
}

static void axiom_map_err_log(const char *tag, void *addr, size_t len, int prot, int err)
{
    static int budget = 16;
    if (__atomic_fetch_sub(&budget, 1, __ATOMIC_RELAXED) > 0)
        detail::logf("%s fail addr=%p len=0x%zx prot=0x%x errno=%d", tag, addr, len, prot, err);
}

static void axiom_mmap_err_log(void *caller, void *addr, size_t len, int prot,
                               int flags, int fd, off_t off, int hflags, int hfd,
                               off_t hoff, int err)
{
    static int budget = 16;
    if (__atomic_fetch_sub(&budget, 1, __ATOMIC_RELAXED) > 0)
        detail::logf("mmap fail caller=%p addr=%p len=0x%zx prot=0x%x flags=0x%x "
                     "fd=%d off=0x%llx -> hflags=0x%x hfd=%d hoff=0x%llx errno=%d",
                     caller, addr, len, prot, flags, fd, (long long)off, hflags,
                     hfd, (long long)hoff, err);
}

void *axiom_mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    void *const caller = __builtin_return_address(0);
    if (!len) len = 1;
    int hfd = fd;
    off_t hoff = off;
    if (flags & AX_MAP_ANONYMOUS) {
        // Bionic/Linux ignore fd and offset for MAP_ANONYMOUS (the guest
        // allocator passes fd=0, off=0).  The FreeBSD-derived Orbis kernel
        // rejects MAP_ANON unless fd == -1 and offset == 0 with EINVAL
        // (FreeBSD 9 sys/vm/vm_mmap.c sys_mmap), so normalize the arguments
        // to what the host ABI requires.
        if (fd != -1 || off != 0) {
            static int logged_fix;
            if (__atomic_exchange_n(&logged_fix, 1, __ATOMIC_RELAXED) == 0)
                detail::logf("mmap: anon fd=%d off=0x%llx -> fd=-1 off=0 "
                             "(Orbis rejects MAP_ANON otherwise)", fd,
                             (long long)off);
        }
        hfd = -1;
        hoff = 0;
    }
    const int hflags = mmap_flags_to_host(flags);

    if (flags & AX_MAP_FIXED) {
        // The guest picked the address: honor it exactly and record what the
        // host really mapped (the kernel rounds the length to its pages).
        void *p = mmap(addr, len, prot, hflags, hfd, hoff);
        if (p == MAP_FAILED) {
            int err = errno;
            detail::capture_errno();
            axiom_mmap_err_log(caller, addr, len, prot, flags, fd, off, hflags,
                               hfd, hoff, err);
            return p;
        }
        const size_t rlen = align_up_ps((uintptr_t)len);
        pthread_mutex_lock(&g_maps_lock);
        map_consume_locked((uintptr_t)p, (uintptr_t)p + rlen);
        map_record_locked(p, rlen);
        pthread_mutex_unlock(&g_maps_lock);
        return p;
    }

    const size_t alen = align_up_16k((uintptr_t)len);
    // Map one extra 16 KB page so the base can be rounded up to the Orbis
    // granularity without losing length, then trim the slack on both sides
    // before the guest ever sees the base.
    void *p = mmap(addr, alen + kGran, prot, hflags, hfd, hoff);
    if (p == MAP_FAILED) {
        int err = errno;
        detail::capture_errno();
        axiom_mmap_err_log(caller, addr, len, prot, flags, fd, off, hflags, hfd,
                           hoff, err);
        return p;
    }
    const uintptr_t raw = (uintptr_t)p;
    const uintptr_t base = align_up_16k(raw);
    const size_t head = base - raw;
    if (head) munmap(p, head);
    const size_t tail = kGran - head;
    if (tail) munmap((void *)(base + alen), tail);
    pthread_mutex_lock(&g_maps_lock);
    map_record_locked((void *)base, alen);
    pthread_mutex_unlock(&g_maps_lock);
    return (void *)base;
}

int axiom_munmap(void *addr, size_t len)
{
    if (!addr || !len) {
        int r = munmap(addr, len);  // the host answers EINVAL/ENOMEM
        if (r != 0) detail::capture_errno();
        return r;
    }

    uintptr_t pos = (uintptr_t)addr;
    const uintptr_t stop = pos + len;
    bool ok = true;
    while (pos < stop) {
        pthread_mutex_lock(&g_maps_lock);
        uintptr_t next = stop;
        MapRecord *rec = map_containing_locked(pos, pos + 1);
        if (rec) {
            // Consume the 16 KB-rounded range out of the record and unmap
            // exactly what the record gives up, so a partial unmap shrinks or
            // splits the record instead of dropping the whole mapping.
            uintptr_t lo = align_down_16k(pos);
            uintptr_t hi = align_up_16k(stop);
            if (lo < (uintptr_t)rec->addr) lo = (uintptr_t)rec->addr;
            const uintptr_t rec_end = (uintptr_t)rec->addr + rec->len;
            if (hi > rec_end) hi = rec_end;
            if (hi <= lo) {
                // Inside the record but rounded to nothing (possible for a
                // page-sized MAP_FIXED record): POSIX-exact unmap instead.
                lo = pos;
                hi = stop < rec_end ? stop : rec_end;
            }
            if (munmap((void *)lo, hi - lo) != 0) ok = false;
            else map_consume_locked(lo, hi);
            next = hi;
        } else {
            // Foreign memory (the loader's image, host stacks): POSIX
            // semantics, exactly what the guest asked for.
            if (munmap((void *)pos, stop - pos) != 0) ok = false;
            next = stop;
        }
        pthread_mutex_unlock(&g_maps_lock);
        if (next <= pos) break;  // defensive: always make progress
        pos = next;
    }
    if (!ok) detail::capture_errno();
    return ok ? 0 : -1;
}

int axiom_mprotect(void *addr, size_t len, int prot)
{
    if (!addr || !len) {
        int r = mprotect(addr, len, prot);  // the host answers EINVAL/ENOMEM
        if (r != 0) detail::capture_errno();
        return r;
    }
    const uintptr_t a = (uintptr_t)addr;
    uintptr_t start = align_down_16k(a);
    uintptr_t end = align_up_16k(a + len);

    pthread_mutex_lock(&g_maps_lock);
    MapRecord *rec = map_containing_locked(a, a + len);
    if (rec) {
        // Orbis 16 KB rounding, clamped to the mapping the range sits in,
        // so it can never reach pages that are not mapped.
        if (start < (uintptr_t)rec->addr) start = (uintptr_t)rec->addr;
        const uintptr_t rec_end = (uintptr_t)rec->addr + rec->len;
        if (end > rec_end) end = rec_end;
    } else {
        // Foreign memory (the loader's image, host stacks): the host kernel
        // works at its own page granularity - rounding out to 16 KB there
        // can only produce ENOMEM.  Round to host pages and pass through.
        start = a & ~(uintptr_t)(host_page_size() - 1);
        end = align_up_ps(a + len);
    }
    pthread_mutex_unlock(&g_maps_lock);

    int r = mprotect((void *)start, end - start, prot);
    if (r != 0) {
        detail::capture_errno();
        axiom_map_err_log("mprotect", (void *)start, end - start, prot, errno);
    }
    return r;
}

// ======================================================================
// sysconf: Bionic selector numbers -> host selector names
// ======================================================================
long axiom_sysconf(int name)
{
#define AX_SC(n) \
    if (name == AX__SC_##n) { \
        _Pragma("GCC diagnostic push") \
        _Pragma("GCC diagnostic ignored \"-Wundef\"") \
        long r = sysconf(_SC_##n); \
        _Pragma("GCC diagnostic pop") \
        return r; \
    }
    AX_SC(ARG_MAX)
    AX_SC(PAGESIZE)
    AX_SC(PAGE_SIZE)
    AX_SC(PHYS_PAGES)
    AX_SC(AVPHYS_PAGES)
    AX_SC(NPROCESSORS_CONF)
    AX_SC(NPROCESSORS_ONLN)
    AX_SC(OPEN_MAX)
    AX_SC(CLK_TCK)
#undef AX_SC
    if (detail::log_once("sysconf")) {
        // Log the first unknown selector only; callers that probe many
        // selectors should not flood the serial log.
        detail::logf("sysconf: bionic selector %d not translated -> -1", name);
    }
    return -1;
}

// ======================================================================
// syscall: only the identity queries Roblox uses during startup
// ======================================================================
long axiom_syscall(long n, ...)
{
    switch (n) {
    case 186:  // SYS_gettid
#if defined(AXIOM_ORBIS)
        return (long)(uintptr_t)pthread_self();
#elif defined(SYS_gettid)
        return (long)syscall(SYS_gettid);
#else
        return (long)(uintptr_t)pthread_self();
#endif
    case 39: return (long)getpid();
    case 110: return (long)getppid();
    case 102: return (long)getuid();
    case 107: return (long)geteuid();
    case 202: {
        va_list ap;
        va_start(ap, n);
        long uaddr = va_arg(ap, long);
        long op = va_arg(ap, long);
        long val = va_arg(ap, long);
        long timeout = va_arg(ap, long);
        long uaddr2 = va_arg(ap, long);
        long val3 = va_arg(ap, long);
        va_end(ap);
        return detail::futex_syscall(uaddr, op, val, timeout, uaddr2, val3);
    }
    default: {
        char key[64];
        snprintf(key, sizeof(key), "syscall:%ld", n);
        if (detail::log_once(key))
            detail::logf("syscall(%ld) -> ENOSYS", n);
        *detail::guest_errno() = AX_ENOSYS;
        return -1;
    }
    }
}

int *axiom_errno() { return detail::guest_errno(); }

int axiom_isspace(int c) { return isspace(c); }
int axiom_tolower(int c) { return tolower(c); }

// ======================================================================
// table
// ======================================================================
const Symbol kLibcSymbols[] = {
    // ---- ABI-identical ----
    AXIOM_SHIM("memchr", axiom_memchr),
    AXIOM_SHIM("memcmp", memcmp),
    AXIOM_SHIM("memcpy", memcpy),
    AXIOM_SHIM("memmove", memmove),
    AXIOM_SHIM("memset", memset),
    AXIOM_SHIM("memrchr", axiom_memrchr),
    AXIOM_SHIM("strlen", strlen),
    AXIOM_SHIM("strnlen", strnlen),
    AXIOM_SHIM("strcmp", strcmp),
    AXIOM_SHIM("strncmp", strncmp),
    AXIOM_SHIM("strcpy", strcpy),
    AXIOM_SHIM("strncpy", strncpy),
    AXIOM_SHIM("strcat", strcat),
    AXIOM_SHIM("strncat", strncat),
    AXIOM_SHIM("strchr", axiom_strchr),
    AXIOM_SHIM("strrchr", axiom_strrchr),
    AXIOM_SHIM("strstr", axiom_strstr),
    AXIOM_SHIM("strpbrk", axiom_strpbrk),
    AXIOM_SHIM("strcspn", strcspn),
    AXIOM_SHIM("strspn", strspn),
    AXIOM_SHIM("strcasecmp", strcasecmp),
    AXIOM_SHIM("strncasecmp", strncasecmp),
    AXIOM_SHIM("wcslen", wcslen),
    AXIOM_SHIM("wmemchr", axiom_wmemchr),
    AXIOM_SHIM("wmemcmp", wmemcmp),
    AXIOM_SHIM("btowc", btowc),
    AXIOM_SHIM("wctob", wctob),
    AXIOM_SHIM("mbrlen", mbrlen),
    AXIOM_SHIM("mbrtowc", mbrtowc),
    AXIOM_SHIM("mbtowc", mbtowc),
    AXIOM_SHIM("wcrtomb", wcrtomb),
    AXIOM_SHIM("mbsrtowcs", mbsrtowcs),
    AXIOM_SHIM("mbsnrtowcs", mbsnrtowcs),
    AXIOM_SHIM("wcsnrtombs", wcsnrtombs),

    AXIOM_SHIM("malloc", malloc),
    AXIOM_SHIM("calloc", calloc),
    AXIOM_SHIM("realloc", realloc),
    AXIOM_SHIM("free", free),
    AXIOM_SHIM("posix_memalign", posix_memalign),
    AXIOM_SHIM("getenv", getenv),
    AXIOM_SHIM("qsort", qsort),
    AXIOM_SHIM("bsearch", bsearch),
    AXIOM_SHIM("atoi", atoi),
    AXIOM_SHIM("atol", atol),
    AXIOM_SHIM("atoll", atoll),
    AXIOM_SHIM("atof", atof),
    AXIOM_SHIM("strtol", strtol),
    AXIOM_SHIM("strtoul", strtoul),
    AXIOM_SHIM("strtoll", strtoll),
    AXIOM_SHIM("strtoull", strtoull),
    AXIOM_SHIM("strtof", strtof),
    AXIOM_SHIM("strtod", strtod),
    AXIOM_SHIM("ldiv", ldiv),
    AXIOM_SHIM("rand", rand),
    AXIOM_SHIM("srand", srand),
    AXIOM_SHIM("localeconv", localeconv),
    AXIOM_SHIM("newlocale", axiom_newlocale),
    AXIOM_SHIM("uselocale", uselocale),
    AXIOM_SHIM("freelocale", freelocale),
    AXIOM_SHIM("strcoll_l", axiom_strcoll_l),
    AXIOM_SHIM("strxfrm_l", axiom_strxfrm_l),
    AXIOM_SHIM("wcscoll_l", axiom_wcscoll_l),
    AXIOM_SHIM("wcsxfrm_l", axiom_wcsxfrm_l),
    AXIOM_SHIM("strftime_l", axiom_strftime_l),
    AXIOM_SHIM("strtoll_l", axiom_strtoll_l),
    AXIOM_SHIM("strtoull_l", axiom_strtoull_l),
    AXIOM_SHIM("strtold_l", axiom_strtold_l),
    AXIOM_SHIM("iswlower_l", axiom_iswlower_l),
    AXIOM_SHIM("iswspace_l", axiom_iswspace_l),
    AXIOM_SHIM("iswprint_l", axiom_iswprint_l),
    AXIOM_SHIM("iswblank_l", axiom_iswblank_l),
    AXIOM_SHIM("iswcntrl_l", axiom_iswcntrl_l),
    AXIOM_SHIM("iswupper_l", axiom_iswupper_l),
    AXIOM_SHIM("iswalpha_l", axiom_iswalpha_l),
    AXIOM_SHIM("iswdigit_l", axiom_iswdigit_l),
    AXIOM_SHIM("iswpunct_l", axiom_iswpunct_l),
    AXIOM_SHIM("iswxdigit_l", axiom_iswxdigit_l),
    AXIOM_SHIM("towupper_l", axiom_towupper_l),
    AXIOM_SHIM("towlower_l", axiom_towlower_l),
    AXIOM_SHIM("__ctype_get_mb_cur_max", axiom___ctype_get_mb_cur_max),

    AXIOM_SHIM("time", time),
    AXIOM_SHIM("localtime", localtime),
    AXIOM_SHIM("gmtime", gmtime),
    AXIOM_SHIM("localtime_r", localtime_r),
    AXIOM_SHIM("gmtime_r", gmtime_r),
    AXIOM_SHIM("mktime", mktime),
    AXIOM_SHIM("strftime", strftime),
    AXIOM_SHIM("difftime", difftime),
    AXIOM_SHIM("clock", clock),

    AXIOM_SHIM("getpid", getpid),
    AXIOM_SHIM("getppid", getppid),
    AXIOM_SHIM("getuid", getuid),
    AXIOM_SHIM("geteuid", geteuid),
    AXIOM_SHIM("getpagesize", getpagesize),
    AXIOM_SHIM("getcwd", axiom_getcwd),
    AXIOM_SHIM("chdir", axiom_chdir),
    AXIOM_SHIM("fchdir", axiom_fchdir),
    AXIOM_SHIM("readlink", axiom_readlink),
    AXIOM_SHIM("access", axiom_access),
    AXIOM_SHIM("unlink", axiom_unlink),
    AXIOM_SHIM("rmdir", axiom_rmdir),
    AXIOM_SHIM("mkdir", axiom_mkdir),
    AXIOM_SHIM("remove", axiom_remove),
    AXIOM_SHIM("rename", axiom_rename),
    AXIOM_SHIM("utime", axiom_utime),
    AXIOM_SHIM("utimes", axiom_utimes),
    AXIOM_SHIM("realpath", axiom_realpath),
    AXIOM_SHIM("msync", msync),
    AXIOM_SHIM("mlock", mlock),
    AXIOM_SHIM("posix_fallocate", axiom_posix_fallocate),
    AXIOM_SHIM("writev", axiom_writev),
    AXIOM_SHIM("pipe", pipe),
    AXIOM_SHIM("_Exit", axiom__Exit),
    AXIOM_SHIM("poll", axiom_poll),
    AXIOM_SHIM("getopt_long", getopt_long),
    AXIOM_SHIM("exit", axiom_exit),
    AXIOM_SHIM("_exit", axiom__exit),
    AXIOM_SHIM("abort", axiom_abort),
    AXIOM_SHIM("quick_exit", axiom_quick_exit),
    AXIOM_SHIM("at_quick_exit", axiom_at_quick_exit),
    AXIOM_SHIM("nanosleep", nanosleep),
    AXIOM_SHIM("sched_yield", sched_yield),
    AXIOM_SHIM("gettimeofday", gettimeofday),
    AXIOM_SHIM("__errno", axiom_errno),
    AXIOM_SHIM("mmap", axiom_mmap),
    AXIOM_SHIM("munmap", axiom_munmap),
    AXIOM_SHIM("mprotect", axiom_mprotect),
    AXIOM_SHIM("sysconf", axiom_sysconf),
    AXIOM_SHIM("syscall", axiom_syscall),
    AXIOM_SHIM("select", axiom_select),
    AXIOM_SHIM("gethostname", axiom_gethostname),
    AXIOM_SHIM("inet_pton", inet_pton),
    AXIOM_SHIM("inet_ntop", inet_ntop),
    AXIOM_SHIM("if_nametoindex", if_nametoindex),
    AXIOM_SHIM("if_indextoname", if_indextoname),
    AXIOM_SHIM("__cmsg_nxthdr", axiom_cmsg_nxthdr),
    AXIOM_SHIM("ZSTD_trace_compress_begin", axiom_noop),
    AXIOM_SHIM("ZSTD_trace_compress_end", axiom_noop),
    AXIOM_SHIM("ZSTD_trace_decompress_begin", axiom_noop),
    AXIOM_SHIM("ZSTD_trace_decompress_end", axiom_noop),
    AXIOM_SHIM("__gcov_dump", axiom_gcov_dump),
    AXIOM_SHIM("__gcov_flush", axiom_gcov_flush),

    // ---- translated ----
    AXIOM_SHIM("open", axiom_open),
    AXIOM_SHIM("__open_2", axiom_open_2),
    AXIOM_SHIM("close", axiom_close),
    AXIOM_SHIM("read", axiom_read),
    AXIOM_SHIM("write", axiom_write),
    AXIOM_SHIM("pread", axiom_pread),
    AXIOM_SHIM("pread64", axiom_pread),
    AXIOM_SHIM("pwrite", axiom_pwrite),
    AXIOM_SHIM("lseek", axiom_lseek),
    AXIOM_SHIM("ftruncate", axiom_ftruncate),
    AXIOM_SHIM("fsync", axiom_fsync),
    AXIOM_SHIM("fchmod", axiom_fchmod),
    AXIOM_SHIM("fchown", axiom_fchown),
    AXIOM_SHIM("stat", axiom_stat),
    AXIOM_SHIM("lstat", axiom_lstat),
    AXIOM_SHIM("fstat", axiom_fstat),
    AXIOM_SHIM("statvfs", axiom_statvfs),
    AXIOM_SHIM("fcntl", axiom_fcntl),
    AXIOM_SHIM("ioctl", axiom_ioctl),
    AXIOM_SHIM("opendir", axiom_opendir),
    AXIOM_SHIM("closedir", axiom_closedir),
    AXIOM_SHIM("readdir", axiom_readdir),
    AXIOM_SHIM("sigaction", axiom_sigaction),
    AXIOM_SHIM("signal", axiom_signal),
    AXIOM_SHIM("raise", axiom_raise),
    AXIOM_SHIM("sigemptyset", axiom_sigemptyset),
    AXIOM_SHIM("sigfillset", axiom_sigfillset),
    AXIOM_SHIM("sigaltstack", axiom_sigaltstack),
    AXIOM_SHIM("clock_gettime", axiom_clock_gettime),
    AXIOM_SHIM("tzset", axiom_tzset),
    AXIOM_SHIM("madvise", axiom_madvise),
    AXIOM_SHIM("mremap", axiom_mremap),
    AXIOM_SHIM("isspace", axiom_isspace),
    AXIOM_SHIM("tolower", axiom_tolower),
    AXIOM_SHIM("__assert", axiom_assert),
    AXIOM_SHIM("system", axiom_system),
    AXIOM_SHIM("getentropy", axiom_getentropy),
    AXIOM_SHIM("arc4random_buf", axiom_arc4random_buf),
    AXIOM_SHIM("mallinfo", axiom_mallinfo),
    AXIOM_SHIM("strerror", axiom_strerror),
    AXIOM_SHIM("strerror_r", axiom_strerror_r),
    AXIOM_SHIM("__gnu_strerror_r", axiom_gnu_strerror_r),
    AXIOM_SHIM("uname", axiom_uname),
    AXIOM_SHIM("tcgetattr", axiom_tcgetattr),
    AXIOM_SHIM("tcsetattr", axiom_tcsetattr),

    // ---- fortify ----
    AXIOM_SHIM("__memcpy_chk", axiom_memcpy_chk),
    AXIOM_SHIM("__memmove_chk", axiom_memmove_chk),
    AXIOM_SHIM("__memset_chk", axiom_memset_chk),
    AXIOM_SHIM("__strlen_chk", axiom_strlen_chk),
    AXIOM_SHIM("__strcpy_chk", axiom_strcpy_chk),
    AXIOM_SHIM("__strcat_chk", axiom_strcat_chk),
    AXIOM_SHIM("__strncpy_chk", axiom_strncpy_chk),
    AXIOM_SHIM("__strncpy_chk2", axiom_strncpy_chk2),
    AXIOM_SHIM("__strchr_chk", axiom_strchr_chk),
    AXIOM_SHIM("__read_chk", axiom_read_chk),
    AXIOM_SHIM("__write_chk", axiom_write_chk),
    AXIOM_SHIM("__pread_chk", axiom_pread_chk),
    AXIOM_SHIM("__readlink_chk", axiom_readlink_chk),
    AXIOM_SHIM("__sendto_chk", axiom_sendto_chk),
    AXIOM_SHIM("__FD_SET_chk", axiom_FD_SET_chk),
    AXIOM_SHIM("__FD_CLR_chk", axiom_FD_CLR_chk),
    AXIOM_SHIM("__FD_ISSET_chk", axiom_FD_ISSET_chk),

    // ---- data symbols ----
    {"environ", reinterpret_cast<void *>(&environ)},
    {"optarg", reinterpret_cast<void *>(&optarg)},
    {"optind", reinterpret_cast<void *>(&optind)},
    {"tzname", reinterpret_cast<void *>(&g_tzname)},
    {"daylight", reinterpret_cast<void *>(&g_daylight)},
    {"timezone", reinterpret_cast<void *>(&g_timezone)},
    {"in6addr_any", (void *)&axiom_in6addr_any},
    {"in6addr_loopback", (void *)&axiom_in6addr_loopback},
};

}  // namespace

const Symbol *libc_symbols() { return kLibcSymbols; }
size_t libc_symbol_count()
{
    return sizeof(kLibcSymbols) / sizeof(kLibcSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
