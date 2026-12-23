// Axiom - Bionic guest ABI definitions (Phase 2).
//
// The guest is an Android x86_64 binary: it was compiled against Bionic
// headers, so structures it hands to libc have Bionic layouts and constants
// have Bionic values.  The host is Orbis (FreeBSD/musl).  This header defines
// the guest-side view used by the shims; every layout is checked against
// bionic_abi_gen.h, which tools/gen_abi.py generates from the NDK headers.
//
// Rule for this file: only guest ABI.  Host types never appear here, and the
// shims never reinterpret a guest pointer as a host structure.
#ifndef AXIOM_SHIMS_BIONIC_ABI_H
#define AXIOM_SHIMS_BIONIC_ABI_H

#include <stddef.h>
#include <stdint.h>

#include "bionic_abi_gen.h"

namespace axiom {
namespace bionic {

// ----------------------------------------------------------------------
// Constants (AX_* comes from the generated header)
// ----------------------------------------------------------------------
constexpr size_t kFileSize = AX_SIZEOF_FILE;  // struct __sFILE, 152 on LP64
constexpr size_t kFileCount = 3;               // __sF[0..2] = in/out/err

// Bionic struct stat, x86_64 (kernel stat64 layout).
struct Stat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint64_t st_nlink;
    uint32_t st_mode;
    uint32_t st_uid;
    uint32_t st_gid;
    uint32_t __pad0;
    uint64_t st_rdev;
    int64_t st_size;
    int64_t st_blksize;
    int64_t st_blocks;
    int64_t st_atim_sec;
    int64_t st_atim_nsec;
    int64_t st_mtim_sec;
    int64_t st_mtim_nsec;
    int64_t st_ctim_sec;
    int64_t st_ctim_nsec;
    int64_t __reserved[3];
};

// Bionic struct dirent, x86_64.
struct Dirent {
    uint64_t d_ino;
    int64_t d_off;
    uint16_t d_reclen;
    uint8_t d_type;
    char d_name[256];
};

// Bionic struct addrinfo.  Note the Bionic field order: ai_canonname comes
// BEFORE ai_addr (the opposite of musl/glibc), so this structure is always
// converted, never cast.
struct AddrInfo {
    int ai_flags;
    int ai_family;
    int ai_socktype;
    int ai_protocol;
    uint32_t ai_addrlen;
    char *ai_canonname;
    struct sockaddr *ai_addr;
    struct AddrInfo *ai_next;
};

// Bionic struct sigaction (32 bytes on x86_64).
struct SigAction {
    int sa_flags_bits;
    void (*sa_handler_fn)(int);
    uint64_t sa_mask_bits;
    void (*sa_restorer_fn)(void);
};

// Bionic stack_t.
struct Stack {
    void *ss_sp;
    int ss_flags;
    int __pad;
    size_t ss_size;
};

// Bionic struct statvfs.
struct StatVfs {
    uint64_t f_bsize;
    uint64_t f_frsize;
    uint64_t f_blocks;
    uint64_t f_bfree;
    uint64_t f_bavail;
    uint64_t f_files;
    uint64_t f_ffree;
    uint64_t f_favail;
    uint64_t f_fsid;
    uint64_t f_flag;
    uint64_t f_namemax;
    uint64_t __spare[3];
};

// Bionic struct sysinfo (Linux layout).
struct SysInfo {
    int64_t uptime;
    uint64_t loads[3];
    uint64_t totalram;
    uint64_t freeram;
    uint64_t sharedram;
    uint64_t bufferram;
    uint64_t totalswap;
    uint64_t freeswap;
    uint16_t procs;
    uint16_t __pad;
    uint32_t __pad2;
    uint64_t totalhigh;
    uint64_t freehigh;
    uint32_t mem_unit;
    uint32_t __reserved;
};

// Bionic struct epoll_event is packed (12 bytes on x86_64).
struct __attribute__((packed)) EpollEvent {
    uint32_t events;
    uint64_t data;
};

// Bionic struct utsname: six 65-byte fields.
struct UtsName {
    char sysname[65];
    char nodename[65];
    char release[65];
    char version[65];
    char machine[65];
    char domainname[65];
};

// ----------------------------------------------------------------------
// Compile-time checks against the generated NDK facts.
// ----------------------------------------------------------------------
static_assert(sizeof(Stat) == AX_SIZEOF_STAT, "bionic struct stat size");
static_assert(offsetof(Stat, st_dev) == AX_OFF_STAT_ST_DEV, "stat.st_dev");
static_assert(offsetof(Stat, st_ino) == AX_OFF_STAT_ST_INO, "stat.st_ino");
static_assert(offsetof(Stat, st_nlink) == AX_OFF_STAT_ST_NLINK, "stat.st_nlink");
static_assert(offsetof(Stat, st_mode) == AX_OFF_STAT_ST_MODE, "stat.st_mode");
static_assert(offsetof(Stat, st_uid) == AX_OFF_STAT_ST_UID, "stat.st_uid");
static_assert(offsetof(Stat, st_gid) == AX_OFF_STAT_ST_GID, "stat.st_gid");
static_assert(offsetof(Stat, st_rdev) == AX_OFF_STAT_ST_RDEV, "stat.st_rdev");
static_assert(offsetof(Stat, st_size) == AX_OFF_STAT_ST_SIZE, "stat.st_size");
static_assert(offsetof(Stat, st_blksize) == AX_OFF_STAT_ST_BLKSIZE, "stat.st_blksize");
static_assert(offsetof(Stat, st_blocks) == AX_OFF_STAT_ST_BLOCKS, "stat.st_blocks");
static_assert(offsetof(Stat, st_atim_sec) == AX_OFF_STAT_ST_ATIME, "stat.st_atime");
static_assert(offsetof(Stat, st_mtim_sec) == AX_OFF_STAT_ST_MTIME, "stat.st_mtime");
static_assert(offsetof(Stat, st_ctim_sec) == AX_OFF_STAT_ST_CTIME, "stat.st_ctime");

static_assert(sizeof(Dirent) == AX_SIZEOF_DIRENT, "bionic struct dirent size");
static_assert(offsetof(Dirent, d_name) == AX_OFF_DIRENT_D_NAME, "dirent.d_name");
static_assert(offsetof(Dirent, d_type) == AX_OFF_DIRENT_D_TYPE, "dirent.d_type");

static_assert(sizeof(AddrInfo) == AX_SIZEOF_ADDRINFO, "bionic struct addrinfo size");
static_assert(offsetof(AddrInfo, ai_canonname) == AX_OFF_ADDRINFO_AI_CANONNAME, "addrinfo.ai_canonname");
static_assert(offsetof(AddrInfo, ai_addr) == AX_OFF_ADDRINFO_AI_ADDR, "addrinfo.ai_addr");
static_assert(offsetof(AddrInfo, ai_next) == AX_OFF_ADDRINFO_AI_NEXT, "addrinfo.ai_next");

static_assert(sizeof(SigAction) == AX_SIZEOF_SIGACTION, "bionic struct sigaction size");
static_assert(offsetof(SigAction, sa_flags_bits) == AX_OFF_SIGACTION_SA_FLAGS, "sigaction.sa_flags");
static_assert(offsetof(SigAction, sa_handler_fn) == AX_OFF_SIGACTION_SA_HANDLER, "sigaction.sa_handler");
static_assert(offsetof(SigAction, sa_mask_bits) == AX_OFF_SIGACTION_SA_MASK, "sigaction.sa_mask");

static_assert(sizeof(Stack) == AX_SIZEOF_STACK_T, "bionic stack_t size");
static_assert(offsetof(Stack, ss_size) == AX_OFF_STACK_T_SS_SIZE, "stack_t.ss_size");

static_assert(sizeof(StatVfs) == AX_SIZEOF_STATVFS, "bionic struct statvfs size");
static_assert(offsetof(StatVfs, f_flag) == AX_OFF_STATVFS_F_FLAG, "statvfs.f_flag");

static_assert(sizeof(SysInfo) == AX_SIZEOF_SYSINFO, "bionic struct sysinfo size");
static_assert(offsetof(SysInfo, mem_unit) == AX_OFF_SYSINFO_MEM_UNIT, "sysinfo.mem_unit");

static_assert(sizeof(EpollEvent) == AX_SIZEOF_EPOLL_EVENT, "bionic epoll_event size");
static_assert(AX_SIZEOF_PTHREAD_MUTEX_T > 0 && AX_SIZEOF_PTHREAD_COND_T > 0,
              "pthread sizes generated");

// pthread objects are opaque to the guest: the shim stores a slot index
// inside the first bytes, so only the size matters.
constexpr size_t kMutexSize = AX_SIZEOF_PTHREAD_MUTEX_T;
constexpr size_t kCondSize = AX_SIZEOF_PTHREAD_COND_T;
constexpr size_t kRwlockSize = AX_SIZEOF_PTHREAD_RWLOCK_T;
constexpr size_t kAttrSize = AX_SIZEOF_PTHREAD_ATTR_T;
constexpr size_t kMutexAttrSize = AX_SIZEOF_PTHREAD_MUTEXATTR_T;
constexpr size_t kCondAttrSize = AX_SIZEOF_PTHREAD_CONDATTR_T;
constexpr size_t kRwlockAttrSize = AX_SIZEOF_PTHREAD_RWLOCKATTR_T;
constexpr size_t kSemSize = AX_SIZEOF_SEM_T;

}  // namespace bionic
}  // namespace axiom

#endif  // AXIOM_SHIMS_BIONIC_ABI_H
