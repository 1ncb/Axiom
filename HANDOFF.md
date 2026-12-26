# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING FOR CI + CONSOLE RUN 8**

## Summary
P4 run 7 (package from CI run `51579864598`, pkg sha256
`240d701fbec2a889453ca166d82073ac1279a05575eb162d3f3885521487c9e5`)
confirmed the anonymous-`mmap` normalization fix: all `2378/2378`
constructors ran, `JNI_OnLoad` returned `0x10006`, all settings setters ran,
and `MainGameActivity.nativeSetAssetPath` logged `setAssetFolder
/data/axiom/assets`. The next line was `RBXCRASH: UnhandledException
(N5boost10filesystem16filesystem_errorE boost::filesystem::current_path:
Invalid argument)`.

Root cause: the guest `getcwd` was mapped directly to OpenOrbis libc's
always-failing `getcwd` stub, which does not update Axiom's guest errno
(`g_guest_errno`). The guest caller (`libroblox.so+0x21995bf`) reads guest
`__errno()` and retries on `ERANGE` (34), otherwise raises the boost error;
the stale guest `EINVAL` (22) explains the run-7 crash.

Fix commit `f5eaad7` adds guest cwd state and path resolution in
`src/shims/`:
- console default cwd is the first existing writable directory among
  `/data/axiom/files`, `/data/axiom/cache`, `/data/axiom`; host `getcwd` is
  only the fallback when none exists (host tests);
- Linux/glibc `getcwd` forms: `NULL,0` allocates, `NULL,size` allocates if it
  fits (else `ERANGE`), non-NULL `size=0` is `EINVAL`, short buffer `ERANGE`,
  with guest errno translation;
- `chdir`/`fchdir` update the guest cwd without depending on host cwd;
- relative paths are resolved against guest cwd for `open`/`__open_2`/`stat`/
  `lstat`/`statvfs`/`access`/`unlink`/`rmdir`/`mkdir`/`remove`/`rename`/
  `utime`/`utimes`/`readlink`/`__readlink_chk`/`realpath`/`opendir`/`fopen`;
- `realpath` walks components with host `lstat`/`readlink` instead of the
  stubbed host `realpath`/`getcwd` (symlink reads on console still depend on
  host `readlink`, which is an Orbis `ENOSYS` stub; non-symlink paths work);
- `test_guest_cwd` was added to `tests/shims_host_test.cpp`; it fails on the
  old shim (missing `chdir`/`fchdir`, stale guest errno) and passes now.

Run-7 allocator assessment (no behavior changed): 16 bounded `mmap fail`
lines all request `len=0x40010000`, `flags=0x4022` (Bionic
`MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE`), normalized to `fd=-1/off=0` and
host `hflags=0x1002` (OpenOrbis `bits/mman.h` undefines `MAP_NORESERVE`), and
host `mmap` fails with `errno=22` (`EINVAL`). Static trace in the user's
`libroblox.so` (`6067...343d`) follows `0x1b9dfad -> 0x1b99967 -> 0x1b99cde ->
0x1b99e57 -> 0x1b99fc7` (mimalloc's final regular fallback) and the failure
returns error `0xc`/NULL while execution continues. The internal Orbis cause
is inferred, not console-proven: FreeBSD 9 writable anonymous `vm_map_insert`
calls `swap_reserve`, `KERN_RESOURCE_SHORTAGE` maps through
`vm_mmap_to_errno` default to `EINVAL`; `MAP_NORESERVE` being dropped makes a
1 GiB mapping chargeable. `mmap fail` now includes bounded `caller=%p`
(16-line budget) to confirm the requester next run. `prctl(1398164801)` is
Android `PR_SET_VMA_ANON_NAME` (`0x53564d41`); `prctl(42/41)` are THP controls;
callers continued, so no shim change. Allocator prewarm skipped on missing
`calloc` export also did not block constructors or `JNI_OnLoad`; no change.

## Repo state
- GitHub repo: `1ncb/Axiom`, branch `main`.
- Code commit: `f5eaad7` (`shims: emulate guest cwd and path resolution; log
  mmap callers`).
- Local host tests: `make -C tests run` PASS (shims incl. `test_guest_cwd`,
  fake JNI, loader; coverage 505/505 P1 imports, registry 620 symbols).
- Local OpenOrbis cross-syntax check of `libc_shims.cpp` and `stdio_shims.cpp`
  PASS; flashable packaging is built by CI (`create-fself` is x86_64 Linux and
  cannot run on this aarch64 Termux host).
- CI: **GREEN** — run `51957603127` on `57b7b9e` (all jobs `build`,
  `s1v-vulkan`, `s3-tls` succeeded; artifact `Axiom` id `17916305038`) and
  follow-up run `51957830766` on `70b2d3b` (`Axiom` id `17915523323`) were
  green. `eboot.bin` sha256 is stable:
  `d528f9469b7b0689edaf55a8e49c99003bfcff44d2685fa6552fbdfab4447e01`.
  The `.pkg` container hash varies between CI packaging runs even when
  `eboot.bin` is identical (`953720b4...c37c6` vs `7f545109...931bd`), so
  fetch the artifact attached to the latest successful `main` CI run.
  Prior green baseline: run `51579864598` on `d321c7c`.

## Files created or changed
- 2026-12-26 - `src/shims/internal.h` - guest cwd/path helper declarations and
  `kPathMax`.
- 2026-12-26 - `src/shims/libc_shims.cpp` - guest cwd state, Linux
  `getcwd`/`chdir`/`fchdir`, relative-path wrappers, `realpath`, bounded mmap
  failure `caller=%p`.
- 2026-12-26 - `src/shims/stdio_shims.cpp` - resolve relative `fopen` path.
- 2026-12-26 - `tests/shims_host_test.cpp` - `test_guest_cwd` regression test.
- 2026-12-26 - `docs/PHASE4-JNI.md` - run-7 classification, shown/inferred
  allocator analysis, getcwd fix/test details.
- 2026-12-26 - `docs/handoff/22-phase4-run6-status.md` - archived previous
  handoff.
- 2026-12-26 - `README.md` - removed pause notice, updated status for run 7
  and the getcwd fix.
- 2026-12-26 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Run 7 logs are run 7 and show 2378/2378 ctors, JNI_OnLoad 0x10006, settings, nativeSetAssetPath | **VERIFIED** | Supplied `~/P4.log` (2730 lines) / `P4.heartbeat` (17 lines) lines `2542`, `2689`, `2691-2729`; log has no embedded artifact hash, package matches CI `51579864598` per prior handoff |
| Run-7 crash is stale guest `EINVAL` from direct `getcwd` stub | **VERIFIED (static/source)** | Guest caller `libroblox.so+0x21995bf` calls `getcwd(buf,128)` and branches on guest `__errno()` (`ERANGE=0x22`); OpenOrbis `getcwd.lo` is an always-fail stub and old table mapped `getcwd` directly without capturing guest errno |
| New host test fails before fix and passes after | **VERIFIED** | Old source: `FAIL missing shim symbol chdir/fchdir` and `RESULT: FAIL`; fixed source: `RESULT: PASS`, fake JNI PASS, loader PASS |
| Guest cwd/path behavior on console (`/data/axiom/files`) | **UNVERIFIED until run 8** | Host tests cover Linux semantics and `/data/axiom`-independent fallback; OpenOrbis cross-syntax passes |
| 16 bounded 1 GiB mmap failures are minted by guest flags `MAP_NORESERVE` dropped by host header | **VERIFIED (header/log/static)** | Log `flags=0x4022 -> hflags=0x1002 errno=22`; OpenOrbis `bits/mman.h` `#undef MAP_NORESERVE`; mimalloc fallback path disassembled |
| Orbis internal reason for `EINVAL` is swap-reserve `KERN_RESOURCE_SHORTAGE` | **INFERRED, not console-proven** | FreeBSD 9 `vm_map.c`/`vm_mmap.c` source cached; host log only proves `errno=22`; next run `caller=%p` identifies requester |
| Skipped allocator prewarm is not a blocker | **VERIFIED for run 7** | 2378/2378 ctors called and JNI_OnLoad returned after skip; no change |
| `prctl(1398164801)` / prctl 42/41 are not blockers | **VERIFIED for run 7** | Callers continued; `0x53564d41` = `PR_SET_VMA_ANON_NAME`; no change |
| AVX2 dispatch is safe | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; CPU audit run 7 says avx2=no |

## What the user must do next
1. Download the `Axiom` artifact from the latest successful CI run on `main`
   (at handoff time run `51957830766`, artifact id `17915523323`), extract
   it, and install `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136
   bytes; verify its `eboot.bin` sha256
   `d528f9469b7b0689edaf55a8e49c99003bfcff44d2685fa6552fbdfab4447e01`)
   from `/data/pkg` as before. Do not reuse the old run-7 pkg.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged; `/data/axiom/files`
   and `/data/axiom/cache` already exist (P4 creates them).
3. Install and run P4 as before; wait at least ~30 s if it looks stuck, then
   send back `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`, and
   `/data/axiom/logs/last_step.txt` (include any retry files, naming which run
   produced which file). Also report whether the console closed normally,
   froze, or showed a CE error.

Expected in run 8: `P4` should progress past `nativeSetAssetPath` into
`GameActivity.initializeNativeCode` / later steps; `getcwd` errors should now
carry proper guest errno, and relative paths should resolve under
`/data/axiom/files`. If a 1 GiB `mmap fail` recurs, its `caller=%p` field
names the requester address in `libroblox.so`.

## Results received so far
- 2026-12-23 - P1 run 4 (console): PASS; S3/S3b PASS; S1v PASS.
- 2026-12-24 - P4 run 6 (console): ctor-2 allocator failure path; anonymous
  `mmap` `fd=0` ABI defect identified and fixed in `d321c7c`.
- 2026-12-26 - P4 run 7 (console): `2378/2378` constructors, `JNI_OnLoad ->
  0x10006`, settings, `nativeSetAssetPath`; then boost
  `current_path: Invalid argument`. 16 bounded 1 GiB `mmap` failures logged
  `errno=22` but were non-fatal; `prctl(1398164801)` repeated but non-fatal.
- 2026-12-26 - local host tests: `make -C tests run` PASS (shims, fake JNI,
  loader); new `test_guest_cwd` fails on old shim and passes now.

## Decisions made
- Maintain guest cwd in shim state and resolve relative paths shim-side rather
  than relying on host `getcwd`/`readlink`/`chdir` stubs; default console cwd
  to a real writable `/data/axiom` directory.
- Set guest errno explicitly in all path-taking shim wrappers; preserve
  Linux/glibc `getcwd` allocation/ERANGE/EINVAL semantics.
- Do not fake mmap success, shrink the 1 GiB reservation, or inject unproven
  `MAP_NORESERVE` bits; keep bounded failure logging and add `caller=%p`.
- Do not implement `prctl(1398164801)` or allocator prewarm changes without
  evidence; both are non-fatal in run 7.
- Keep the AVX2 gate open.

## Open questions and blockers
- Does run 8 get past `boost::filesystem::current_path` and reach
  `GameActivity.initializeNativeCode` and later native steps?
- If a 1 GiB `mmap fail` repeats, which `caller=%p` address requests it, and
  does a console-side errno/source indicator confirm the swap-reserve theory?
- Are any remaining relative-path or symlink-dependent guest calls exercised?
- Exact GoldHEN version string still pending from the user.
- AVX2 dispatch remains unproven; gate open.

## Next stage plan
1. Read run-8 `P4.log`/`P4.heartbeat`/`last_step.txt`; verify provenance from
   the new CI package and confirm the getcwd crash is gone.
2. Map the next stop to the next concrete shim/native blocker; use the new
   `mmap fail caller=` and `realpath`/path logs if present.
3. Continue Phase 4 through the remaining native startup sequence; keep the
   AVX2 gate open until console evidence or emulation justifies lifting it.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan
1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046**
(x86_64 split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
