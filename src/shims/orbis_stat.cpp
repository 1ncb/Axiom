// Axiom - strong stat/fstat/lstat/fstatat interposition for host-side code.
//
// The harness, fake JNI and asset installer are compiled from source against
// the OpenOrbis SDK's struct stat, but direct calls to stat/fstat otherwise
// resolve to libkernel and receive the raw 120-byte kernel layout.  That also
// leaves st_size reading st_blocks and allows lstat/fstatat to hit libc.a's
// unconditional ENOSYS stub.  See orbis_stat.h and orbis-compat's
// include/orbis_stat.h for the measured layout.
#include "internal.h"
#include "orbis_stat.h"

#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <sys/stat.h>

#if defined(AXIOM_ORBIS)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace axiom {
namespace shim {
namespace {

template <class T>
T raw_field(const unsigned char *raw, size_t off)
{
    T v{};
    memcpy(&v, raw + off, sizeof(v));
    return v;
}

}  // namespace

void raw_stat_to_orbis(const void *raw_ptr, OrbisStatLayout *out)
{
    if (!raw_ptr || !out) return;
    const unsigned char *raw = (const unsigned char *)raw_ptr;
    memset(out, 0, sizeof(*out));

    // PS4 kernel raw layout (FreeBSD amd64 pre-ino64, 120 bytes).
    out->st_dev = raw_field<uint32_t>(raw, 0x00);
    out->st_ino = raw_field<uint32_t>(raw, 0x04);
    out->st_mode = raw_field<uint16_t>(raw, 0x08);
    out->st_nlink = raw_field<uint16_t>(raw, 0x0a);
    out->st_uid = raw_field<uint32_t>(raw, 0x0c);
    out->st_gid = raw_field<uint32_t>(raw, 0x10);
    out->st_rdev = raw_field<uint32_t>(raw, 0x14);
    out->st_atim_sec = raw_field<int64_t>(raw, 0x18);
    out->st_atim_nsec = raw_field<int64_t>(raw, 0x20);
    out->st_mtim_sec = raw_field<int64_t>(raw, 0x28);
    out->st_mtim_nsec = raw_field<int64_t>(raw, 0x30);
    out->st_ctim_sec = raw_field<int64_t>(raw, 0x38);
    out->st_ctim_nsec = raw_field<int64_t>(raw, 0x40);
    out->st_size = raw_field<int64_t>(raw, 0x48);
    out->st_blocks = raw_field<int64_t>(raw, 0x50);
    out->st_blksize = raw_field<uint32_t>(raw, 0x58);
    out->st_flags = raw_field<uint32_t>(raw, 0x5c);
    out->st_gen = raw_field<uint32_t>(raw, 0x60);
    out->st_birthtim_sec = raw_field<int64_t>(raw, 0x68);
    out->st_birthtim_nsec = raw_field<int64_t>(raw, 0x70);
}

int orbis_errno_from_kernel(int rc, int current_errno)
{
    if (rc == 0) return 0;
    uint32_t u = (uint32_t)rc;
    if ((u & 0xffff0000u) == 0x80020000u) return (int)(u & 0xffffu);
    if (current_errno > 0) return current_errno;
    int neg = -rc;
    if (neg > 1 && neg < 0x10000) return neg;
    return EIO;
}

}  // namespace shim
}  // namespace axiom

#if defined(AXIOM_ORBIS)
// The OpenOrbis header declaration must match our layout idea; these checks
// make a future toolchain layout change fail at compile time.
static_assert(sizeof(struct stat) == sizeof(axiom::shim::OrbisStatLayout),
              "OpenOrbis struct stat size changed");
static_assert(offsetof(struct stat, st_mode) ==
                  offsetof(axiom::shim::OrbisStatLayout, st_mode),
              "OpenOrbis struct stat st_mode offset changed");
static_assert(offsetof(struct stat, st_nlink) ==
                  offsetof(axiom::shim::OrbisStatLayout, st_nlink),
              "OpenOrbis struct stat st_nlink offset changed");
static_assert(offsetof(struct stat, st_size) ==
                  offsetof(axiom::shim::OrbisStatLayout, st_size),
              "OpenOrbis struct stat st_size offset changed");
static_assert(offsetof(struct stat, st_blocks) ==
                  offsetof(axiom::shim::OrbisStatLayout, st_blocks),
              "OpenOrbis struct stat st_blocks offset changed");
static_assert(offsetof(struct stat, st_blksize) ==
                  offsetof(axiom::shim::OrbisStatLayout, st_blksize),
              "OpenOrbis struct stat st_blksize offset changed");
static_assert(offsetof(struct stat, st_flags) ==
                  offsetof(axiom::shim::OrbisStatLayout, st_flags),
              "OpenOrbis struct stat st_flags offset changed");
static_assert(offsetof(struct stat, st_gen) ==
                  offsetof(axiom::shim::OrbisStatLayout, st_gen),
              "OpenOrbis struct stat st_gen offset changed");
static_assert(offsetof(struct stat, st_birthtim) ==
                  offsetof(axiom::shim::OrbisStatLayout, st_birthtim_sec),
              "OpenOrbis struct stat st_birthtim offset changed");
static_assert(offsetof(struct stat, st_atim) ==
                  offsetof(axiom::shim::OrbisStatLayout, st_atim_sec),
              "OpenOrbis struct stat st_atim offset changed");
static_assert(offsetof(struct stat, st_ctim) ==
                  offsetof(axiom::shim::OrbisStatLayout, st_ctim_sec),
              "OpenOrbis struct stat st_ctim offset changed");

// libkernel exports. sceKernelStat/_fstat are the pair bound on hardware and
// unemups4; both write the raw 120-byte layout, not OpenOrbis struct stat.
extern "C" int sceKernelStat(const char *path, void *out);
extern "C" int _fstat(int fd, void *out);

namespace {

bool resolve_stat_path(const char *path, char *out, size_t cap,
                       const char **result)
{
    if (!path || !*path) {
        errno = path ? ENOENT : EFAULT;
        return false;
    }
    if (path[0] == '/') {
        *result = path;
        return true;
    }
    if (!axiom::shim::detail::resolve_path(path, out, cap)) {
        int guest = *axiom::shim::detail::guest_errno();
        errno = axiom::shim::detail::errno_to_host(guest);
        if (errno <= 0) errno = EINVAL;
        return false;
    }
    *result = out;
    return true;
}

}  // namespace

extern "C" int stat(const char *path, struct stat *out)
{
    if (!out) {
        errno = EFAULT;
        return -1;
    }
    char resolved[axiom::shim::detail::kPathMax];
    const char *apath = path;
    if (!resolve_stat_path(path, resolved, sizeof(resolved), &apath))
        return -1;

    unsigned char raw[256] = {};
    errno = 0;
    int rc = sceKernelStat(apath, raw);
    if (rc != 0) {
        errno = axiom::shim::orbis_errno_from_kernel(rc, errno);
        return -1;
    }
    axiom::shim::OrbisStatLayout tmp;
    axiom::shim::raw_stat_to_orbis(raw, &tmp);
    memcpy(out, &tmp, sizeof(tmp));
    return 0;
}

extern "C" int fstat(int fd, struct stat *out)
{
    if (!out) {
        errno = EFAULT;
        return -1;
    }
    unsigned char raw[256] = {};
    errno = 0;
    int rc = _fstat(fd, raw);
    if (rc != 0) {
        errno = axiom::shim::orbis_errno_from_kernel(rc, errno);
        return -1;
    }
    axiom::shim::OrbisStatLayout tmp;
    axiom::shim::raw_stat_to_orbis(raw, &tmp);
    memcpy(out, &tmp, sizeof(tmp));
    return 0;
}

extern "C" int lstat(const char *path, struct stat *out)
{
    // PS4 title filesystems have no symlinks; follow the path's stat instead
    // of libc.a's fstatat ENOSYS stub.
    return stat(path, out);
}

extern "C" int fstatat(int dirfd, const char *path, struct stat *out,
                       int flags)
{
    if (!out || !path) {
        errno = EFAULT;
        return -1;
    }
    if (flags & AT_EMPTY_PATH) {
        if (!*path) return fstat(dirfd, out);
    }
    if (path[0] == '/' || dirfd == AT_FDCWD) return stat(path, out);
    // Keep the SDK's ENOSYS for dirfd-relative paths rather than silently
    // answering about the wrong file (same policy as orbis-compat).
    errno = ENOSYS;
    return -1;
}
#endif  // AXIOM_ORBIS
