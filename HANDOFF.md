# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING FOR CONSOLE RUN 15 (CI artifact ready)**

## Summary
P4 run 14 (supplied `~/P4.log` 216,925 bytes / 2,942 lines, sha256
`2ec457b393cdcc55903e456b1a784376ca72393509e2c1902b98340e45df7792`;
`~/P4.heartbeat` 1,876 bytes, sha256
`f51b0062925ba3124f22564d13ccea8faae66cb347a348bde0a09a1596351fab`,
both mtime 2026-12-27 17:45:53; no `last_step.txt` was present) verified the
run-13 stack and bounded-backtrace fixes, then exhausted a 1 MiB worker stack
by infinitely re-entering Roblox's `JNIEnv` function-table wrapper.  The
repo-root `P4.log` / `P4.heartbeat` remain stale and were not used.  The
previous handoff was archived as `docs/handoff/29-phase4-run13-status.md`.

Run-14 facts verified from the log:
- All 2378/2378 constructors ran; `JNI_OnLoad` returned `0x10006`, steps 4-6
  ran, and `P4 initializeNativeCode -> 0x200f55800`.
- Both worker threads now got the 1 MiB guest default: faulting
  `tid=36523266752` had `stack=0x7eeca0000 size=1048576`; the third thread
  `tid=36523267904` had `stack=0x7eeb9c000 size=1048576`; both logged matching
  canary/`altstack=ok`.  The run-13 64 KiB NULL-attr thread issue is gone.
- Every thread was given the same fake env address: main `tid=36523263296`
  logged `JNI: vm->GetEnv(version=0x10006) -> env=0x4e2a88` calls #1-#9,
  `tid=36523267904` logged `JNI: vm->AttachCurrentThread -> env=0x4e2a88`
  call #1, and faulting worker `tid=36523266752` logged
  `JNI: vm->GetEnv(version=0x10006) -> env=0x4e2a88 call#10`.
- The bounded walk caught stack exhaustion:
  `SIGNAL: caught SIGSEGV tag=P4`, `fault address=0x7eec9fff8`, `si_code=0x2`,
  `rip=0x42cdc5 (spike_p4.elf+0x2cdc5)`,
  `rsp=0x7eeca0000 rbp=0x7eeca0020`, `rax=0x2 rdi=0x0 rsi=0x0`.  `rsp` is
  the worker's stack base and the fault address is 8 bytes below it (guard
  page).  Frames: `0x0: libroblox.so+0x2c823c7`,
  `0x1: libroblox.so+0x2c88e64`, `0x2: libroblox.so+0x20501ee`, and
  `0x3..0x1f: libroblox.so+0x2050268` repeated.
- Heartbeat tail: `HB 17 s alive step=step 6: GameActivity.initializeNativeCode
  stuck=2s guard=5/5 samples=3`.

Disassembly proof on `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`:
- `JNI_OnLoad+0x9e7` (`0x204f23a`) replaces the process-wide `JavaVM`
  `functions` table with Roblox's static `JNIInvokeInterface` wrappers
  (`GetEnv` `0x6d9a750`, `AttachCurrentThread` `0x6d9a8b0`,
  `DetachCurrentThread` `0x6d9aacc`, `AttachCurrentThreadAsDaemon`
  `0x6d9ac6a`) and saves the original table at `0x7ac15d0`.  Each wrapper
  calls the original VM function, saves the returned `JNIEnv*` in the current
  thread's 32-byte context at `+0x18` (`0x1ba2ad0`, descriptor `0x7378928`),
  then calls `0x204f391(JNIEnv*)`.
- `0x204f391` gets a zeroed per-thread `0x748`-byte `JNINativeInterface` from
  `0x2050080` -> `0x2cee960` (descriptor `0x7378968`, size `0x748`).  If
  `env->functions` differs from that new table, it saves the previous
  `env->functions` in a per-thread 8-byte slot from `0x20500a0` -> `0x2cee960`
  (descriptor `0x7378948`, initial 8 bytes copied from zeroed `.rodata` at
  `0x65c1a0`), copies slots `0..0x18`, installs Roblox wrappers in
  `0x20..0x740`, and writes `env->functions = new`.  Slot `0x720` is
  `0x20501c2` (`JNI_OnLoad+0x196f`), the wrapped `ExceptionCheck`.
- `0x20501c2` calls `0x2c88e50(&local, 0, 0)`, which returns false in run 14
  (`0x2c82350` uses guest pthread key `0x744bdc8` and loads
  `[*(0x2c82350())+0x28]`, which is null).  The false path at `0x205024e`
  loads the saved `JNIEnv*` from context `+0x18`, gets the current thread's
  saved table via `0x20500a0`, and calls `saved_table[0x720](env)` at
  `0x2050262`, returning at `0x2050268`.  The true path also returns at
  `0x2050268`, matching every repeated frame in the signal walk.
- With Axiom's old single global `_JNIEnv g_env_obj`, the first thread set
  `env->functions` to wrapper table `T1` and saved `&g_native_table` in its own
  per-thread slot.  The worker received the same `g_env_obj`, saw
  `env->functions == T1 != T2`, saved `T1` as its "original" table, and
  installed `T2`.  Its wrapper then called `T1[0x720]` = the same `0x20501c2`,
  which re-read the worker's saved table `T1` and looped forever.  This is a
  wrapper self-dispatch recursion, not an error-return shim retry loop.

Real ART has one process-wide `JavaVMExt` (`JavaVM*`) but a per-thread
`JNIEnvExt` (`JNIEnv*`); `GetEnv`/`AttachCurrentThread` return the calling
thread's `JNIEnv`, and each `JNIEnv` has its own mutable `functions` pointer.
ProsperoBlox/FalsoJNI was only prior art (`docs/PRIOR-ART.md`); no third-party
code was copied.

Fix and test:
- `f00970d` adds `tests/fake_jni_host_test.cpp` coverage that simulates
  Roblox's per-thread wrapper installation and `ExceptionCheck` delegation on a
  second thread, and links `fake_jni_host_test` with `-pthread` in
  `tests/Makefile`.  On the old code it failed on the shared env pointer,
  wrong saved table, detected recursion, and pending exception result.
- `e0ea199` replaces the global `_JNIEnv` in `src/android/fake_jni.cpp` with a
  host pthread-keyed, lazily allocated per-thread `_JNIEnv` whose `functions`
  starts at `&g_native_table`; `env()`, `GetEnv`, `AttachCurrentThread`, and
  `AttachCurrentThreadAsDaemon` return the calling thread's object while
  `JavaVM` remains shared.  The test and all existing host tests pass.

## Repo state
- GitHub repo: `1ncb/Axiom`, branch `main`.
- Code commits since run-14 source (`4d6fa8e`): `f00970d` (failing-first
  fake-JNI per-thread wrapper test), `e0ea199` (per-thread `_JNIEnv` fix).
  This archive/handoff/docs update is a separate docs commit on top.
- Local Termux aarch64 `make -C tests run`: all five host binaries PASS
  (`shims_host_test`, `fake_jni_host_test: PASS (unimplemented=0)`,
  `loader_host_test`, `asset_layout_host_test`, `signal_guard_host_test`).
- CI: **GREEN** — run `52134221404` on `e0ea199`; jobs `build`,
  `s1v-vulkan`, `s3-tls` all succeeded.  The `build` log confirms
  `fake_jni_host_test: PASS (unimplemented=0)` and all host tests PASS on
  x86_64.
- Artifact `Axiom` id `17985184050`, 24,912,167 bytes, downloaded under
  `/data/data/com.termux/files/usr/tmp/opencode/run15` (from run
  `52134221404`):
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
    `5aeda5de30777cf91e15c98ec3f33c5f5115f7b98ae55b7d5adcf3820499dd18`
    — the run-15 P4 console package.
  - `build/eboot.bin`, 952,784 bytes, sha256
    `15b42cc3e63dda32c8e8a473d938bdcae792cb3d7c4ed8607fb2e1bc4e5c66e9`.
  - `spikes/P4/build/obj/spike_p4.elf`, 1,303,888 bytes, sha256
    `ed5a85a6baf63d37982f5f7518f3f3b2f390de03d48db31f6e9586090f1480b2`
    — use this exact CI ELF for symbolizing run 15.
  - Also in artifact: `IV0000-AXIM00001_00-AXIOMPS400000000.pkg` sha256
    `12e347089499f6cc0290aab7079a5378e637af3c8e0a57a8e0605b2ec2912445`,
    `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
    `fed2732e3c0325572246d73a2b0c7c470550f0cc4b80269cdd6384da51c5b32c`,
    `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
    `fc0a8e95d1dbf8c41b6d820f15f2112432ee815d94184ddecbc8c65fa4c09167`.
  - Do not reuse the run-14 pkg sha256
    `73772f46ddc3fdc9e347761fb7c4cde73fca7ceb67dc07b6111df95f9f055c09`
    (artifact id `17979284995`) or the run-13 pkg.

## Files created or changed
- 2026-12-27 - `tests/fake_jni_host_test.cpp` - two-thread Roblox-style
  per-thread `JNIEnv` wrapper/`ExceptionCheck` recursion regression test.
- 2026-12-27 - `tests/Makefile` - link `fake_jni_host_test` with `-pthread`.
- 2026-12-27 - `src/android/fake_jni.cpp` - pthread-keyed per-thread `_JNIEnv`
  objects for `env()`, `GetEnv`, and attach functions; shared `JavaVM`.
- 2026-12-27 - `docs/handoff/29-phase4-run13-status.md` - archived previous
  (run-13) handoff.
- 2026-12-27 - `docs/PHASE4-JNI.md` - run-14 recursion proof, fix, CI and
  run-15 artifact details.
- 2026-12-27 - `README.md` - status updated for run 14 findings / run 15 next.
- 2026-12-27 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Run-14 stack exhaustion is recursive `libroblox.so+0x20501c2` `ExceptionCheck` wrapper dispatch (`0x2050268` repeated), not a shim retry loop | **VERIFIED** | `~/P4.log` lines 2863-2907; disassembly of `0x204f391`, `0x20501c2`, `0x2c88e50`, `0x2c82350` on exact guest binary sha `60678784...`. |
| Old fake JNI returned one shared `JNIEnv` across threads | **VERIFIED** | `~/P4.log` lines 2593-2685, 2855, 2860 all `env=0x4e2a88`; prior `src/android/fake_jni.cpp` global `g_env_obj`. |
| Run-13 1 MiB default stack/guard fix worked for new worker threads | **VERIFIED in run 14** | `tid=36523266752` and `tid=36523267904` both `size=1048576`, canary/`altstack=ok`. |
| Per-thread `JNIEnv` fix installs independent wrapper bases and prevents recursion | **VERIFIED locally + CI x86_64 host test** | `f00970d` failed before fix; `e0ea199` passes; local `make -C tests run`; CI run `52134221404`. Console behavior **UNVERIFIED until run 15**. |
| Run-14 console behavior after this fix | **PENDING** | Install run-15 pkg; check per-thread env pointers differ and no repeated `0x2050268` frames. |
| Past run-2..run-12 fixes | **VERIFIED in run 14** | 2378/2378 constructors, `JNI_OnLoad -> 0x10006`, `initializeNativeCode -> 0x200f55800`, matching canaries/altstacks, no earlier blocker. |
| AVX2 dispatch safe | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; gate remains open. |
| `PlatformParams.assetFolderPath` value | **OPEN** | Still `<assets>` root; run 14 progressed past it, no new evidence. |
| Host-side fake_jni `stat` layout | **OPEN RISK** | `src/android/fake_jni.cpp` calls OpenOrbis libc `stat` directly; unchanged (see `docs/STUB-AUDIT.md`). |

## What the user must do next
1. Download the `Axiom` artifact from green CI run `52134221404` (artifact
   id `17985184050`) and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes; sha256
   `5aeda5de30777cf91e15c98ec3f33c5f5115f7b98ae55b7d5adcf3820499dd18`)
   from `/data/pkg` as before.  Do not reuse the run-14 pkg.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged
   (`assets/content` and `assets/android` already present); `/data/axiom/files`
   and `/data/axiom/cache` already exist.
3. Install and run P4 (run 15); wait ~30 s if it looks stuck, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`, and
   `/data/axiom/logs/last_step.txt` (include any retry files, naming which
   run produced which file).  Also report whether the console closed
   normally, froze, or showed a CE error, and confirm the pkg hash if
   convenient.
4. In the new log, check:
   - `JNI: vm->GetEnv` / `vm->AttachCurrentThread` should now report a
     different `env=` pointer for each thread, not one shared address.
   - If a crash/signal occurs, send the full `SIGNAL:` block including the
     bounded `SIGNAL: frames (rbp walk, innermost first):` lines (32 frames)
     and symbolize against the run-15 `spike_p4.elf` sha256
     `ed5a85a6...` (or libroblox offsets).  Confirm the repeated
     `libroblox.so+0x2050268` frames are gone.
   - Confirm how far `NativeEngine` initialization proceeds past
     `P4 initializeNativeCode -> ...`, whether lifecycle calls
     (`onStartNative`, etc.) and `nativeInitClientSettings` run, and note any
     new blocker or `UNIMPLEMENTED` message.

## Open questions
- Does per-thread `JNIEnv` eliminate the `0x20501c2`/`0x2050268` recursion and
  let `NativeEngine` initialization continue past the run-14 crash point?
- Which wrappers next expose missing fake JNI state or per-thread assumptions
  after that recursion is fixed?
- Does the engine proceed into lifecycle callbacks (`onStartNative`, etc.),
  `nativeInitClientSettings`, and later game init?
- Does `PlatformParams.assetFolderPath` need `<assets>/content` rather than
  `<assets>` root? Still no run-14 evidence.
- AVX2 dispatch remains unproven; gate open.
- Do `getProcessTimestamp` and `Class.getClassLoader` return values ever
  matter?

## Next stage plan
1. Read run-15 `P4.log`/`P4.heartbeat`/`last_step.txt`; verify per-thread
   `env=` addresses differ and no recursive `0x2050268` frames remain.
2. If a new `SIGNAL` block appears, symbolize against run-15 `spike_p4.elf`
   (`sha ed5a85a6...`) or libroblox offsets; fix only the next concrete
   blocker shown by the log.
3. If the engine reaches further startup, keep logging any missing fake JNI
   entries and implement only the next required behavior with host tests.
4. Keep the AVX2 gate open until console evidence or emulation justifies
   lifting it.
