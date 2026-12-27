# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING FOR CONSOLE RUN 13 (CI artifact ready)**

## Summary
P4 run 12 (supplied repo-root `P4.log` 208,336 bytes / 2,894 lines and
`P4.heartbeat` 1,869 bytes / 17 lines; no `last_step.txt`) verified the
run-11 fixes and then died silently again.  There was no `SIGNAL`, `RESULT`,
exit line, or `HB stopped`; the last log line (2894) was
`JNI: GetFieldID com/google/androidgamesdk/gametextinput/State.selectionEndI -> slot 2`,
and the heartbeat ended at
`HB 17 s alive step=step 6: GameActivity.initializeNativeCode stuck=1s guard=5/5 samples=3`.

Run 12 verified:
- Process-wide canary/TLS: two guest threads logged
  `thread start: tid=36523266752 self=0x880f4d2c0 ... fs28_new=0x361428b1273300 guard=0x361428b1273300`
  and `thread start: tid=36523267904 ... fs28_new=0x361428b1273300 guard=0x361428b1273300`
  (matching canary, no `__stack_chk_fail`).
- JNI attach path: `JNI: vm->AttachCurrentThread -> env=0x4f1268 call#1`.
- Progress to `[android_log] Roblox: ... [android_main] Create a new NativeEngine:`,
  `[FLog::NativeEngine] initializing.`, and the GameTextInput JNI lookups.
- No `syscall(202) -> ENOSYS` appeared in the run-12 log.
- Run-12 exposed three concrete fake-JNI gaps:
  - Locale (lines 2873-2877): SDK 33 selected
    `Configuration.getLocales()` (UNIMPLEMENTED, returned NULL), then
    `LocaleList.size()` (UNIMPLEMENTED, stub returned 0); native therefore
    skipped the locale loop at this point, but a non-null list would call
    `LocaleList.get(i)` and `Locale.getLanguage()/getScript()/getCountry()/
    getVariant()`, passing each result straight to `GetStringUTFChars` +
    `strlen` with no null check (verified by disassembling libroblox helper
    `0x2c7e030`).  Locale getters must return non-null strings.
  - GameTextInput State (lines 2879, 2892-2894): native resolved
    `State.text`/`selectionStart`/`selectionEnd` fields (slots 0/1/2) and
    later reads them via `GetStringUTFLength/GetStringUTFChars/GetIntField`;
    the fake object had zeroed fields (NULL `text`) by default and its
    `State.<init>(String;IIII)V` constructor did not copy arguments into
    fields.
  - InputConnection (lines 2882, 2884, 2888-2889): native resolved
    `setState(State)V`, `setSoftKeyboardActive(ZI)V`, `restartInput()V`;
    any invocation would have hit the unimplemented-method fallback.

Task 1 fixes (commit `e6d21fd`, 16 files, +802/-74) make the next silent
death visible rather than guessing at run 12's cause:
- **Per-thread alternate signal stacks** (`src/signal_guard.{h,cpp}`,
  `src/shims/runtime_shims.cpp`, `src/android/fake_jni.cpp`): each guest
  thread gets its own 64 KiB + 16 KiB runtime-allocated, 16 KiB-aligned,
  pre-touched altstack (also installed from `signal_guard_install()`),
  tracked in a guarded heap list by thread id and freed in `thread_fini()`
  only when it is the active altstack.  The static `alt_stack_storage`
  `.bss` buffer was removed to avoid the P4 run-4 `.bss` alignment
  under-mapping.  `thread_init()` now reports the real pthread stack base and
  size (`pthread_getattr_np`/`pthread_attr_getstack`) plus
  `altstack=... sp=... alt_size=... alt_err=...`.
- **Thread-id logging**: shim `log`/`logf` and fake-JNI `slog` lines now
  start with `[tid=<id>] `; JNI, signal, and exit-path lines carry the
  thread id.
- **Exit-path logging**: `pthread_exit`, `exit`, `_exit`, `_Exit`, `abort`,
  `quick_exit`, and `at_quick_exit` log tid/path; `raise`, `sigaction`,
  `signal`, `sigaltstack` shims log tid/path; guest signal-handler
  replacement warns even for reset to `SIG_DFL`/`SIG_IGN`;
  `axiom_assert`/`__android_log_assert`/`__stack_chk_fail` log explicit
  `-> abort()` branches.
- **Signal-handler safety**: the guard logs a nested fault inside the guard
  handler and logs `default re-raise returned; calling _exit(128+sig)` when
  re-raise returns, so the fallback path is visible.
- **Orbis ABI fixes** (`src/shims/bionic_abi.cpp`, `internal.h`,
  `libc_shims.cpp`): FreeBSD signal numbers (e.g. SIGBUS=10, SIGUSR1=30),
  FreeBSD `SA_*` bits, and the 24-byte Orbis `stack_t` layout
  (`sp@0, size@8, flags@16`).
- Host tests now link `signal_guard.cpp` into `shims_host_test`, link
  `signal_guard_host_test` with `-pthread`, and cover the new logging and
  per-thread altstack/exit behavior.  All five host test binaries PASS.

Task 2 fixes (commit `019e7bb`, 2 files, +136):
- `src/android/fake_jni.cpp`: `Configuration.getLocales()` returns a
  non-null `LocaleList` (one `java/util/Locale`); `LocaleList.size()`/`get`
  work via the list model; Locale getters return non-null strings
  `getLanguage()="en"`, `getScript()=""`, `getCountry()="US"`,
  `getVariant()=""` (matches the shims' `ro.product.locale=en-US`).
- GameTextInput `State` defaults: non-null empty `text` string and zero
  `selectionStart`/`selectionEnd`/`composingRegionStart`/
  `composingRegionEnd`; `State.<init>(String;IIII)V` copies its arguments
  into the fields (falling back to empty/non-null text if needed).
- `InputConnection.setState(State)V`, `setSoftKeyboardActive(ZI)V`, and
  `restartInput()V` are safe no-op stubs (no unimplemented-method fallback).
- `tests/fake_jni_host_test.cpp`: exercises the locale chain, State field
  defaults and constructor, and InputConnection callbacks, and asserts that
  none of these increments `unimplemented_count()`.

## Repo state
- GitHub repo: `1ncb/Axiom`, branch `main`.
- Code commits since run-12 source (`4a2b871`): `e6d21fd` (Task 1:
  per-thread altstack, tid logging, exit-path traces, signal/ABI fixes) and
  `019e7bb` (Task 2: locale, GameTextInput State, InputConnection defaults).
  This archive/handoff/docs update is a separate docs commit on top.
- Local host tests (`make -C tests run`, Termux aarch64 after `019e7bb`):
  all five binaries PASS locally (`shims_host_test` `RESULT: PASS` with
  per-thread `stack=`/`altstack=ok` lines and matching guards,
  `fake_jni_host_test: PASS (unimplemented=0)`, `loader_host_test: PASS`,
  `asset_layout_host_test: PASS`, `signal_guard_host_test: RESULT: PASS`).
- No OpenOrbis compiler is installed on the Termux host; Task 1/2 changed
  source was checked against the toolchain headers/symbols, and CI compiled
  the Orbis targets successfully in run `52085169033`.
- CI: **GREEN** - run `52085169033` on `019e7bb`; jobs `build`,
  `s1v-vulkan`, `s3-tls` all succeeded.  Build log confirms all five host
  test binaries PASS on x86_64.
- Artifact `Axiom` (build job), artifact id `17966785118`, 24,908,994 bytes,
  downloaded and inspected under
  `/data/data/com.termux/files/usr/tmp/opencode/run13`:
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
    `01b3008d1a3edfb9acf9eb92f6302a5380bbc94de21764476e1f8ea0ab72dc0b`
    (this is the run-13 console package).
  - `build/eboot.bin`, 952,608 bytes, sha256
    `d3ee5ca15edf31f35b99c5b6327beea169c6fac0e6e86adc959a2d0d75a3709f`
    (main app eboot, not the P4 binary).
  - `spikes/P4/build/obj/spike_p4.elf`, 1,286,248 bytes, sha256
    `6b7790304c2c0c32ac7c338c2a9b38e622fa67bf66a9a031291d5e7f6308da30`
    (run-13 P4 ELF for symbolization).
  - The artifact also contains `IV0000-AXIM00001_00-AXIOMPS400000000.pkg`,
    `IV0000-AXIS00001_00-SPIKES1000000000.pkg`, and
    `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg`; the P4 console package is
    `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` above.
  - Do not reuse the run-12 pkg sha256
    `ca59f29f7556be0a01f88d78d7968609eb256ee4e39cf7fd8a3f8b8ce74d91da`
    or the old run-12 artifact id `17963128759`.

## Files created or changed
- 2026-12-27 - `src/signal_guard.h`, `src/signal_guard.cpp` - per-thread
  runtime altstack list, guard-handler nested-fault/re-raise logs, Orbis
  stack layout, shim/link updates.
- 2026-12-27 - `src/shims/internal.h`, `src/shims/runtime_shims.cpp`,
  `src/shims/libc_shims.cpp`, `src/shims/bionic_abi.cpp`,
  `src/shims/pthread_shims.cpp`, `src/shims/shim_registry.cpp`,
  `src/shims/android_shims.cpp` - thread-id log prefix, real stack/altstack
  status, exit/abort/signal paths, FreeBSD signal/SA/stack_t ABI.
- 2026-12-27 - `src/android/fake_jni.cpp` - JNI `slog` tid prefix,
  per-thread altstack/JNI-attach interaction, locale defaults,
  GameTextInput State defaults/constructor, InputConnection no-op stubs.
- 2026-12-27 - `spikes/P4/spike_p4.cpp`, `spikes/P1/Makefile` - altstack /
  signal-guard link update.
- 2026-12-27 - `tests/shims_host_test.cpp`,
  `tests/signal_guard_host_test.cpp`, `tests/fake_jni_host_test.cpp`,
  `tests/Makefile` - per-thread altstack/exit/tid/ABI tests and locale/
  State/InputConnection fake-JNI tests.
- 2026-12-27 - `docs/handoff/27-phase4-run11-status.md` - archived previous
  (run-11) handoff.
- 2026-12-27 - `docs/PHASE4-JNI.md` - run-12 record, Task 1/2 fixes,
  verification and run-13 artifact details.
- 2026-12-27 - `README.md` - status updated for run 12 / run 13 pending.
- 2026-12-27 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Run-12 canary/TLS and JNI attach (`fs28_new`/`guard` match, `AttachCurrentThread`, no `__stack_chk_fail`) | **VERIFIED** | `P4.log` lines 2878, 2883, 2887; matching guard `0x361428b1273300`. |
| Run-12 progress to `Create a new NativeEngine:` and GameTextInput/locale JNI lookups | **VERIFIED** | `P4.log` lines 2873-2894; heartbeat `HB 17 ... step 6`. |
| Run-12 silent death cause | **NOT YET IDENTIFIED** | No `SIGNAL`/exit/result line; last line 2894; Task 1 adds tid/altstack/exit/signal visibility for run 13. Do not assume a specific crash. |
| Per-thread altstack (allocation, alignment, install, tracking, free) and real stack-size logging | **VERIFIED locally + CI x86_64 host tests** | Host `thread start` lines show `stack=... size=... altstack=ok sp=... alt_size=65536 alt_err=0`; tests exercise multi-thread setup/teardown; console **UNVERIFIED until run 13**. |
| Thread-id prefixes on JNI/shim logs and exit/signal path traces | **VERIFIED locally + CI x86_64 host tests** | `fake_jni_host_test` checks every line has `[tid=`; signal guard/shims tests PASS; console **UNVERIFIED until run 13**. |
| Orbis FreeBSD signal numbers/SA bits/24-byte `stack_t` ABI | **VERIFIED by source/toolchain reference + CI cross-build** | `bionic_abi.cpp`/`internal.h`/`libc_shims.cpp`; CI run 52085169033 built S1v/S3/Orbis targets green; console **UNVERIFIED until run 13**. |
| Locale defaults (`getLocales` non-null list, size 1/get Locale, non-null en/""/US/"") | **VERIFIED locally + CI x86_64 host tests** | New `fake_jni_host_test` assertions PASS, `unimplemented=0`; console **UNVERIFIED until run 13**. |
| GameTextInput State defaults/constructor and InputConnection no-op callbacks | **VERIFIED locally + CI x86_64 host tests** | New `fake_jni_host_test` assertions PASS, `unimplemented=0`; console **UNVERIFIED until run 13**. |
| AVX2 dispatch safe | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; gate remains open. |
| `PlatformParams.assetFolderPath` value | **OPEN** | Still `<assets>` root (`g_asset_dir`); no run-12 evidence it blocked before the silent death. |
| Host-side fake_jni `stat` layout | **OPEN RISK** | `src/android/fake_jni.cpp` calls OpenOrbis libc `stat` directly; unchanged (see `docs/STUB-AUDIT.md`). |

## What the user must do next
1. Download the `Axiom` artifact from green CI run `52085169033` (artifact
   id `17966785118`) and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes; sha256
   `01b3008d1a3edfb9acf9eb92f6302a5380bbc94de21764476e1f8ea0ab72dc0b`)
   from `/data/pkg` as before.  Do not reuse the run-12 pkg.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged
   (`assets/content` and `assets/android` already present); `/data/axiom/files`
   and `/data/axiom/cache` already exist.
3. Install and run P4 (run 13); wait ~30 s if it looks stuck, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`, and
   `/data/axiom/logs/last_step.txt` (include any retry files, naming which
   run produced which file).  Also report whether the console closed
   normally, froze, or showed a CE error, and confirm the pkg hash if
   convenient.
4. In the new log, check:
   - `thread start: tid=... self=... fs0=... fs28_old=... fs28_new=...
     guard=... errno=... stack=... size=... stack_rc=... altstack=ok
     sp=... alt_size=... alt_err=...` for each guest thread; the `guard` and
     `fs28_new` values should match across threads and `altstack=ok`.
   - Every JNI/shim line starts with `[tid=...]`; the failing thread can be
     correlated with the thread-start and signal/exit lines.
   - If a crash/signal occurs, send the full `SIGNAL:` block (module +
     offset, fault/NULL fields, nested-fault or re-raise fallback lines);
     symbolize against the run-13 `spike_p4.elf` sha256
     `6b779030...` or the libroblox offset.
   - If the process exits/aborts, send the `exit`/`abort`/`pthread_exit`
     tid/path lines and whether a guest signal-handler replacement warning
     appeared.
   - Confirm whether the locale `UNIMPLEMENTED` lines and State/
     InputConnection lookups now proceed without UNIMPLEMENTED method calls
     and reach lifecycle calls beyond `Create a new NativeEngine:`.

## Open questions
- Run 12 ended after `GetFieldID ...State.selectionEndI -> slot 2` with no
  signal/result/heartbeat stop.  Run 13's per-thread altstack + tid/exit/
  signal traces should identify the exact fault or exit path; do not guess
  the cause before reading its logs.
- Does the engine proceed past `NativeEngine initializing` into lifecycle
  callbacks (`onStartNative`, etc.) and `nativeInitClientSettings` now that
  locale/State/InputConnection stubs return valid data?
- Does `PlatformParams.assetFolderPath` need `<assets>/content` rather than
  `<assets>` root? Still no run-12 evidence.
- AVX2 dispatch remains unproven; gate open.
- Do `getProcessTimestamp` and `Class.getClassLoader` return values ever
  matter?

## Next stage plan
1. Read run-13 `P4.log`/`P4.heartbeat`/`last_step.txt`; verify per-thread
   altstack/stack lines, tid prefixes, and absence of silent termination.
2. If a `SIGNAL`/exit/abort line appears, symbolize the reported module +
   offset against the run-13 `spike_p4.elf` (`sha 6b779030...`) or libroblox
   offset; do not disable stack checks or guard handlers.
3. If locale/State/InputConnection paths now run, fix only the next concrete
   blocker shown by run-13 logs/host tests.
4. Keep the AVX2 gate open until console evidence or emulation justifies
   lifting it.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan
1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046**
(x86_64 split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
