# OpenOrbis host stub and ABI audit

Status: 2027-01-01, after P4 run 22 (`HttpError: SslConnectFail` after DNS,
connect, and a 1539-byte TLS ClientHello; post-result SIGSEGV at
`libroblox.so+0x2053bb3`). This document records
what the OpenOrbis v0.5.4 host
`libc.a` / `libkernel.so` actually does for the libc/syscall imports used by
the guest `libroblox.so`, which mismatches were fixed in `src/shims/`, and
which risks remain open. Console behaviour is not assumed unless stated.
The run-16 DNS, socket/cmsg/poll/ioctl and CA-bundle changes (commits
`2a6c853`, `eb012bb`, `a3d1a48`) are host/CI-verified only until run 16.

## Method and evidence

- Guest import set: 417 unique symbols from the Roblox x86_64
  `libroblox.so` dynamic symbol table (local working extraction
  `guest_imports.txt`, not committed). `tests/p1_unresolved.txt` tracks the
  P1 loader's unresolved list.
- Host evidence: OpenOrbis v0.5.4
  `$OO_PS4_TOOLCHAIN/lib/libc.a` archive members were extracted and
  disassembled with `llvm-objdump -dr --no-show-raw-insn`; dynamic exports of
  `$OO_PS4_TOOLCHAIN/lib/libkernel.so` were read with `llvm-nm -D`.
  "Real" below means the object has a real implementation or the symbol is a
  `libkernel.so` export. "Stub" means the disassembled body only sets host
  errno to `0x4e` (FreeBSD `ENOSYS`) / returns `-1` or otherwise discards its
  result. An empty `libc.a` member is noted because the link then resolves
  the symbol from `libkernel.so`.
- Build/link check: local `build/obj/axiom.elf` (1,230,280 bytes, 2026-12-26
  19:40) linked with `-lc -lkernel -lc++`; `llvm-nm` showed `U sceKernelStat`,
  `U _fstat`, `U _fstatfs`, `U sceKernelFutimes` and weak `fstatfs`.
- Host tests: `make -C tests run` compiled all shim sources with
  `-Wl,--wrap=lstat -Wl,--wrap=readlink` so the host `lstat`/`readlink` calls
  model the console's always-`ENOSYS` libc stubs. All five host binaries pass
  (`shims_host_test` with coverage 505/505 P1 imports, `fake_jni_host_test`,
  `loader_host_test`, `asset_layout_host_test`, `signal_guard_host_test`);
  the run-16 additions (`2a6c853`, `eb012bb`, `a3d1a48`) inject a resolver
  backend and mock kernel ABI tables for deterministic tests.
- Private files `/data/axiom/logs/P4.log` (run 8 and later runs; run 15 was
  used for the 2026-12-28 update) and `P4.heartbeat` are evidence only, never
  committed.

## Run 8 failure and fix

Run 8 (`P4.log` line 2730) ended with:

```
RBXCRASH: UnhandledException (N5boost10filesystem16filesystem_errorE
boost::filesystem::status: Function not implemented: "/")
```

The line before it was `setAssetFolder /data/axiom/assets`. Static trace of
the guest: `boost::filesystem::status` at `libroblox.so+0x2199f6f` calls
`lstat@plt` at `0x2199fae` with `"/"`. In OpenOrbis `libc.a`, `lstat.lo` is:

```
lstat64:  mov %rsi,%rdx ; mov %rdi,%rsi ; mov $0xffffff9c,%edi
          mov $0x100,%ecx ; jmp fstatat
```

and `fstatat.lo` writes host errno `0x4e` (`ENOSYS`, 78 on FreeBSD) and
returns `-1`. Axiom's old direct mapping exposed that host errno as guest
`AX_ENOSYS` (38), hence `"Function not implemented"`.

Fix in `src/shims/libc_shims.cpp` / `src/shims/bionic_abi.cpp` /
`src/shims/internal.h`:

- `stat`/`lstat` on Orbis now call `sceKernelStat(path, raw)`; `fstat` calls
  `_fstat(fd, raw)`. Both write the kernel's 120-byte raw FreeBSD amd64
  pre-ino64 `stat`, not OpenOrbis's declared `struct stat`.
- `detail::raw_stat_to_guest` translates the raw bytes by offset
  (`orbis-compat` reference `include/orbis_stat.h` / `src/orbis_stat.cpp`,
  commit `6922a7b6f4291a28edd239f1a4db50ed7aa00359`): dev `0x00` u32, ino
  `0x04` u32, mode `0x08` u16, nlink `0x0a` u16, uid `0x0c` u32, gid `0x10`
  u32, rdev `0x14` u32, atim `0x18` (sec/nsec at `0x18`/`0x20`), mtim `0x28`/
  `0x30`, ctim `0x38`/`0x40`, size `0x48` i64, blocks `0x50` i64, blksize
  `0x58` u32. Errors from the kernel (`0x8002xxxx` = `0x8002_0000 | FreeBSD
  errno`, or POSIX `-1` + host errno) go through `set_guest_errno_from_sce`
  and `errno_to_guest`.
- Delete the direct map of `stat`/`lstat`/`fstat` relying on OpenOrbis
  `struct stat`; host builds still use `::stat` / `::lstat` / `::fstat` with
  `stat_to_guest`, and host `lstat` falls back to `::stat` when the wrapped
  host `lstat` returns `ENOSYS` (modelling console non-symlink behavior).
- `readlink` under `ENOSYS` now returns guest `EINVAL` for an existing
  non-symlink and the `stat` error for a missing path instead of leaking host
  `ENOSYS`; `realpath` resolves components itself and never calls host
  `realpath`. Both are covered by host tests (`stat("/")`, `lstat("/")`,
  `realpath("/")`, missing-path `ENOENT`, wrapped `readlink` `EINVAL`,
  crafted 120-byte raw `stat` translation, `statvfs("/")`, `fstat` on `.`,
  directory `remove`).

## Host import audit table

Guest imports are grouped by behaviour. "Unverified on console" means only
host tests/static evidence exist; the next console log must confirm it.

### File, path and directory calls

| Guest import | OpenOrbis host evidence | Axiom behaviour / status |
| --- | --- | --- |
| `stat` | `libc.a/stat.lo` defines `stat64` as a tail jump to `stat` (exported by `libkernel.so`); `libkernel.so` also exports `sceKernelStat`; the declared `struct stat` layout differs from the raw kernel stat | Axiom `stat_path` uses `sceKernelStat` + raw translation, path resolved against guest cwd; host-tested |
| `lstat` | `libc.a/lstat.lo` tails to `fstatat`, which is an unconditional `ENOSYS` stub; `libkernel.so` also exports `lstat` | Axiom maps to `sceKernelStat` (PS4 has no symlinks); `"/"` host test passes; symlink distinction is an assumption |
| `fstat` | `libc.a/fstat.lo` tails to `_fstat`; `libkernel.so` exports `_fstat` | Axiom uses `_fstat` + raw translation; host test opens `.` and checks `S_IFDIR` |
| `getcwd` | `libc.a/getcwd.lo` always returns NULL; sets host `ENOSYS` (`0x4e`) for non-NULL buf/size or `EINVAL` (`0x16`) for size 0; no `libkernel.so` export | Guest cwd state in shim; Linux `NULL/0` allocation, `NULL/size`, `ERANGE`, `EINVAL`; host-tested and no longer depends on host cwd |
| `readlink`, `__readlink_chk` | `libc.a/readlink.lo` writes host `0x4e` (`ENOSYS`) and returns -1; no `libkernel.so` export | `readlink_path` falls back to `stat`: existing non-symlink -> guest `EINVAL`, missing -> guest `ENOENT`; host test wraps `readlink` to ENOSYS and checks both |
| `realpath` | `libc.a/realpath.lo` uses open/fstat/stat/readlink; host `readlink` is an ENOSYS stub, so symlink/proc paths fail; no `libkernel.so` export | Component-walking `realpath_guest` using host `lstat`/`readlink` shims; `realpath("/")`, relative paths and heap output host-tested; Orbis symlinks unverified (PS4 filesystems normally have none) |
| `statvfs` | `libc.a/statvfs.lo` opens path and calls `statfs` into a 0x928-byte stack temp, discards the temp, returns 0; `fstatvfs` similarly calls `_fstatfs` into a temp and never fills its argument; `libkernel.so` exports `_fstatfs` (and `fstatfs` resolves weak `__fstatfs -> _fstatfs`) | Axiom under `AXIOM_ORBIS` opens file, calls `fstatfs` (weak to `_fstatfs`), closes, fills Bionic `StatVfs` (`f_bsize`, `f_frsize=f_bsize`, blocks/free/avail/files/ffree/f_fsid/f_namemax; `f_flag=0`); host test checks `/`; raw `_fstatfs` layout and flags unverified on console |
| `utime` | `libc.a/utime.lo` builds timespecs and jumps `utimensat`, which is an unconditional `ENOSYS` stub | Under `AXIOM_ORBIS` Axiom resolves path, opens `O_RDONLY`, calls `sceKernelFutimes(fd, timeval[2])`, closes, translates errors; host test calls both `utime`/`utimes` and checks missing path; kernel timeval layout/time permission unverified on console |
| `utimes` | `libc.a/utimes.lo` jumps `__futimesat` -> `utimensat` stub (`ENOSYS`) | Same `sceKernelFutimes` path; host side uses host `utimes` |
| `remove` | `libc.a/remove.lo` calls `unlink` and only retries `rmdir` when host errno == `EISDIR` (`0x15`); PS4 kernel can report `EPERM` for directories | Axiom `stat`s first and calls `rmdir` for directories / `unlink` otherwise; host test removes a directory |
| `opendir`, `readdir`, `closedir` | `libc.a/opendir` uses host `open`; `readdir` uses `getdents` (`libkernel.so` exports `getdents`); `closedir` closes and frees; OpenOrbis's FreeBSD `dirent` has `d_namlen`/`d_fileno` | Axiom resolves paths and translates into Bionic `Dirent`; under `AXIOM_ORBIS` copies `d_fileno`, `d_namlen` bytes and null-terminates; host test opens a directory; console dirent check pending |
| `open`, `__open_2`, `close`, `read`, `write`, `pread`, `pread64`, `pwrite`, `lseek` | `libc.a/open.lo` uses libkernel `_open` plus `fcntl`; other calls resolve directly to `libkernel.so` wrappers (`_read`, `_write`, `_open`, ...) | Axiom resolves guest-relative paths, translates Bionic open flags/modes, records fd paths, emulates eventfd fds, captures guest errno; host tests exercise open/close/read/write (via stdio) and path ops; pread/pwrite are wrapper-only |
| `ftruncate`, `fsync`, `fchmod` | `ftruncate.lo` tails to `ftruncate`; empty libc members resolve to `libkernel.so` exports for `fsync`/`fchmod` (real kernel wrappers) | Axiom wrappers call host and capture guest errno; no dedicated host test for success path beyond build |
| `fchown` | `libc.a/fchown.lo` is an unconditional `ENOSYS` stub; no `libkernel.so` export (`chown` same) | Axiom wrapper captures guest `ENOSYS`, logs once; ownership changes remain unsupported (open risk) |
| `mkdir`, `rmdir`, `unlink`, `rename`, `access`, `chdir`, `fchdir` | `mkdir/rmdir/unlink/rename/access/chdir` resolve to `libkernel.so` exports; `libc.a/fchdir.lo` is an `ENOSYS` stub with no `libkernel.so` export | Axiom resolves paths, captures errno; `chdir`/`fchdir` update guest cwd only and `fchdir` uses `fstat_fd` + recorded fd path (falls back to `/proc/self/fd`); host tests cover all and fchdir errors/success |
| `fcntl` | `libc.a/fcntl.lo` calls libkernel `_fcntl` (real), with extra close handling | Axiom maps guest commands; `F_GETLK`/`F_SETLK`/`F_SETLKW` deferred with guest `ENOSYS`, logged once per command; unknown commands `EINVAL`, logged once per command; `F_DUPFD_CLOEXEC` emulated via host `F_DUPFD` + `F_SETFD(FD_CLOEXEC)` (`eb012bb`). `F_SETFL` strips access mode/non-settable flags (`4589166`) and run 21 lines 650-660 proved the console still rejects it with `EACCES=13` on a TCP socket (`arg=0x802`); the shim now keeps a per-fd shadow socket state, tries host `F_SETFL`, then FreeBSD-shaped `FIONBIO`, then falls back to shadow with `MSG_DONTWAIT` injection and logs `method=fcntl|fionbio|shadow`. `F_GETFL` overlays the authoritative shadow non-block bit for tracked sockets. Host tests use `-Wl,--wrap=fcntl/ioctl` to model both console refusals; console method unverified until run 22. |
| `ioctl` | `libc.a/ioctl.lo` tails to libkernel `_ioctl` (real); OpenOrbis headers declare Linux-shaped `FIONBIO`/`FIONREAD` values | Axiom handles guest `FIONBIO` through the shared non-blocking helper (`F_SETFL` -> `FIONBIO 0x8004667e` -> shadow, logging `method=`) and `FIONREAD` via the FreeBSD-shaped Orbis request `0x4004667f`; host builds keep `TIOCGWINSZ`/`TIOCSWINSZ`; Orbis `SIOCGIF*` and other requests return guest `ENOTTY` and log once per request (`eb012bb`); console `FIONBIO` acceptance remains unverified |
| `posix_fallocate` | `libc.a/posix_fallocate.lo` is an unconditional `-1`/`ENOSYS` stub; no `libkernel.so` export | New wrapper `axiom_posix_fallocate` returns a guest error number (Bionic/POSIX contract) and logs once on Orbis ENOSYS; actual block allocation remains unsupported (open risk); host test checks valid case returns 0 |

### Memory and mapping

| Guest import | OpenOrbis host evidence | Axiom behaviour / status |
| --- | --- | --- |
| `mmap`, `munmap`, `mprotect`, `madvise` | `libc.a` members tail to `libkernel.so` exports `mmap`/`munmap`/`mprotect`/`madvise` (real wrappers) | Axiom wrappers translate Bionic flags, normalize anonymous `fd=-1/off=0` for FreeBSD `MAP_ANON`, enforce 16 KB Orbis alignment, track mappings and log failures; host tests wrap `mmap` with the FreeBSD anonymous contract; run 8 showed 16 bounded `mmap fail` lines for 1 GiB requests, all `flags=0x4022` (regular fallback, `MAP_NORESERVE` dropped, host `errno=22`) and non-fatal (Task 3 analysis in `docs/PHASE4-JNI.md`) |
| `mlock`, `msync` | empty `libc.a` members; both are `libkernel.so` exports | Directly mapped; no wrapper/errno capture (open risk on failure) |
| `mremap` | `libc.a/mremap.lo` is an `ENOSYS` stub; no `libkernel.so` export | Axiom `axiom_mremap` copies into a new anonymous mapping and unmaps old (no move/resize optimization); not a fully general mremap |

### Process, system and time calls

| Guest import | OpenOrbis host evidence | Axiom behaviour / status |
| --- | --- | --- |
| `syscall` | `libc.a/syscall.lo` is an unconditional `-1`/`ENOSYS` stub; no `libkernel.so` export | Axiom handles only Linux numbers 186 (`gettid`), 39 (`getpid`), 110 (`getppid`), 102 (`getuid`), 107 (`geteuid`); every other number returns guest `ENOSYS` and logs once per number |
| `sysconf` | `libc.a/sysconf.lo` is real (uses `getrlimit`, `getrlimit`-style host calls, `sceKernelGetDirectMemorySize`, `cpuset_getaffinity`); `libkernel.so` exports `sysconf` | Axiom maps 9 guest selectors (`ARG_MAX`, `PAGESIZE`, `PAGE_SIZE`, `PHYS_PAGES`, `AVPHYS_PAGES`, `NPROCESSORS_CONF`, `NPROCESSORS_ONLN`, `OPEN_MAX`, `CLK_TCK`); unknown selector logs once and returns `-1` (no guest errno set) |
| `prctl` | `libc.a/prctl.lo` marshals varargs then unconditionally sets host errno `0x4e` (`ENOSYS`) and returns -1; no `libkernel.so` export | Axiom handles PR_SET_NAME/PR_GET_NAME/PR_SET_DUMPABLE/PR_SET_PDEATHSIG/PR_SET_KEEPCAPS/PR_SET_TIMERSLACK; others return guest `EINVAL` and log once per option. Run 8 logged `prctl(1398164801)` 140 times (PR_SET_VMA_ANON_NAME), `41`/`42` once; callers continued, so treated as non-fatal; log-once now prevents spam |
| `uname` | `libc.a/uname.lo` is an unconditional `ENOSYS` stub; no `libkernel.so` export | Axiom returns Bionic `UtsName` "Android"/"localhost"/"3.10.0"/"x86_64" without host call; no host test |
| `sysinfo` | `libc.a/sysinfo.lo` is an unconditional `ENOSYS` stub; no `libkernel.so` export | Axiom fills Bionic `SysInfo` from `clock_gettime`/`sysconf`, `mem_unit=1`, `procs=1`; no host test |
| `gethostname` | `libc.a/gethostname.lo` calls `uname`, whose libc instance is an `ENOSYS` stub; no `libkernel.so` export | Fixed wrapper returns "localhost" (matching `uname`), `EINVAL` for null/0, `ENAMETOOLONG` for short buffer; host-tested |
| `fork`, `execv`, `execve`, `system` | Axiom never calls host libc for these imports; they are refused by design | Axiom returns guest `ENOSYS` and logs once per name; `system` same; no process creation on console |
| `waitpid` | host libc `waitpid.lo` tail to `wait4` (libkernel export) but child processes never exist | Axiom returns `-1` with guest `ECHILD` |
| `ptrace` | `libc.a/ptrace.lo` is an `ENOSYS` stub | Axiom returns guest `ENOSYS` without logging (currently no log-once; low priority) |
| `gettid`, `getpid`, `getppid`, `getuid`, `geteuid` | `gettid` has no libc object/kernel export on OpenOrbis; `getpid/getppid/getuid/geteuid` and `getpriority/setpriority` are `libkernel.so` exports | `gettid` returns the Axiom thread pointer value (as `pthread_self()`); identity calls map to host wrappers; host test not individually added |
| `sched_get_priority_max/min`, `sched_setscheduler`, `sched_getscheduler`, `sched_getparam`, `sched_getcpu` | `sched_getcpu.lo` is an `ENOSYS` stub; some scheduler symbols are libc `__syscall_ret` wrappers or libkernel exports (`sched_get_priority_min`/kernel) | Axiom translates guest policies and returns 0 for `sched_getcpu` when `SYS_getcpu` unavailable; errors captured on wrappers; `sched_getcpu` never fails on Orbis |
| `mallinfo`, `tcgetattr`, `tcsetattr` | `mallinfo` has no libc/kernel export; `tcgetattr`/`tcsetattr` libc call host `ioctl` and libc/kernel exports exist | `mallinfo` returns zeros and logs once; `tcgetattr`/`tcsetattr` deferred `ENOSYS` and log once (Bionic termios layout differs) |
| `clock_gettime`, `clock`, `time`, `gettimeofday`, `nanosleep`, `sched_yield` | `clock_gettime`, `nanosleep`, `sched_yield` resolve to `libkernel.so`; `clock`/`time` use `clock_gettime`; `gettimeofday` libc uses `clock_gettime` | Axiom translates guest clock ids for `clock_gettime` and captures errno; `gettimeofday` is direct host mapping (real via clock_gettime); no errno capture on direct calls (open risk on failure) |
| `eventfd`, `epoll_create*`, `epoll_ctl`, `epoll_wait`, `timerfd_*` | `libc.a/eventfd.lo` is an `ENOSYS` stub; no `libkernel.so` exports; no epoll/timerfd in Orbis | Axiom emulates `eventfd` on a pipe + side table, `epoll` on `poll`, and defers `timerfd` with guest `ENOSYS` + log once |
| `getauxval` (Android) | not OpenOrbis libc; Axiom wrapper | Returns 0 for unknown types, logs once per type |
| `accept4`, `recvmmsg`, `sendmmsg` | `accept4.lo` and `recvmmsg.lo` are unconditional `ENOSYS` stubs with no `libkernel.so` export; `sendmmsg.lo` loops `sendmsg` (libkernel real) | Axiom emulates `accept4` with host `accept` + translated `SOCK_NONBLOCK`/`SOCK_CLOEXEC` flags; `SOCK_NONBLOCK` uses the shared shadow helper so a console refusal still yields guest non-blocking state; `sendmmsg`/`recvmmsg` loop guest `sendmsg`/`recvmsg` with timeout/`MSG_WAITFORONE`/`MSG_DONTWAIT` handling and shadow `MSG_DONTWAIT` injection (`eb012bb` + run-21 fix); host-tested, console-unverified |
| `socket`, `socketpair`, `send`, `recv`, `bind`, `connect`, `listen`, `accept`, `shutdown`, `getsockname`, `getpeername`, `getsockopt`, `setsockopt`, `sendto`, `recvfrom`, `sendmsg`, `recvmsg` | `libkernel.so` exports all of these (except libc `socket.lo` also has `__sys_socketex`); host `recvmmsg`/`accept4` are the only stubs among this family; `send.lo`/`recv.lo` tail to `sendto`/`recvfrom` on OpenOrbis, but explicit `send`/`recv` shim entries are now provided | Axiom translates guest sockaddr and explicitly maps guest Linux `MSG_*` flags, poll bits, `SO_*` names, `SO_ERROR` errno, and evidenced socket options to PS4/FreeBSD kernel values (`eb012bb`); unsupported/unverified options return a logged safe error; cmsgs are converted guest<->kernel or explicitly rejected. Run 21 proved the console accepts `socket(SOCK_NONBLOCK)` but `F_GETFL` did not show `O_NONBLOCK` and `F_SETFL` returned `EACCES`; sockets are now tracked per fd, send/recv/sendto/recvfrom/sendmsg/recvmsg/read/write inject guest `MSG_DONTWAIT` when shadow-non-blocking, and non-blocking STREAM `connect` returns `EINPROGRESS` while a background thread connects, stores result for `getsockopt(SO_ERROR)`, and `poll` waits for/delivers it. `poll` now throttles repeated identical no-event timeout calls with a bounded `poll-timeout-summary` line instead of flooding the 1 ms loop. Console-unverified until run 22. |
| `getaddrinfo`, `gethostbyname`, `freeaddrinfo`, `gai_strerror` | no usable Orbis libc DNS configuration; OpenOrbis resolver chain uses unavailable DNS info | Axiom resolves IPv4 through libSceNet's resolver after `sceSysmoduleLoadModuleInternal(0x8000001C)`, `sceNetInit()`, pool creation, `sceNetResolverCreate`/`StartNtoa`/`Destroy`, with a 32-entry cache (60 s success / 5 s failure), `localhost` local, Bionic `EAI_*` errors and safe `dns:` logs (`2a6c853`); host tests inject the backend; console-unverified until run 16 |

### Other import families (context for the 417-symbol guest set)

- **`pthread_*` / `sem_*`**: Bionic objects are fixed-size opaque structs;
  `libkernel.so` exports pthread implementation symbols and Axiom keeps
  side-table mappings for `pthread_mutex_t`/`cond`/`rwlock`/attrs/keys.
  Run 19 exhausted the 256-slot rwlock table; `3f65566` raises it to 1024
  slots (matching mutex capacity) while keeping bounded `ENOMEM` + diagnostic
  behavior on overflow.
  These were exercised by constructors/`JNI_OnLoad` in P4 runs 7/8; no libc
  `ENOSYS` stub found in the imported pthread wrappers.
- **`dlopen`/`dlsym`/`dlclose`/`dlerror`/`dladdr`/`dl_iterate_phdr`**:
  Axiom's own loader (`src/shims/dl_shims.cpp`), no OpenOrbis libc path.
- **`math` (`libm`)**: Axiom's `math_shims.cpp` maps 65 guest math imports
  (70 math shims registered in total) directly to OpenOrbis/libc math
  functions (same SysV floating ABI)
  plus `sincos`/`sincosf`/`finitef` wrappers. The `M_DD`/`M_FF` direct
  mappings were not individually exercised on console; coverage test only
  verifies each symbol resolves.
- **`stdio` (`fopen`, `fread`, `fwrite`, `fprintf`, ...)**: Axiom translates
  Bionic `FILE*` (`g_sF` sentinel table) to host `FILE*`; host tests exercise
  fopen/fread/fwrite/fclose; console use was seen in run 8 logs without crash.
- **Android/NDK (`__system_property_get`, `getauxval`, `AAsset*`,
  `ALooper*`, `ANativeWindow*`, `AHardwareBuffer*`)**:
  in the P1 417-symbol import list only `__system_property_get`, `getauxval`,
  `android_set_abort_message` and logging appear; `__system_property_get`
  returns a fixed property table and logs a missing name once, and
  `getauxval` logs unknown types once. The shim layer also provides
  AAsset/ALooper/ANativeWindow/AHardwareBuffer entries; `ANativeWindow_fromSurface`
  logs once and returns a fake 1280x720 window (run 15 surfaced it once and
  continued). Guest `libroblox.so` dynamic imports also include
  `ANativeWindow_fromSurface/acquire/release/getWidth/getHeight`,
  `AHardwareBuffer_acquire/release`, `eglCreateWindowSurface` and
  `eglCreatePbufferSurface`; `ANativeWindow_setFrameRateWithChangeStrategy`
  and `AHardwareBuffer_describe` appear only as strings and the registry does
  not yet define them. Real surface/window/buffer behavior is deferred to the
  graphics phase (requirements in `HANDOFF.md`). Media
  (`AMediaCodec`/`AImageReader`/`AMediaFormat`) is deferred/logged once per
  function; `timerfd`/GLES/EGL stubs log once per entry. No OpenOrbis libc
  call is used for these.
- **Locale/theme Java methods**: run 15 called
  `NativeLocaleJavaInterface.getRobloxLocale/getGameLocale` and
  `NativeUserJavaInterface.getTheme` (plus `getLocale`) once, logged
  `UNIMPLEMENTED Java method`, and startup continued through
  `setEngineSettings`/`nativeInitClientSettings`. They remain intentionally
  unimplemented rather than faked because no evidence shows they matter to the
  current blocker (`HANDOFF.md`, Task 3).
- **DNS/network (Task 1/2)**: Orbis resolves IPv4 through libSceNet after
  internal Net module load/pool setup, with cache and Bionic errors; host
  tests inject a resolver backend. Guest socket/cmsg/option/poll/ioctl ABI
  translation is implemented as detailed in the network rows above and in
  `docs/PHASE4-JNI.md` run-15 section. Console verification is pending run 16
  because run 15 stopped before sockets/TLS.

## `log_once` changes

`detail::log_once(key)` was added in `src/shims/shim_registry.cpp`
(mutex-protected 256-entry table; returns true only on first use). It is now
used by unimplemented/deferred shim diagnostics so a called shim identifies
its exact name once instead of flooding the serial log:

- `prctl` once per option; `syscall` once per number; `fcntl` once per
  command/lock; `ioctl` once per request; `clock_gettime` once per unknown
  clock; `sysconf` once; `tcgetattr`/`tcsetattr`; `system`; `fork`/`execv`/
  `execve`; `mallinfo`; `gcov` entries; `timerfd_create`/`timerfd_settime`;
  `__system_property_get` once per missing property; `getauxval` once per
  type; `ANativeWindow_fromSurface`; GLES/EGL stub once per function (each
  stub logs its own symbol name); media deferred functions once per name;
  `posix_fallocate`; `fchown`; unsupported cmsg types / unmapped socket
  options / unsupported `MSG_*` bits / Orbis ioctl requests.  New `dns:` lines
  log each real lookup result or failure (not deferred); CA install logs once
  at startup.
- Unresolved trap stubs now log the exact symbol name only on first hit while
  still incrementing the hit counter; trap-pool exhaustion logs once.

## Remaining open risks (not fixed in this batch)

1. **Console-only verification gaps**: the earlier Orbis branches in this
   audit (`sceKernelStat`/`_fstat` raw 120-byte layout, low-level
   `_fstatfs`/`statvfs` field mapping, `sceKernelFutimes`, `_fstatfs` weak
   link) were linked locally and exercised enough to reach NativeEngine
   initialization by run 15, but every new run-16 network/TLS branch remains
   unverified until its console log shows success or the exact failure line.
   Do not claim a branch passed just because it was compiled or host-tested.
2. **`lstat`/symlinks**: under `AXIOM_ORBIS`, `lstat` is `stat`; PS4
   filesystems ordinarily carry no symlinks, but a guest symlink or `/proc`
   link will resolve differently. `realpath` cannot follow console symlinks
   either because host `readlink` is an `ENOSYS` stub.
3. **`statvfs`/`_fstatfs` layout**: Axiom assumes `_fstatfs` fills the
   OpenOrbis-declared `struct statfs` layout (`f_bsize` int64, `f_blocks`...
   `f_namemax` u32) and sets `f_flag=0`, `f_frsize=f_bsize`; only console
   print/test will confirm. `fstatfs` resolution relies on weak `__fstatfs`
   in `libc.a` referencing `_fstatfs` (verified in local ELF undefined list,
   not run on console).
4. **`utime`/`utimes` timeval ABI**: `sceKernelFutimes` expects Orbis kernel
   `OrbisKernelTimeval[2]`; Axiom passes host `struct timeval[2]` (long sec/
   usec). Host tests pass through host `utime`/`utimes`, not `sceKernelFutimes`;
   console verification pending.
5. **`fchown`/`chown` and `posix_fallocate`**: OpenOrbis has only `ENOSYS`
   stubs and no kernel export. `fchown` and `posix_fallocate` now fail with
   guest `ENOSYS` (and log once) rather than crashing; ownership changes and
   block preallocation are not implemented.
6. **Network ABI console verification (`2a6c853`, `eb012bb`, `a3d1a48`)**:
   the libSceNet resolver sequence, timeout/error mapping, DNS cache, socket
   option/flag translations, cmsg conversion, `accept4`/`mmsg` loops, poll
   bit mapping, and CA bundle copy are host-tested and cross-compiled but not
   console-verified. Run 16's `dns:`/`net:`/`P4 TLS CA bundle:` lines decide
   the next concrete failure. The CA copy also requires the user's console to
   have `/data/axiom/assets/ssl/cacert.pem`; otherwise startup logs
   `P4 TLS CA bundle: NOT installed`.
7. **Socket option / cmsg coverage limits**: only explicitly evidenced
   mappings are applied (`SO_*` names, `SO_ERROR`, `TCP_NODELAY`,
   `IPV6_V6ONLY` 26->27); unverified TCP/IP/IPv6 options and unsupported cmsg
   types (`SCM_RIGHTS`, `UDP_SEGMENT`) return logged failures rather than
   passing raw values. Orbis FreeBSD ioctl request numbers remain
   kernel-unverified beyond the conservative `FIONBIO`/`FIONREAD` handling.
   See run-15 section of `docs/PHASE4-JNI.md`.
8. **`fcntl` locks and `ioctl` coverage**: POSIX record locks are deferred
   with `ENOSYS`; `F_GETFL`/`F_SETFL` flags and `F_DUPFD_CLOEXEC` are
   translated/emulated; `ioctl` handles `FIONBIO`/`FIONREAD` and host
   `TIOCGWINSZ`/`TIOCSWINSZ` plus host `SIOCGIF*`, while Orbis `SIOCGIF*` and
   unknown requests return `ENOTTY` with a log; terminal attributes
   (`tcgetattr`/`tcsetattr`) are deferred. Terminal/console ioctls will need
   later work if Roblox queries them.
   `writev`/`poll`/`select` now capture/translate guest errno and poll bits;
   `epoll` emulation uses the same translated bits.
9. **`syscall` / `sysconf`/`prctl` limits**: only five Linux syscall numbers
   are handled; unknown `sysconf` selectors return -1 without guest errno;
   `prctl` handles a small allowlist (THP/VMA naming options return EINVAL
   but callers continued in run 8). New options will only log once, so a
   missing feature can be silent after the first line.
10. **`gethostname` fixed, but host identity/name calls**: viewer only checks
    `gethostname`/`uname`; `if_nametoindex`/`if_indextoname` rely on host
    socket/ioctl path and console behavior is unverified.
11. **Android/media/net/GLES deferrals**: `AMediaCodec`/`AImageReader`/
    `AMediaFormat` (partly implemented), `AAsset`, `ALooper`, `ANativeWindow`
    stub (fake 1280x720; run 15 did not block on it), `AHardwareBuffer` no-op
    acquire/release, `timerfd`, GLES/EGL all return stub/deferred results;
    these are later-phase/graphics work and are not expected to work yet.
    `ANativeWindow_setFrameRateWithChangeStrategy` and
    `AHardwareBuffer_describe` are not yet in the shim registry. Real
    `Surface`/window/buffer behavior and lifecycle wiring are documented in
    `HANDOFF.md` for the graphics phase. Locale/theme Java methods are also
    deliberately deferred (run-15 evidence shows startup continued past
    them). `AAsset` and OpenSLES/OpenMAXAL not exposed by the P1 import list
    are similarly unimplemented.
12. **Math/pthread/stdio individual coverage**: only resolution/coverage and
    host tests exist; large families (especially the 65 math imports and pthread
    deadline paths) have not each been exercised on console.
13. **AVX2 gate remains open** (unchanged; `docs/S4-avx2-dispatch-20261223.md`).
14. **Axiom host-side code bypasses the guest shims**: `src/android/fake_jni.cpp`
    calls OpenOrbis libc `stat`/`access`/`open`/`opendir`/`readdir`/`remove`
    directly for `java.io.File` and `AssetManager` instead of going through
    the guest shims. The OpenOrbis `struct stat` declaration disagrees with
    the raw kernel stat layout used by `libkernel.so`, so `File.length()` and
    other `stat`-backed queries are a known layout risk; the host-side
    `stat` call is also visible as `U stat` in the local ELF and was not
    changed in this file/path batch. Audit/fix before guest code depends on it.

## Run-22 update (2027-01-01)

- Console facts (file `/storage/emulated/0/Axiom Logs File/P4.log`, 802 lines,
  sha256 `4b3edbe8df72f1f938fc7de7e32d87d167d2d17bcb8979b6670ca319ee4170f6`):
  CA bundle installed (line 6); DNS resolved
  `clientsettingscdn.roblox.com` to `143.204.4.63` (line 532); fds 33/34
  used shadow non-blocking (`fcntl ... method=shadow`, lines 554/572), sync
  connect succeeded (lines 556/573), each sent 1539 bytes (lines 561/578),
  then each received exactly a 5-byte header plus 2 payload bytes (lines
  596-597 and 740-741).  Both fetches reported `HttpError: SslConnectFail`
  (lines 603/743-744).  The 5+2 shape is consistent with a TLS fatal alert,
  but its bytes were not logged in run 22.
- Commit `0447f7c` adds per-fd, per-direction bounded TLS record parsing in
  `net_shims.cpp` (stream sockets only): logs 5-byte record headers, decodes
  alert level/description including split 5+2 delivery, and hex-dumps only
  the first ClientHello (2048-byte cap) with SNI/version/random summary; it
  never logs application-data payloads.  Entropy source/fallback is logged
  once and `arc4random_buf` now fills arbitrary sizes in <=256-byte
  `getentropy` chunks.  Host tests cover stream-only filtering, split alerts,
  writev/sendmsg iovec observation, exact bytes, and no app-data dump.
- Commit `187350c` makes `install_ca_bundle` attempt source/parent/destination
  chmod repairs, prints one standalone chmod command when permission denial
  remains, and logs startup UTC/monotonic time.  Run 22's post-result SIGSEGV
  (`fault address=0xb0`, `rip=libroblox.so+0x2053bb3`, `rax=0`) matches guest
  `call qword ptr [rax+0xb0]` during `__cxa_atexit` destructor teardown of
  partially initialized guest state; P4 now flushes logs and `_exit(0)`s
  directly via `finish_probe()` without running guest destructors.
- Still console-unverified until run 23: the alert bytes, ClientHello
  SNI/random, entropy log, permission self-heal path, and destructor-skip
  exit.  No Linux ClientHello capture has been supplied, so no comparison is
  claimed.

## Unverified console assumptions

- PS4 kernel `sceKernelStat`/`_fstat` returns the same 120-byte raw layout and
  `0x8002xxxx` error encoding assumed from orbis-compat; host tests model the
  raw translation, while run 15 only proves the earlier startup path got past
  its file checks, not every stat variant.
- `/data/axiom/files` exists and is writable for default cwd (fallback chain
  `/data/axiom/files` -> `/data/axiom/cache` -> `/data/axiom`); P4 creates
  `/data/axiom/files`/`cache` in setup per prior handoff.
- `/` is a normal directory accessible to `open`/`stat`/`statvfs` under the
  process sandbox; host Termux denies `O_DIRECTORY` open on `/` (why the test
  opens `.` for fstat), so console root access is not yet verified for
  `statvfs("/")` aside from run 8 reaching `lstat("/")`.
- `sceKernelFutimes` accepts host `struct timeval` layout and works on
  ordinary files opened `O_RDONLY`; `_fstatfs` fills OpenOrbis `struct statfs`
  as declared.
- Run 8 private logs were supplied by the user from the console; the exact
  artifact `.pkg` hash for each run must still be matched from CI before
  claiming which build produced a log.
