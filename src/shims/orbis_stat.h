// Axiom - OpenOrbis struct stat layout and raw PS4 kernel stat translation.
//
// libkernel's stat/fstat write the 120-byte FreeBSD amd64 pre-ino64 layout,
// while code compiled with the OpenOrbis SDK reads the 128-byte struct stat
// declared in <sys/stat.h> (mode/nlink/uid/gid/rdev and all timestamps are
// shifted, and st_size lives at 0x50 instead of 0x48).
#ifndef AXIOM_SHIMS_ORBIS_STAT_H
#define AXIOM_SHIMS_ORBIS_STAT_H

#include <stddef.h>
#include <stdint.h>

namespace axiom {
namespace shim {

// Byte-for-byte layout of the OpenOrbis SDK's <sys/stat.h> struct stat on
// x86_64 (checked against struct stat with static_assert in orbis_stat.cpp).
struct OrbisStatLayout {
    uint32_t st_dev;          // 0x00
    uint32_t st_ino;          // 0x04
    uint32_t st_mode;         // 0x08
    uint16_t st_nlink;        // 0x0c
    uint16_t __pad0;          // 0x0e
    uint32_t st_uid;          // 0x10
    uint32_t st_gid;          // 0x14
    uint32_t st_rdev;         // 0x18
    uint32_t __pad1;          // 0x1c
    int64_t st_atim_sec;      // 0x20
    int64_t st_atim_nsec;     // 0x28
    int64_t st_mtim_sec;      // 0x30
    int64_t st_mtim_nsec;     // 0x38
    int64_t st_ctim_sec;      // 0x40
    int64_t st_ctim_nsec;     // 0x48
    int64_t st_size;          // 0x50
    int64_t st_blocks;        // 0x58
    uint32_t st_blksize;      // 0x60
    uint32_t st_flags;        // 0x64
    uint32_t st_gen;          // 0x68
    uint32_t __pad2;          // 0x6c
    int64_t st_birthtim_sec;  // 0x70
    int64_t st_birthtim_nsec; // 0x78
};

static_assert(sizeof(OrbisStatLayout) == 128, "OpenOrbis struct stat size");
static_assert(offsetof(OrbisStatLayout, st_mode) == 0x08, "st_mode offset");
static_assert(offsetof(OrbisStatLayout, st_nlink) == 0x0c, "st_nlink offset");
static_assert(offsetof(OrbisStatLayout, st_uid) == 0x10, "st_uid offset");
static_assert(offsetof(OrbisStatLayout, st_atim_sec) == 0x20, "st_atim offset");
static_assert(offsetof(OrbisStatLayout, st_mtim_sec) == 0x30, "st_mtim offset");
static_assert(offsetof(OrbisStatLayout, st_ctim_sec) == 0x40, "st_ctim offset");
static_assert(offsetof(OrbisStatLayout, st_size) == 0x50, "st_size offset");
static_assert(offsetof(OrbisStatLayout, st_blocks) == 0x58, "st_blocks offset");
static_assert(offsetof(OrbisStatLayout, st_blksize) == 0x60, "st_blksize offset");
static_assert(offsetof(OrbisStatLayout, st_birthtim_sec) == 0x70,
              "st_birthtim offset");

// Translate the raw 120-byte PS4 kernel stat buffer into the caller's layout.
void raw_stat_to_orbis(const void *raw, OrbisStatLayout *out);

// Convert a libkernel return/error into an Orbis errno value. Returns 0 on
// success (rc == 0). libkernel may return an SCE error (0x80020000 |errno),
// -1 with errno set, or a negated errno.
int orbis_errno_from_kernel(int rc, int current_errno);

}  // namespace shim
}  // namespace axiom

#endif  // AXIOM_SHIMS_ORBIS_STAT_H
