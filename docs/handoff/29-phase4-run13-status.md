# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING FOR CONSOLE RUN 14 (CI artifact ready)**

## Summary
P4 run 13 (supplied `~/P4.log` 215,551 bytes / 2,912 lines, sha256
`105e9520305c335c695c5b040e5b80fb444207a883849c1e2b9f4d64ffebc67e`;
`~/P4.heartbeat` 1,876 bytes, sha256
`0344c0d1f91c1fa6a0e04a68f059395f3c3c46b648131a9eabd2080c1bf840cc`,
both mtime 2026-12-27 11:13; no `last_step.txt` was present) verified the
run-12 fixes, reached NativeEngine initialization, and died in a real
`SIGSEGV` on a worker thread.  The repo-root `P4.log` / `P4.heartbeat` are
older run-12 copies and must not be overwritten or cited as run 13.

Run-13 facts verified from the log and the exact CI ELF (`spike_p4.elf` sha256
`6b7790304c2c0c32ac7c338c2a9b38e622fa67bf66a9a031291d5e7f6308da30`, downloaded
under `/data/data/com.termux/files/usr/tmp/opencode/run13`):
- Process-wide canary/TLS and real stack reporting worked: main thread
  `36523263296` had `stack=0x7eedfc000 size=2097152`; the faulting worker
  `36523266752` had `stack=0x7eeca0000 size=1048576`;
  a third guest thread `36523267904` had `stack=0x7eec8c000 size=65536`.
  All logged matching `fs28_new=guard=0x36e9b1ef1da300` and `altstack=ok`.
- Locale and GameTextInput/InputConnection stubs proceeded without
  `UNIMPLEMENTED` spam; the faulting worker logged
  `[android_main] Create a new NativeEngine:`, bind `DataModel services...`,
  `[FLog::NativeEngine] initializing.`, and
  `JNI: vm->GetEnv(version=0x10006) -> env=0x4dd278 call#10`.
- The third thread started during that initialization and logged
  `JNI: vm->AttachCurrentThread -> env=0x4dd278 call#1`.
- The fatal signal was:
  `SIGNAL: caught SIGSEGV tag=P4`, `fault address=0x7eec9fff8`, `si_code=0x2`,
  `rip=0x42c205 (spike_p4.elf+0x2c205)`,
  `rsp=0x7eeca0000 rbp=0x7eeca0020`, `rax=0x2 rdi=0x0`, `rsi=0x0`.
  `rsp` equals the faulting worker's stack base `0x7eeca0000`, and the fault
  address is 8 bytes below it (the guard page): the worker exhausted its
  1 MiB stack.
- Symbolization against the exact run-13 ELF resolves `0x2c205` to
  `axiom::shim::(anonymous namespace)::axiom_getspecific(unsigned int)` at its
  call to `key_vals_get()` (`src/shims/pthread_shims.cpp`); `rdi=0` is key 0.
  The deeper recursive/deep caller chain that consumed the stack is **not**
  recoverable from the run-13 log (it had no bounded rbp backtrace).

Task 1 (`5c09787`) makes stack exhaustion diagnosable without faulting inside
the handler:
- `src/signal_guard.{h,cpp}`: lock-free fixed per-thread stack-window registry
  (`kMaxStackWindows=256`, keyed by `thread_key()`), bounded `rbp` frame walk
  (`kMaxWalkFrames=32`, every read checked against the thread's readable stack
  window), x86_64/aarch64/Orbis `regs_from` support, automatic window
  registration from `signal_guard_ensure_thread_altstack`, and explicit
  `signal_guard_set_thread_stack` / `_clear_thread_stack` /
  `_get_thread_stack` APIs.  On non-Orbis hosts the window is derived from
  `/proc/self/maps` or `pthread_attr_getstack` minus the guard page so the
  handler never probes the guard page.
- `tests/signal_guard_host_test.cpp`: registry, bad-rbp, guard-rbp, fake
  chain, real 64 KiB overflow, SIGUSR1 sampler, and bounded frame tests.

Task 2 (`088e0e9`, test cleanup `c6e09ff`, x86_64 test frame fix `129688f`)
fixes the stack default and guard-size gap:
- `src/shims/pthread_shims.cpp`: `HostAttr` initialized with guest default
  `kDefaultGuestStackSize = 1 MiB`; `pthread_create` applies that default to
  `attr == NULL` and uninitialized guest attrs instead of forwarding to
  Orbis's 64 KiB host default.  `guardsize_set` distinguishes unset guard
  size from explicit 0; guest `pthread_attr_setguardsize` now propagates to
  host `pthread_attr_setguardsize`; `pthread_attr_getguardsize` was added and
  registered; `pthread_attr_setstacksize` rejects sizes below
  `AX_PTHREAD_STACK_MIN` (16 KiB); `pthread_getattr_np` reports guard size.
- `tests/shims_host_test.cpp`: NULL-attr and initialized-attr default stack
  checks, explicit >1 MiB stack with explicit guard sizes, 0 guard size,
  invalid stack sizes, and host attr propagation.  `c6e09ff` makes the test
  allocator-independent (tests 2 MiB / 3 MiB explicit stacks) after glibc's
  stack cache reused a 1 MiB block on CI.

Run-13 Task 3 stack-derivation audit:
- Android/Bionic guest default used by the shim is 1 MiB (`HostAttr` init
  value, `AX_PTHREAD_STACK_MIN=16384`); Orbis's native pthread default is
  64 KiB (measured by orbis-ports, recorded in `docs/GRAPHICS.md`,
  `docs/SPIKES.md`, `PROJECT_SPEC.md`).
- Before Task 2 the shim honored initialized attrs' `stacksize`, but not
  `attr == NULL` (it left host attr at Orbis's 64 KiB default), and it stored
  `guardsize` without propagating it or exposing `getguardsize`.
- Static scan of the user's `libroblox.so` found 55 direct
  `callq pthread_create@plt` sites in 47 functions. 46 pass NULL attr (or
  zeroed attr) and therefore requested the 64 KiB host default under the old
  shim; 9 pass a non-NULL attr. Explicit non-NULL stack sizes found are
  2 MiB (`0x2c81fa2`, `0x2c8886e`), 2,000,000 bytes (`0x4474b21`),
  128 KiB (`0x68bd4d3`/`0x68bd52e`), and a dynamic wrapper
  `0x2e59db6` (`r9d + 0x8000`, called only from `0x2e53311`). No direct site
  explicitly requests 65536 bytes; the run-13 64 KiB thread is consistent
  with a NULL-attr guest `pthread_create` inheriting Orbis's default.
  The exact libroblox call site that created thread `36523267904` is **not
  proven** from the stripped binary (the log had no pthread return address or
  caller trace).  After Task 2 all NULL-attr/uninit-attr sites get 1 MiB.

## Repo state
- GitHub repo: `1ncb/Axiom`, branch `main`.
- Code commits since run-13 source (`019e7bb`): `5c09787` (Task 1 bounded
  stack-window backtrace), `088e0e9` (Task 2 guest stack default + guard
  propagation), `c6e09ff` (allocator-independent pthread host test), `129688f`
  (x86_64 GCC frame-pointer host test fix).  This archive/handoff/docs update
  is a separate docs commit on top.
- `make -C tests run` on the Termux aarch64 host: all five host binaries PASS
  (`shims_host_test`, `fake_jni_host_test: PASS (unimplemented=0)`,
  `loader_host_test`, `asset_layout_host_test`, `signal_guard_host_test`).
- CI: **GREEN** — run `52120341180` on `129688f`; jobs `build`,
  `s1v-vulkan`, `s3-tls` all succeeded. The `build` log confirms the host
  shim tests on x86_64 PASS (`RESULT: PASS`, `fake_jni_host_test: PASS
  (unimplemented=0)`, `loader_host_test: PASS`, `asset_layout_host_test:
  PASS`, `RESULT: PASS`).
- Artifact `Axiom` id `17979284995`, 24,911,858 bytes, downloaded under
  `/data/data/com.termux/files/usr/tmp/opencode/run14` (from run
  `52120341180`):
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
    `73772f46ddc3fdc9e347761fb7c4cde73fca7ceb67dc07b6111df95f9f055c09`
    — the run-14 P4 console package.
  - `build/eboot.bin`, 952,784 bytes, sha256
    `1824636f6448a3996ea612e261fcd0c1fe0d10f5326a74522f74fda5bedd8434`.
  - `spikes/P4/build/obj/spike_p4.elf`, 1,303,616 bytes, sha256
    `c34e61f968559f32ab8213b28758909ec68079ceda50166b4add0c4ddc77647d`
    — use this exact CI ELF for symbolizing run 14.
  - Also in artifact: `IV0000-AXIM00001_00-AXIOMPS400000000.pkg` sha256
    `3b88a74523b42be4605d1338c06ee554bb54c90c946c206bdef29ea78de2757c`,
    `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
    `562fa9950f3c48e51be6ffe4ae9ee155f671bd6af59409f1b2e070770c1708b2`,
    `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
    `0db68e48757eef833c76f05b7b3f35651202c3a611a9ae9398b1ee258513520e`.
  - Do not reuse the run-13 pkg sha256
    `01b3008d1a3edfb9acf9eb92f6302a5380bbc94de21764476e1f8ea0ab72dc0b`
    (artifact id `17966785118`) or the run-12 pkg.

## Files created or changed
- 2026-12-27 - `src/signal_guard.h`, `src/signal_guard.cpp` - bounded
  per-thread stack-window registry and rbp walk; x86_64/aarch64/Orbis regs.
- 2026-12-27 - `src/shims/pthread_shims.cpp` - 1 MiB guest default for NULL/
  uninitialized attr, guardsize propagation, `getguardsize`, stacksize
  validation, getattr guardsize.
- 2026-12-27 - `tests/signal_guard_host_test.cpp` - bounded walk, stack-window,
  guard-page, real-overflow and sampler tests.
- 2026-12-27 - `tests/shims_host_test.cpp` - stack/guard/attr tests;
  allocator-independent explicit stack sizes.
- 2026-12-27 - `docs/handoff/28-phase4-run12-status.md` - archived previous
  (run-12) handoff.
- 2026-12-27 - `docs/PHASE4-JNI.md` - run-13 record, Tasks 1/2/3, run-14
  artifact details.
- 2026-12-27 - `README.md` - status updated for run 13 findings / run 14 next.
- 2026-12-27 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Run-13 crash at `spike_p4.elf+0x2c205` = `axiom_getspecific` -> `key_vals_get`, `rdi=0`, on 1 MiB worker stack with `rsp` at stack base and fault 8 bytes below it | **VERIFIED** | `~/P4.log` lines 2849, 2866-2876; exact ELF `run13/.../spike_p4.elf` sha `6b779030...` disassembly/symbolization. |
| Run-13 64 KiB thread stack existed and attached JNI once | **VERIFIED** | `~/P4.log` lines 2854, 2858 (`size=65536`, `AttachCurrentThread call#1`). |
| Run-13 deep stack-exhaustion call chain | **NOT YET IDENTIFIED** | Run-13 had no bounded frame backtrace; new Task 1 handler prints up to 32 bounded frames for run 14. Do not guess the recursion/call chain. |
| Exact libroblox site requesting the 64 KiB thread | **NOT PROVEN** | Static scan: 55 direct create sites/47 functions; 46 NULL-attr, explicit sites 2/1.9/0.125 MiB or dynamic `r9d+0x8000`; no direct 65536 request. |
| Shim pre-Task-2 NULL attr inherited Orbis 64 KiB default; guardsize not propagated; getguardsize absent | **VERIFIED** | `git show 5c09787:src/shims/pthread_shims.cpp`; Task 2 diff `088e0e9`. |
| Task 1 bounded stack-window backtrace and Task 2 stack/guard fixes | **VERIFIED locally + CI x86_64 host tests** | `5c09787`, `088e0e9`, `c6e09ff`, `129688f`; local `make -C tests run` all PASS; CI run `52120341180` green. Console behavior **UNVERIFIED until run 14**. |
| Past run-12/run-13 fixes (canary, tid, altstack, locale, State, InputConnection) | **VERIFIED in run 13** | Matching `fs28_new=guard`, tid prefixes, `altstack=ok`, `Create a new NativeEngine`, `initializing`, no `__stack_chk_fail`/futex `ENOSYS` before SIGSEGV. |
| AVX2 dispatch safe | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; gate remains open. |
| `PlatformParams.assetFolderPath` value | **OPEN** | Still `<assets>` root; run 13 progressed past it, no new evidence. |
| Host-side fake_jni `stat` layout | **OPEN RISK** | `src/android/fake_jni.cpp` calls OpenOrbis libc `stat` directly; unchanged (see `docs/STUB-AUDIT.md`). |

## What the user must do next
1. Download the `Axiom` artifact from green CI run `52120341180` (artifact
   id `17979284995`) and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes; sha256
   `73772f46ddc3fdc9e347761fb7c4cde73fca7ceb67dc07b6111df95f9f055c09`)
   from `/data/pkg` as before.  Do not reuse the run-13 pkg.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged
   (`assets/content` and `assets/android` already present); `/data/axiom/files`
   and `/data/axiom/cache` already exist.
3. Install and run P4 (run 14); wait ~30 s if it looks stuck, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`, and
   `/data/axiom/logs/last_step.txt` (include any retry files, naming which
   run produced which file).  Also report whether the console closed
   normally, froze, or showed a CE error, and confirm the pkg hash if
   convenient.
4. In the new log, check:
   - `thread start` lines: guest threads created with NULL/default attrs
     should now report `size=1048576` (or larger explicit values: 2 MiB,
     2,000,000, 128 KiB, or dynamic >=32 KiB) instead of the old 64 KiB
     Orbis default.
   - If a crash/signal occurs, send the full `SIGNAL:` block including the
     new `SIGNAL: frames (rbp walk, innermost first):` lines (bounded to 32
     frames, only within the thread's readable stack window), fault/register
     fields, and nested-fault/re-raise fallback lines.  Symbolize against
     the run-14 `spike_p4.elf` sha256 `c34e61f9...` (or libroblox offset).
   - If the process exits/aborts, send the `exit`/`abort`/`pthread_exit`
     tid/path lines and whether a guest signal-handler replacement warning
     appeared.
   - Confirm whether the engine now gets past the former run-13 crash point
     (post-`NativeEngine initializing.` / native lifecycle calls) and note
     any new blocker.

## Open questions
- What recursive or deep call chain exhausted the 1 MiB stack at
  `axiom_getspecific(0)`? Run 14's bounded rbp frames should identify it
  without touching the guard page; do not guess from the top frame alone.
- Does fixing the NULL-attr default from Orbis 64 KiB to guest 1 MiB change
  the engine's worker-thread behavior and get past `NativeEngine` init? Run
  14 is the first console test of this.
- Does the engine proceed into lifecycle callbacks (`onStartNative`, etc.),
  `nativeInitClientSettings`, and later game init now that locale/State/
  InputConnection defaults and thread stacks are fixed?
- Does `PlatformParams.assetFolderPath` need `<assets>/content` rather than
  `<assets>` root? Still no run-13 evidence.
- AVX2 dispatch remains unproven; gate open.
- Do `getProcessTimestamp` and `Class.getClassLoader` return values ever
  matter?

## Next stage plan
1. Read run-14 `P4.log`/`P4.heartbeat`/`last_step.txt`; verify default thread
   `size=` values now show 1 MiB and no 64 KiB NULL-attr threads remain.
2. If a `SIGNAL` block appears, use the bounded `frames (rbp walk...)` and
   symbolize against run-14 `spike_p4.elf` (`sha c34e61f9...`) or libroblox
   offset; identify the exact deep/recursive caller.  Do not disable stack
   checks or guard handlers.
3. Fix only the next concrete blocker shown by run-14 logs/host tests.
4. Keep the AVX2 gate open until console evidence or emulation justifies
   lifting it.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan
1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046**
(x86_64 split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
