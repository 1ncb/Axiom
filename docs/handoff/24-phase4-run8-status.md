# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING FOR CONSOLE RUN 9 (CI artifact ready)**

## Summary
P4 run 8 (supplied `~/P4.log`, 2,730 lines; `~/P4.heartbeat`, 16
lines) confirmed the run-7 getcwd/path-resolution fix: all `2378/2378`
constructors ran, `JNI_OnLoad` returned `0x10006`, the signal guard and
settings setters ran, and `MainGameActivity.nativeSetAssetPath` logged
`setAssetFolder /data/axiom/assets` (log line 2729). The next line
(2730) was:

```
RBXCRASH: UnhandledException (N5boost10filesystem16filesystem_errorE
boost::filesystem::status: Function not implemented: "/")
```

Root cause (verified by guest disassembly + OpenOrbis archive): guest
`boost::filesystem::status` at `libroblox.so+0x2199f6f` calls `lstat@plt`
at `0x2199fae` for `"/"`. OpenOrbis `libc.a/` lstat tail-jumps `fstatat`,
whose stub sets host errno `0x4e` (FreeBSD `ENOSYS`) and returns `-1`;
Axiom exposed that as guest `AX_ENOSYS` (38), producing `Function not
implemented`.

Fixes landed in `feac06f` (shims) and `e340e4b` (docs/audit/archive);
`c843b7d` only adds the missing `<fcntl.h>` in the host test so Ubuntu CI
compiles. No allocator code was changed.

Task 1 - file/path/syscall stub fixes (`src/shims/`):
- `stat`/`lstat` on Orbis now call `sceKernelStat(path, raw)`; `fstat`
  calls `_fstat(fd, raw)`. `detail::raw_stat_to_guest` translates the
  kernel's 120-byte raw FreeBSD amd64 pre-ino64 layout by offset into
  Bionic `Stat` (offsets cross-checked against orbis-compat
  `6922a7b6f4291a28edd239f1a4db50ed7aa00359`, `orbis_stat`). Kernel errors
  (`0x8002xxxx` or `-1` + host errno) go through
  `set_guest_errno_from_sce`/`errno_to_guest`. Host builds still use host
  stat and fall back to `stat` when wrapped host `lstat` returns `ENOSYS`.
- `readlink`/`__readlink_chk` fall back under `ENOSYS`: existing
  non-symlink -> guest `EINVAL`, missing -> stat error. `realpath` never
  calls host `realpath`/`getcwd`/`readlink` directly.
- `statvfs` under `AXIOM_ORBIS` opens the path, calls `fstatfs` (weak
  `__fstatfs` -> libkernel `_fstatfs`), closes, and fills Bionic `StatVfs`.
  `utime`/`utimes` open + call `sceKernelFutimes(fd, tv[2])` + close.
  `remove` stats first then calls `rmdir`/`unlink`; `readdir` copies
  `d_fileno`/`d_namlen` under Orbis.
- `posix_fallocate` now returns a guest error number and logs the host
  `ENOSYS` stub once; `gethostname` returns `"localhost"` matching
  `uname` (host `gethostname` was built on the ENOSYS `uname` stub);
  `fchown` fails with guest `ENOSYS` and logs once.
- Tests added in `tests/shims_host_test.cpp` and
  `-Wl,--wrap=lstat -Wl,--wrap=readlink` in `tests/Makefile`: `stat("/")`,
  `lstat("/")`, `realpath("/")`, missing-path `ENOENT`, wrapped
  `readlink` `EINVAL`, crafted 120-byte raw stat translation,
  `statvfs("/")`, `fstat` on `.`, `utime`/`utimes`, directory `remove`,
  `posix_fallocate`, `gethostname`. Full audit:
  [docs/STUB-AUDIT.md](docs/STUB-AUDIT.md).

Task 2 - unimplemented/deferred shims log once:
- `detail::log_once(key)` (`src/shims/shim_registry.cpp`, mutex-protected
  256-entry table) used for `prctl` per option, `syscall` per number,
  `fcntl` per cmd/lock, `ioctl`, `clock_gettime`, `sysconf`,
  `tcgetattr`/`tcsetattr`, `system`, `fork`/`exec*`, `mallinfo`, gcov,
  GLES/EGL per function, media deferred calls, DNS deferred messages,
  `getauxval`, missing `__system_property_get` property,
  `ANativeWindow_fromSurface`, `timerfd`, `posix_fallocate`, `fchown`,
  and unresolved trap logs (first hit logs the exact symbol name; hit
  counter still increments). Run 8 had 140 repeated
  `prctl(1398164801)` lines; run 9 should show it once.

Task 3 - allocator behavior when the 1 GiB reservation fails (explanation
only, no allocator code changed):
- Guest `libroblox.so` outer allocator `0x1b99e57` calls mapping wrapper
  `0x1b9a095` (return address logged as `caller=0x2093460ad` with base
  `0x2077ac000`). Wrapper calls `mmap@plt` at `0x1b9a0a8` with
  `(addr, len, prot, flags, -1, 0)`, returns 0 for `MAP_FAILED`, and on a
  valid mapping names it via `prctl(0x53564d41, 0, addr, len)`
  (`PR_SET_VMA_ANON_NAME`, name `"mimalloc"`) at `0x1b9a0cf`.
- With allow-large == 0 the outer function jumps directly from
  `0x1b99e81` to regular fallback `0x1b99fc7`. Otherwise it first calls
  the wrapper at `0x1b99f2f` with flags `0x78040022` or `0x54040022`; on
  failure `0x1b99f4e` tests flag bits and, for `0x78040022`, logs
  `unable to allocate huge (1GiB) page, trying large (2MiB) pages instead
  (errno: %i)` (`0x4277ca`) via `0x1b99f75`, then retries with
  `0x54040022` at `0x1b99f89`. The final regular fallback at `0x1b99fc7`
  uses `(global_0x74285f0 << 14) | 0x22` and calls the wrapper at
  `0x1b99fdb`; on success it may call `madvise(addr, len, 14)` at
  `0x1b9a00d`, then returns mapping or NULL.
- In run 8 all 16 logged failures are the regular fallback:
  `caller=0x2093460ad addr=0 len=0x40010000 prot=0x3 flags=0x4022
  -> hflags=0x1002 hfd=-1 hoff=0x0 errno=22` (guest
  `MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE`; OpenOrbis drops
  `MAP_NORESERVE`). No huge-page fallback log appeared. The failures were
  non-fatal: constructors and `JNI_OnLoad` continued (and
  `prctl(1398164801)` was logged for other mappings). Why host `mmap`
  returns `EINVAL` is shown; the Orbis swap-reservation explanation is
  only inferred, not console-proven. Do not change allocator/mmap flag
  behavior without run-9 evidence.

## Repo state
- GitHub repo: `1ncb/Axiom`, branch `main`.
- Commits: `feac06f` shims, `e340e4b` docs/audit/archive, `c843b7d`
  test include fix.
- Local host tests: `make -C tests run` PASS (shims, fake JNI, loader;
  registry 620 symbols, coverage 505/505 P1 imports).
- Local OpenOrbis build: `OO_PS4_TOOLCHAIN="$HOME/ps4tc/OpenOrbis/PS4Toolchain"
  make -j2 eboot.bin` succeeded; `build/obj/axiom.elf` 1,230,280 bytes
  with `U sceKernelStat`, `U _fstat`, `U _fstatfs`,
  `U sceKernelFutimes`, weak `fstatfs`.
- CI: **GREEN** - run `51985982011` on code commit `c843b7d`; all jobs
  `build`, `s1v-vulkan`, `s3-tls` succeeded. Build job host tests passed
  (`RESULT: PASS`, registry 620, coverage 505/505).
- Artifact `Axiom` (build job), artifact id `17926886186`, 24,534,025
  bytes zip, downloaded and inspected:
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes), sha256
    `aaaf933f905bcf200d8f5af7a27c285e53d2b16ae3e67d58b2aaee08de832691`
    (packaging container hashes can vary between runs; if re-downloaded
    from the same run this is the recorded hash).
  - `eboot.bin` (935,776 bytes), sha256
    `37ce176fd7cb6d9aaf8455bdaf8500dcd7ca7a070a40ddea3588638a7636a806`
    (last `create-fself` copy in build log is the P4 probe).
  - Previous run-8 artifact had `eboot.bin` sha256 `d528f946...4447e01`;
    do not reuse it.

## Files created or changed
- 2026-12-26 - `src/shims/internal.h` - `log_once`, `raw_stat_to_guest`,
  path/stat helper declarations.
- 2026-12-26 - `src/shims/bionic_abi.cpp` - raw 120-byte stat translation.
- 2026-12-26 - `src/shims/libc_shims.cpp` - stat/lstat/fstat via kernel,
  readlink/realpath/statvfs/utime/utimes/remove/readdir/posix_fallocate/
  gethostname/fchown fixes and log-once hooks.
- 2026-12-26 - `src/shims/shim_registry.cpp` - `log_once` and first-hit
  unresolved trap logging.
- 2026-12-26 - `src/shims/linux_shims.cpp`, `gles_shims.cpp`,
  `media_shims.cpp`, `net_shims.cpp`, `android_shims.cpp` - log-once for
  deferred/unimplemented shims.
- 2026-12-26 - `tests/shims_host_test.cpp`, `tests/Makefile` - new
  regression tests and host ENOSYS wrappers.
- 2026-12-26 - `docs/STUB-AUDIT.md` - full OpenOrbis stub/ABI audit and
  open risks.
- 2026-12-26 - `docs/PHASE4-JNI.md` - run-8 record, fixes, Task 3
  allocator explanation.
- 2026-12-26 - `docs/handoff/23-phase4-run7-status.md` - archived prior
  handoff.
- 2026-12-26 - `README.md` - status for run 8/fixes and stub-audit link.
- 2026-12-26 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Run 8 log shows 2378/2378 ctors, JNI_OnLoad 0x10006, settings, nativeSetAssetPath, crash at `status("/")` | **VERIFIED** | Supplied `~/P4.log` lines 2542, 2689, 2691-2730; `P4.heartbeat` stops at step call nativeSetFilesDirectory while log continues. Log has no embedded artifact hash; package match per prior handoff. |
| Run-8 crash is OpenOrbis `lstat` -> `fstatat` stub ENOSYS | **VERIFIED (static)** | Guest disasm `0x2199f6f` -> `lstat@plt` `0x2199fae`; OpenOrbis `libc.a/lstat.lo` -> `fstatat.lo` writes host 0x4e/-1. |
| New `stat`/`lstat`/`fstat` shim + raw 120-byte translation | **VERIFIED locally** | Host tests pass (including wrapped ENOSYS lstat/readlink, `"/"`, raw layout, missing path); local OpenOrbis ELF links `sceKernelStat`/`_fstat`. Console verification **UNVERIFIED until run 9**. |
| `statvfs` via `_fstatfs`, `utime`/`utimes` via `sceKernelFutimes`, `readdir` Orbis fields | **UNVERIFIED on console** | Host tests pass through host paths; weak link verified locally; raw `_fstatfs` layout/flags and timeval ABI need run-9 evidence. |
| `posix_fallocate`/`gethostname` fixes | **VERIFIED locally (host)** / console unverified | New host tests pass; OpenOrbis stubs disassembled. |
| Unimplemented shims log once per name | **VERIFIED locally** | `log_once` mutex table; host tests and code review; console run 9 will show prctl once instead of 140 times. |
| CI run 51985982011 green + artifact download inspected | **VERIFIED** | `gh run view/watch`, artifact zip downloaded and hashed; all 3 jobs success. |
| Allocator 16 `mmap fail` lines are regular fallback flags 0x4022, non-fatal | **VERIFIED (log/static)** | Log shows all 16 lines with caller `0x2093460ad`, flags `0x4022 -> 0x1002`, errno 22; outer/wrapper disassembly; constructor/JNI progress continues. |
| Why Orbis host `mmap` returns EINVAL | **INFERRED, not console-proven** | `MAP_NORESERVE` dropped by OpenOrbis header; swap-reservation `KERN_RESOURCE_SHORTAGE` hypothesis from FreeBSD source, not console-proven. No mmap/allocator change made. |
| AVX2 dispatch is safe | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; gate remains open. |
| Host-side fake_jni `stat` layout | **OPEN RISK** | `src/android/fake_jni.cpp` calls OpenOrbis libc `stat` directly (`U stat` in ELF) while guest shims translate raw layout; not changed in this batch (see STUB-AUDIT risk 14). |

## What the user must do next
1. Download/use the `Axiom` artifact from the latest green CI run
   (`51985982011`, artifact id `17926886186`) and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes; `eboot.bin`
   sha256 `37ce176fd7cb6d9aaf8455bdaf8500dcd7ca7a070a40ddea3588638a7636a806`)
   from `/data/pkg` as before. Do not reuse the run-8 pkg.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged; `/data/axiom/files`
   and `/data/axiom/cache` already exist.
3. Install and run P4; wait ~30 s if it looks stuck, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`, and
   `/data/axiom/logs/last_step.txt` (include any retry files, naming which
   run produced which file). Also report whether the console closed
   normally, froze, or showed a CE error, and confirm the pkg/eboot hashes
   if convenient.
4. In the log, check whether `boost::filesystem::status("/")` passes and
   report the next crash/step. `prctl(1398164801)` should now appear at
   most once; unknown shims log their exact name once.

Expected in run 9: `P4` should progress past `boost::filesystem::status
"/"` into the next native startup action. New failure classes to watch:
another missing-path/stat path, `statvfs`/`utime`/`readdir` layout issues,
or a new `RBXCRASH`/`SIGNAL`. If it completes cleanly or reaches further,
record the next blocker from the new log.

## Open questions
- Do `sceKernelStat`/`_fstat` return the same 120-byte raw layout and
  `0x8002xxxx` error encoding as orbis-compat assumes on this firmware?
- Does `_fstatfs` fill OpenOrbis's declared `struct statfs` layout, and does
  `statvfs("/")` work on console? Does `sceKernelFutimes` accept host
  `struct timeval` layout on files opened `O_RDONLY`?
- Are any remaining guest paths/symlinks or directory reads hit in run 9?
- Should host-side `src/android/fake_jni.cpp` `stat`/directory calls be
  routed through shims after run 9?
- `fchown`/`chown`/`posix_fallocate` remain unsupported (ENOSYS stubs, no
  libkernel export); `accept4`/`recvmmsg` are still stubbed in
  `src/shims/net_shims.cpp` (Phase 5 work); `fcntl` locks/terminal ioctls
  are deferred.
- Exact GoldHEN version string still pending from user.
- AVX2 dispatch remains unproven; gate open.

## Next stage plan
1. Read run-9 `P4.log`/`P4.heartbeat`/`last_step.txt`; match the package to
   the CI artifact and confirm `status("/")` passes without `Function not
   implemented`.
2. Inspect any new crash line, `RBXCRASH`, `SIGNAL`, or first-time shim log;
   map it to the next concrete shim/native blocker. Use the now-bounded
   `mmap fail caller=` / `prctl` logs (each deferred name once).
3. Continue Phase 4 through remaining native startup; keep the AVX2 gate
   open until console evidence or emulation justifies lifting it.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan
1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046**
(x86_64 split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
