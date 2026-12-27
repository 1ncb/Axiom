# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING FOR CONSOLE RUN 12 (CI artifact ready)**

## Summary
P4 run 11 (supplied `~/P4.log` 198,252 bytes / 2,722 lines and
`~/P4.heartbeat` 1,753 bytes, 16 lines) confirmed the run-10 fixes and
exposed the next three guest-thread/runtime blockers.

Run 11 verified:
- Asset paths: line 3 `P4 required asset folders: content and android
  present`; line 2593
  `setAssetFolder /data/axiom/assets/content` (and
  `setExtraAssetFolder /data/axiom/assets/ExtraContent`).
- Step 6 ran (`GameActivity.initializeNativeCode` at line 2596,
  `initializeNativeCode` registered at line 2683), and the engine reached
  `[android_main] Create a new NativeEngine:` at line 2714.

Run 11 then ended with:
```
2715 JNI: GetMethodID ...InputConnection.setState(...)V -> stub
2716 FATAL: __stack_chk_fail - guest stack canary mismatch
2717 FATAL: __stack_chk_fail - guest stack canary mismatch
2718 JNI: vm->AttachCurrentThread -> env=0x4f1268 call#1
2719 FATAL: __stack_chk_fail - guest stack canary mismatch
2720 syscall(202) -> ENOSYS
2721 tag=P4
2722 SIGNAL: fault address=0x0
```
Line 2722 is partial/truncated (the log ends there).  The heartbeat ends at
`HB 16 s alive step=entering JNI_OnLoad fn=0x2097fa853
libroblox.so+0x204e853 stuck=1s guard=5/5 samples=3`.

Root causes (verified from source and host tests, not guessed):
- **Guest thread canary/TLS**: the old `thread_init()` reused the host
  thread's existing `%fs:0x28` or generated a new per-thread value and
  overwrote the global `g_stack_chk_guard` with whatever thread initialized
  last.  Bionic has one process-wide stack canary shared by the
  `__stack_chk_guard` symbol and every thread's `fs:0x28`.  Libroblox uses
  both forms, so two guest threads (including the NativeEngine worker and
  the JNI-attached thread in line 2718) could hold or compare different
  canaries, producing `__stack_chk_fail` even without a buffer overflow.
  JNI `AttachCurrentThread` also bypassed guest `thread_init()`, and the host
  canary was never restored in `thread_fini()`.  The old log has no caller
  or thread detail, so the exact failing function in run 11 is not
  recoverable from it; the new logging will name the thread and caller on
  any future hit.  No stack-overflow/SIGSEGV preceded the FATAL lines and the
  old design bug explains the mismatches without assuming real stack
  corruption; checks were left enabled and `__stack_chk_fail` still aborts.
- **Log truncation**: `src/axiom_log.h` opened the log with `fopen(path,
  "w")` while `signal_guard` writes the same path through its own `O_APPEND`
  descriptor.  Their independent offsets could overwrite/truncate fatal
  lines (line 2722 above).  Fixed by opening `O_WRONLY|O_CREAT|O_TRUNC|
  O_APPEND` and `fdopen(..., "a")`.
- **Futex syscall 202**: `axiom_syscall` had no futex implementation and
  returned `ENOSYS` (`line 2720`), while libroblox uses futex-based
  libc++/pthread locks and condition variables (and
  `FUTEX_WAIT_BITSET_PRIVATE | FUTEX_CLOCK_REALTIME`).  Run 11 is direct
  evidence the path was reached.
- **Orbis clock ids**: OpenOrbis `<time.h>` exposes Linux/Android clock ids
  (e.g. `CLOCK_MONOTONIC=1`) but the Orbis libkernel clock ABI is
  FreeBSD-style (0 realtime, 4 wall-clock monotonic; 1 is process virtual).
  `clock_to_host()` passed the header values through, so futex timeouts and
  guest `clock_gettime` would have used the wrong clock on console.  This
  was verified against orbis-ports/orbis-compat `orbis_clock.cpp` /
  `orbis_cv_fix.cpp` (pinned commit
  `6922a7b6f4291a28edd239f1a4db50ed7aa00359`).
- **Host stack-protector interaction**: on x86_64 CI, `thread_init` and
  `AttachCurrentThread` switch `%fs:0x28`; a normal `-fstack-protector-strong`
  prologue saves the old canary and checks it after return against the new
  one, so the switcher frames themselves need `no_stack_protector`.

Fixes landed:
- `b52cec9` - `src/shims/runtime_shims.cpp`, `src/android/fake_jni.cpp`,
  tests: `ensure_stack_guard()` atomically initializes one process-wide
  guest canary once; every guest thread gets that same value in `%fs:0x28`;
  `ThreadCtx` saves the host canary and `thread_fini()` restores it;
  `AttachCurrentThread`/`AttachCurrentThreadAsDaemon` call the weak bridge
  `axiom_shim_thread_init_for_jni()`.  New `test_process_wide_canary()`
  (8 threads, fake pre-existing `fs:0x28`, guard stability, idempotence,
  restore) and fake-JNI attach test.
- `a8580e1` - `src/loader.{h,cpp}`, `src/shims/runtime_shims.cpp`,
  `src/axiom_log.h`, tests: added `module_resolve_address()` scanning loaded
  modules under the registry lock for name + bias-relative offset; each
  guest thread logs once
  `thread start: tid=... self=... fs0=... fs28_old=... fs28_new=...
  guard=... errno=...`; `__stack_chk_fail` now logs the same thread/TLS
  fields plus `caller: module=... offset=... raw=...` and then aborts (with
  `_exit(127)` fallback).  Log opened `O_APPEND` as above.  Tests cover
  resolver base/offset/unloaded rejection, once-per-thread start log, and
  fork-based SIGABRT/no-return caller logging.
- `b149f53` - new `src/shims/futex_shims.cpp`, `src/shims/internal.h`,
  `src/shims/libc_shims.cpp`, tests: syscall 202 implements Linux futex
  semantics for `FUTEX_WAIT`, `FUTEX_WAKE`, `FUTEX_WAIT_BITSET`,
  `FUTEX_WAKE_BITSET` with private/shared flags, `FUTEX_CLOCK_REALTIME` (only
  with WAIT_BITSET), relative WAIT and absolute BITSET deadlines on
  monotonic/realtime clocks, bitset filtering, wake counts, alignment/null
  EINVAL/EFAULT, wrong-value EAGAIN, timeout ETIMEDOUT, and logged ENOSYS for
  unsupported ops.  A global mutex plus stack-allocated per-waiter condition
  variables prevents lost wakes.  Multi-threaded host tests cover all of
  these (see `tests/shims_host_test.cpp`).
- `a63b57b` - `src/shims/bionic_abi.cpp`: `clock_to_host()` under
  `AXIOM_ORBIS` maps guest realtime/coarse-realtime to 0 and
  monotonic/raw/coarse/boottime to 4, used by futex timeouts, condattrs and
  guest `clock_gettime`.
- `4a2b871` - `src/shims/runtime_shims.cpp`, `src/android/fake_jni.cpp`:
  `thread_init`, `thread_fini`, the JNI init bridge and
  `AttachCurrentThread(AsDaemon)` marked `no_stack_protector` so canary
  switching is confined to frames that do not save the old canary.

## Repo state
- GitHub repo: `1ncb/Axiom`, branch `main`.
- Code commits since run-11 source (`7b49256`): `b52cec9` (process-wide
  canary), `a8580e1` (thread/caller logging + append log), `b149f53` (futex
  202), `a63b57b` (Orbis clock mapping), `4a2b871` (`no_stack_protector`).
  This handoff/docs update is a separate docs commit on top.
- Local host tests (`make -C tests run`, Termux aarch64 after `4a2b871`):
  all five binaries PASS locally (`shims_host_test`, `fake_jni_host_test`,
  `loader_host_test`, `asset_layout_host_test`,
  `signal_guard_host_test`).
- Cross-compiled `bionic_abi.cpp`, `futex_shims.cpp`,
  `runtime_shims.cpp` and `fake_jni.cpp` for `x86_64-pc-freebsd12-elf`
  (OpenOrbis v0.5.4, `-DAXIOM_ORBIS=1`, `-Wall -Wextra`) with RC=0.
- Earlier CI runs `52077866529` (`b149f53`) and `52078372148` (`a63b57b`)
  failed the `Host shim tests` step on x86_64 because the canary-switching
  frames themselves had stack-protector checks; `4a2b871` fixed that.
- CI: **GREEN** - run `52078739955` on `4a2b871`; jobs `build`,
  `s1v-vulkan`, `s3-tls` all succeeded.  Build job ran all five host tests
  on x86_64 (log confirms `shims_host_test` `RESULT: PASS` with matching
  `guard`/`fs28_new` across 8 threads plus the attach thread,
  `fake_jni_host_test: PASS (unimplemented=0)`, `loader_host_test: PASS`,
  `asset_layout_host_test: PASS`, `signal_guard_host_test`
  `RESULT: PASS`).
- Artifact `Axiom` (build job), artifact id `17963128759`, 24,903,491
  bytes, downloaded and inspected under
  `/data/data/com.termux/files/usr/tmp/opencode/run12`:
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
    `ca59f29f7556be0a01f88d78d7968609eb256ee4e39cf7fd8a3f8b8ce74d91da`
    (this is the run-12 console package).
  - `build/eboot.bin`, 952,240 bytes, sha256
    `809a8895c0896ac23d8322d4f79431aa3abb6a63c12713f04805d9d5140ed6d7`
    (main app eboot, not the P4 binary).
  - `spikes/P4/build/obj/spike_p4.elf`, 1,284,944 bytes, sha256
    `356274a0c8114316317613dc5218d2fb0c4b2dc7242bee401f30df8ac489e49b`
    (run-12 P4 ELF for symbolization).
  - Do not reuse the run-11 pkg sha256
    `28aab18c06b5eb815b136af0c2e0f89c38b64c4c72cd0a059253a70093e6a1b6`
    or the old run-11 artifact id `17941309507`.

## Files created or changed
- 2026-12-27 - `src/shims/futex_shims.cpp` (new) - x86_64 futex syscall 202
  wait/wake/WAIT_BITSET/WAKE_BITSET with timeouts and wake counts.
- 2026-12-27 - `src/shims/internal.h` - futex bridge declarations and
  waiter-count test hook.
- 2026-12-27 - `src/shims/libc_shims.cpp` - syscall 202 dispatch to futex
  shim; guest `clock_gettime` through mapped host clock.
- 2026-12-27 - `src/shims/bionic_abi.cpp` - Orbis clock-id mapping under
  `AXIOM_ORBIS`.
- 2026-12-27 - `src/shims/runtime_shims.cpp` - process-wide canary, host
  canary save/restore, JNI attach init bridge, once-per-thread start log,
  detailed `__stack_chk_fail` thread + caller module/offset log, abort,
  `no_stack_protector` on switching frames.
- 2026-12-27 - `src/android/fake_jni.cpp` - `AttachCurrentThread` calls
  guest thread-init bridge; no-stack-protector annotations.
- 2026-12-27 - `src/loader.h`, `src/loader.cpp` - `module_resolve_address()`
  loader module+offset lookup.
- 2026-12-27 - `src/axiom_log.h` - log opened with `O_APPEND`/`fdopen
  ("a")` so signal-handler writes are not clobbered.
- 2026-12-27 - `tests/shims_host_test.cpp`,
  `tests/fake_jni_host_test.cpp`, `tests/loader_host_test.cpp` - tests for
  canary, TLS/start log, stack_chk_fail caller logging, module resolver,
  futex semantics, wake counts, bitsets and timeouts; fake-JNI attach
  initialization.
- 2026-12-27 - `docs/handoff/26-phase4-run10-status.md` - archived previous
  (run-10) handoff.
- 2026-12-27 - `docs/PHASE4-JNI.md` - run-11 record, fixes, verification
  and run-12 artifact details.
- 2026-12-27 - `README.md` - status updated for run 11 / run 12 pending.
- 2026-12-27 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Run-11 asset-path and step-6 progress (`setAssetFolder /data/axiom/assets/content`, `initializeNativeCode` registered, `Create a new NativeEngine:`) | **VERIFIED** | `~/P4.log` lines 3, 2593, 2596, 2683, 2714. |
| Run-11 `__stack_chk_fail` across guest threads from per-thread canary/global guard divergence + JNI attach TLS bypass | **VERIFIED (static + host reproduction)** | Old `thread_init()` code, log lines 2716-2719 around `AttachCurrentThread`; `test_process_wide_canary` and fake-JNI test fail before fix/pass after. Exact run-11 caller not recoverable (old log had no caller); console behavior **UNVERIFIED until run 12**. |
| Process-wide guest canary and host canary restore | **VERIFIED locally + CI x86_64 host tests** | `test_process_wide_canary` PASS (8 threads, fake fs canary, guard stable, idempotent, restore); console **UNVERIFIED until run 12**. |
| Guest thread-start TLS logging and `__stack_chk_fail` caller module+offset logging, then abort | **VERIFIED locally + CI x86_64 host tests** | `test_thread_start_log` and fork-based `test_stack_chk_fail_log` PASS; abort/no-return and caller module/offset checked; console **UNVERIFIED until run 12**. |
| O_APPEND log preserves fatal-signal lines (run-11 partial `SIGNAL:` line fixed) | **VERIFIED (code/static)** | `src/axiom_log.h` now `open(O_APPEND)` + `fdopen("a")`; console **UNVERIFIED until run 12**. |
| Futex syscall 202 (`WAIT`/`WAKE`/bitsets, timeouts, bitset masks, wake counts, errors) | **VERIFIED locally + CI x86_64 host tests** | Multi-threaded `test_futex_basic`, `test_futex_wake_counts`, `test_futex_bitsets_and_realtime` PASS; run 11 line 2720 confirmed guest reached `syscall(202)`; console **UNVERIFIED until run 12**. |
| Orbis clock-id mapping for futex/condvar/guest `clock_gettime` | **VERIFIED (cross-compile + reference)** | `clock_to_host()` maps under `AXIOM_ORBIS`; matches orbis-compat `orbis_clock.cpp`/`orbis_cv_fix.cpp`; x86_64-Orbis objects compile RC=0; console **UNVERIFIED until run 12**. |
| Host stack-protector safety of canary-switching frames | **VERIFIED in CI x86_64** | `4a2b871` made `no_stack_protector`; failing CI runs `52077866529`/`52078372148` now pass `Host shim tests` in run `52078739955`. |
| Real stack overwrite / too-small stack caused run-11 FATAL | **NO EVIDENCE** | No SIGSEGV/overflow preceded FATAL; old per-thread canary design accounts for mismatch. Keep stack full checks enabled and use new logging if it reappears. |
| AVX2 dispatch safe | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; gate remains open. |
| `PlatformParams.assetFolderPath` value | **OPEN** | Still `<assets>` root (`g_asset_dir`); no run-11 evidence it blocked before the stack-chk failure. |
| Host-side fake_jni `stat` layout | **OPEN RISK** | `src/android/fake_jni.cpp` calls OpenOrbis libc `stat` directly; unchanged (see `docs/STUB-AUDIT.md`). |

## What the user must do next
1. Download the `Axiom` artifact from green CI run `52078739955` (artifact
   id `17963128759`) and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes; sha256
   `ca59f29f7556be0a01f88d78d7968609eb256ee4e39cf7fd8a3f8b8ce74d91da`)
   from `/data/pkg` as before.  Do not reuse the run-11 pkg.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged
   (`assets/content` and `assets/android` already present); `/data/axiom/files`
   and `/data/axiom/cache` already exist.
3. Install and run P4 (run 12); wait ~30 s if it looks stuck, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`, and
   `/data/axiom/logs/last_step.txt` (include any retry files, naming which
   run produced which file).  Also report whether the console closed
   normally, froze, or showed a CE error, and confirm the pkg hash if
   convenient.
4. In the new log, check:
   - `thread start: tid=... self=... fs0=... fs28_old=... fs28_new=...
     guard=... errno=...` for each guest thread (including the JNI-attached
     thread if `AttachCurrentThread` runs); the `guard` and `fs28_new` values
     should match across threads.
   - No `FATAL: __stack_chk_fail`; if it still appears, it now includes
     `thread:` (tid, self, fs0, fs28, guard, errno) and `caller:
     module=... offset=... raw=...` lines and stops (SIGABRT); send those.
   - No `syscall(202) -> ENOSYS`; confirm the engine proceeds past
     `Create a new NativeEngine:` / lifecycle natives.
   - If a crash occurs, send the full `SIGNAL:` block; it should no longer
     be truncated and should name the module and offset.

## Open questions
- Does the process-wide canary + JNI attach init remove all
  `__stack_chk_fail` hits and let `NativeEngine`/`JNI_OnLoad` complete?
- Does the futex shim unblock libc++/pthread waits, and does the Orbis
  clock mapping make relative/absolute timeouts work on console?
- What is the next blocker after `Create a new NativeEngine:`: lifecycle
  callbacks (`onStartNative` etc.), `nativeInitClientSettings`, dictionary
  warning, or a new shim?
- Does `PlatformParams.assetFolderPath` need `<assets>/content` rather than
  `<assets>` root? Still no run evidence.
- Do `getProcessTimestamp` and `Class.getClassLoader` return values ever
  matter?
- AVX2 dispatch remains unproven; gate open.

## Next stage plan
1. Read run-12 `P4.log`/`P4.heartbeat`/`last_step.txt`; verify thread
   start/guard lines, absence of `__stack_chk_fail`, and futex progress.
2. If `__stack_chk_fail` recurs, symbolize the new `caller: module=...
   offset=...` against the uploaded run-12 `spike_p4.elf`
   (`sha 356274a0...`) or libroblox offset; do not disable checks.
3. If a futex or clock error appears, use the logged op/errno and live
   console test; otherwise fix the next concrete blocker from the run-12
   log.
4. Keep the AVX2 gate open until console evidence or emulation justifies
   lifting it.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan
1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046**
(x86_64 split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
