# Phase 4 - fake JavaVM/JNIEnv bring-up

Status 2026-12-23: **first bring-up implemented, console run pending.**
Sources: `src/android/fake_jni.{h,cpp}` (with the AOSP `jni.h`),
`src/cpu_features.{h,cpp}`, `src/signal_guard.{h,cpp}`,
`spikes/P4/spike_p4.cpp`.

## 1. The gate: AVX2

`docs/S4-avx2-dispatch-20261223.md` says AVX2 dispatch is **not proven**:
22,529 AVX2 instructions in 187 functions / 37 regions, 0 of those functions
with `cpuid` in itself, a direct caller or a 2-hop caller, and 0 reads of the
AVX2 feature globals. Jaguar has no AVX2. Therefore:

- `src/cpu_features.cpp` reports the **real** CPU (CPUID leaves 0/1/7/0x80000001,
  OSXSAVE/XCR0 YMM state) and the kernel's own `/proc/cpuinfo` view. Nothing in
  Axiom spoofs a CPU feature: the Bionic shims report Android build properties
  (`ro.product.cpu.abi=x86_64`, `ro.build.version.sdk=33`) only.
- `src/signal_guard.cpp` installs SIGILL/SIGSEGV/SIGBUS/SIGFPE/SIGABRT handlers
  on an alternate signal stack. A fault logs the signal, `si_addr`, the module
  and offset (guest modules are registered by the loader harness), RIP/RSP/RBP
  and the last breadcrumbs, then re-raises with the default action. It writes
  with `write(2)` to a pre-opened descriptor - no malloc, no stdio.
  `signal_guard_install` now also reports, per signal, the `sigaction` return
  code and whether the handler read back is still ours; `signal_guard_owns`
  re-checks it later and the P4 heartbeat does so every second.
  `signal_guard_selftest` raises one recoverable SIGSEGV (the handler logs and
  returns) and is only run when `/data/axiom/signal_selftest` exists.
- P4 keeps the guard installed for the whole run. A SIGILL inside
  `libroblox.so` is therefore reported as `module=libroblox.so offset=0x...`
  instead of an anonymous crash. That is the runtime datum the static analysis
  could not produce.

The gate is **not lifted** by this change: only a console run that shows which
AVX2 function executes (or a working emulation) can lift it.

## 2. The fake JNI

- `JNINativeInterface` and `JNIInvokeInterface` are **fully populated**;
  `axiom::jni::table_complete()` (also checked by the host test) verifies that
  every entry after the reserved slots is non-null.
- Object model: classes are records, objects carry up to 32 fields, strings are
  UTF-8 (+ lazy UTF-16), arrays are real buffers, direct ByteBuffers wrap guest
  memory, `ArrayList`/`HashMap`/iterator/entry are implemented.
- `RegisterNatives` is fully implemented and logs
  `JNI: REGISTER NATIVE <class>.<name><sig> fn=<addr>`. `find_native(name)`
  returns a registered native by its Java method name - this is how the AGDK
  surface/input natives (not `Java_*` exports) are reached.
- Java behaviour implemented so far: `String`, `StringBuilder`, `Class`,
  `ClassLoader`, `File`, `AssetManager.open/list` over `/data/axiom/assets`,
  `InputStream`, `ByteBuffer`/`FloatBuffer`, `System`, `Thread`, `Looper`,
  `Handler`, `Process`, `SystemClock`, `Log`, `KeyEvent`/`MotionEvent` basics,
  Activity/Context getters, `DeviceParams`/`DeviceStaticParams`/
  `PlatformParams` defaults, `NativeGLJavaInterface` callback defaults,
  `Runnable`/listener no-ops.
- **Unimplemented policy:** log the class, method name and signature, return
  0/null/false, and count it. `/data/axiom/jni_strict` turns the next unknown
  into `__builtin_trap()` (logged by the signal guard with library+offset).
  No unknown is silently ignored.

## 3. Startup order used by P4

From ProsperoBlox's `gameactivity_host.c` (see `docs/PRIOR-ART.md`), logged
before every call:

1. all constructors (`.init_array`; this build's are all zero entries),
2. `JNI_OnLoad(vm, NULL)`,
3. `NativeSettingsInterface` setters (exception file, base URL, channel,
   platform name, cache/files/external dirs, base data dirs, fast log, version,
   HTTP proxy, device info),
4. `MainGameActivity.nativeSetAssetPath` / `nativeEnableVersionBFlagCache`,
5. `GameActivity.initializeNativeCode(...)`,
6. `onStartNative`, `onResumeNative`, `onSurfaceCreatedNative`,
   `onSurfaceChangedNative`, `onWindowFocusChangedNative`,
7. `nativeAppBridgeSetInitParams`,
8. `NativeGLInterface`: `nativeInitClientSettings`,
   `nativeSetAppPreviousExitReasons`,
   `nativePostClientSettingsLoadedInitialization3`, `nativeGameGlobalInit`,
   `nativeUpdateAdapterInit`, `nativeAppBridgeV2InitWithParams`,
   `nativePassCurrentDisplayRefreshRate(60)`,
   `setTaskSchedulerBackgroundMode(false)`,
   `nativeAppBridgeV2StartAppWithParams`, `nativeAppBridgeStartLuaAppDM`,
   `nativeAppBridgeV2UpdateSurfaceAppWithPlatformParams`.

This order is **prior-art-derived, not verified for 2.750.2046**. The P4 log
is what confirms or refutes it. Cordial logs have not been supplied and are not
guessed.

## 4. `ls_rbx_dyninit*` and `.init_array`

Verified on the user's own 2.750.2046 `libroblox.so` (2026-12-23; sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`):

- `DT_INIT_ARRAY` = `0x7367940`, `DT_INIT_ARRAYSZ` = 19024 (2378 entries). The
  section is **zero in the file** (`readelf -x .init_array`), as are the three
  `.fini_array` entries and `ls_rbx_dyninit2/3/5/6`.
- `DT_INIT` and `DT_PREINIT_ARRAY` are **absent**. A 5-byte `.init` section
  exists (`call 0x2861810`) but nothing in the dynamic table invokes it.
- `DT_ANDROID_RELA` (`.rela.dyn`, SHT_ANDROID_RELA, APS2, 593998 relocations)
  **does** fill them at load time: `readelf -r` shows **2378**
  `R_X86_64_RELATIVE` entries targeting `[0x7367940, 0x736c390)`, 3 targeting
  `.fini_array`, and 869 targeting the dyninit sections. This is the same as on
  Android: the linker applies the packed relocations; the array is not empty at
  runtime.
- A full disassembly scan found **no** RIP-relative operand pointing into
  `.init_array`, `.fini_array` or the dyninit sections - they are consumed by
  the dynamic linker through relocations, not read by engine code.
- Other libraries in the APK: only `libbacktrace-native.so` has a nonempty
  `.init_array` (2 entries); the rest have none.

**Correction (2026-12-23, after P4 run 2).** The earlier note here said that no
relocation covered `.init_array`. That was wrong: the analysis and
`src/loader.cpp` shared the same APS2 decoding bug. bionic applies a group's
offset/addend delta for **every** relocation in the group; the decoder added it
once per group, so every element after the first wrote to the same address.
With per-element deltas a standalone decoder reproduces `readelf` exactly for
all 593998 relocations (offset and addend), and all 2378 constructor slots are
non-null. P4 run 2 therefore logged `entries=2378 called=0 skipped=2378` not
because the library has no constructors but because the loader mis-applied
their relocations. `src/loader.cpp` is fixed and
`tests/loader_host_test.cpp` (test C) fails on the old decoder and passes on
the fixed one.

## 5. Files on the console

- Libraries: `/data/axiom/lib/` (the user's extracted APK x86_64 libraries).
- Assets: `/data/axiom/assets/`.
- Writable: `/data/axiom/files/`, `/data/axiom/cache/`.
- Logs: `/data/axiom/logs/P4.log` (normal lines + signal lines),
  `/data/axiom/logs/last_step.txt` (last completed step).
- Optional: `/data/axiom/jni_strict` (trap on the first unknown JNI answer),
  `/data/axiom/log_target.txt` (UDP log target), `/data/axiom/trace_relocs`,
  `/data/axiom/signal_selftest` (raise one recoverable SIGSEGV),
  `/data/axiom/logs/P4.heartbeat` (written by the heartbeat thread).

## 6. P4 run 1 (console, 2026-12-23) and run-2 instrumentation

Run 1: CPU AVX yes / AVX2 no; `libroblox.so` loaded with 593998 Android
relocations and 0 unsupported; 2378 constructor lines all `fn=0`; the log ends
at `STEP: step 3: JNI_OnLoad` with no SIGNAL line, no JNI line and no result
block; the user reports the console closed normally.

Run 2 adds, so the stop can be classified:

- guard status per signal (install rc + read-back ownership) and an optional
  recoverable self-test;
- `exit`/`_exit`/`_Exit`/`abort`/`pthread_exit` logged by their shims;
- guest `sigaction`/`signal` logged, with a warning when a guarded handler is
  replaced;
- `JavaVM` `GetEnv`/`AttachCurrentThread` calls logged, so the log shows how far
  `JNI_OnLoad` got even before its first `FindClass`;
- `entering JNI_OnLoad fn=... libroblox.so+0x...` and `returned from JNI_OnLoad`;
- a 1 Hz heartbeat in a separate file: lines keep coming on a hang, stop on an
  exit or crash, and carry the current step plus how many of the 5 guard
  handlers are still ours.

### Run 2 (console, 2026-12-23) - classification

- Guard installed for all five signals (`handler_ours=yes`); the alternate
  stack failed (`sigaltstack` rc != 0).
- Constructors: `entries=2378 called=0 skipped=2378` (the APS2 bug above).
- Last line: `STEP: entering JNI_OnLoad fn=0x2097fa853 libroblox.so+0x204e853`.
- No `SIGNAL:` block, no `exit`/`abort`/`pthread_exit` shim line, no guest
  `sigaction`/`signal` line, no `JNI:` line, and the heartbeat file is
  **0 bytes**. So the stop is unclassified: an exit through a path that
  bypassed the shims, a kill, or a hang all fit; the heartbeat did not
  distinguish them.
- Static follow-up in `JNI_OnLoad` (`0x204e853`): its first call
  (`0x204f23a`) installs Roblox's **own** `JNIInvokeInterface` over the JavaVM
  object (`vm->functions` is rewritten), so the run-2 `GetEnv`/`Attach` logging
  cannot fire after that point. The first logged JNI action would be
  `FindClass(com/roblox/universalapp/logging/LoggingProtocol)` at
  `0x204e8a8`; no such line exists, so the stop is before it.

### Run 3 (console, 2026-12-23) - classification: HANG in constructor 2

Files: `P4.log` (53 lines) and `P4.heartbeat` (133 lines). `last_step.txt` was
not supplied. The heartbeat's last line names the same constructor as the last
log line, so both files belong to this run.

Not an old build: the constructor lines carry real addresses
(`ctor libroblox.so 1/2378 fn=0x20a4569d0 libroblox.so+0x2caa9d0`,
`ctor libroblox.so 2/2378 fn=0x209343b40 libroblox.so+0x1b97b40`), not the
run-1/run-2 `fn=0` form.

Relocations: `DT_ANDROID_RELA: 593998 relocations decoded (header count
593998)` - no `MISMATCH` line - and the by-type counts sum consistently
(593911 RELATIVE + 65 GLOB_DAT + 22 type 64 = 593998, plus 560 JUMP_SLOT).
`DT_INIT_ARRAY ... entries=2378 non-null=2378`.

Evidence:
- Constructor 1 completed (constructor 2 was logged after it) and constructor
  2 was entered.
- `HB 133 s alive step=ctor libroblox.so 2/2378 fn=0x209343b40
  libroblox.so+0x1b97b40 guard=5/5` - the heartbeat kept writing for 133 s,
  the signal guard still owned all five handlers, and there is no `SIGNAL:`
  block and no `exit`/`abort`/`pthread_exit` shim line.
- No `=== AXIOM RESULT` block and no `HB stopped` line.

Inference (not evidence): the process was closed or killed at ~133 s while
constructor 2 was still running. This is a hang, not a crash and not an exit.

Static look at constructor 2 (`libroblox.so+0x1b97b40`, from the user's own
library, sha256 `6067...343d`):
- `0x1b97b40` is a 5-byte thunk: `jmp 0x1b97d20`.
- `0x1b97d20` is a C++ guard-protected one-time init on guard byte
  `0x74ab378` (`.bss`, initially zero): `__cxa_guard_acquire`, then body
  `0x300db73`, then `__cxa_guard_release`.
- The body registers a destructor (`0x300db57`, object `0x74ab358`) in
  libc++'s exit registry (`0x1b97d75`, which locks a futex-based internal mutex
  at `0x1b9c93c` / unlocks at `0x1b9d0aa`), then walks the `pb_defaults`
  pointer chain `[__start_pb_defaults 0x74473d8, __start_ls_rbx_fstates
  0x74473f0)`. Simulating that loop on the real file data terminates after
  1 iteration, so the chain itself is not the loop.
- The guard/mutex wait path is futex-based. Axiom's `syscall` shim implements
  only gettid/getpid/getppid/getuid/geteuid and returns `ENOSYS` for anything
  else (futex = 202). The log contains **no** `syscall(...) -> ENOSYS` line, so
  this run gives no evidence that the futex path was reached; it requires lock
  contention or guard re-entry, neither of which is proven.

So the hang is somewhere in the registry/allocator/mutex path of that static
initializer. It is not attributed to a specific instruction yet.

Instrumentation added for the next run:
- A watchdog thread sends `SIGUSR1` to the main thread every 5 s; the new
  sampler handler in `src/signal_guard.cpp` logs RIP/RSP/RBP, the module +
  offset and the breadcrumb ring with `write(2)`. The heartbeat now also shows
  `stuck=<seconds>` and `samples=<n>` so a target thread that never takes the
  signal is visible too.
- `sigaltstack` failure now reports its errno, the alternate stack is 16 KiB
  aligned (Orbis mapping granularity), and `SA_ONSTACK` is only requested when
  the alternate stack was actually installed.
- P4 logs the main thread's `RLIMIT_STACK` and the shim's thread-stack default.

### Run 4 (console, 2026-12-24) - crash before `main`; `.bss` under-mapped

The user ran the P4 package from CI run `51447460067` (commit `1a6dd4a`):
the console crashed immediately and did not update the logs. The supplied
`/data/axiom/logs/P4.log` and `P4.heartbeat` were still the stale run-3 files
(old line formats, no `samples=`/`stuck=` fields, no run-4 markers), so they
contain no run-4 data. Because `axiom_log_init("P4")` opens
`/data/axiom/logs/P4.log` with `fopen(..., "w")` as the first statement of
`main`, an unchanged log proves the process faulted **before `main`**.

Cause, verified against the run-4 P4 ELF and the OpenOrbis `create-fself`
source (`pkg/oelf/OELFGenProgramHeaders.go`):
- Run 4 added `alignas(16384)` to the function-local `alt_stack` in
  `src/signal_guard.cpp`. That raised `.bss` alignment from 16 to 0x4000 and
  moved `.bss` from `0x708d0` to `0x74000`, creating a `0x3730` gap after the
  last `.data` section (which ends at `0x708d0`).
- `create-fself` computes the read-write `PT_LOAD` `Memsz` as
  `(last .data addr - first .data addr) + last .data size + align(.bss size, 16)`;
  it never accounts for the alignment gap before `.bss`. In the run-4 ELF
  that gives `Memsz = 0x5de5a0`, mapping the segment only to `0x64e5a0`
  (page-rounded `0x650000`) while `.bss` ends at `0x651cc8`: the last
  `0x3728` bytes of `.bss` are outside the mapped segment.
- Those tail bytes hold live runtime state (in the equivalent CI-order link:
  `axiom_stdin/out/err`, `environ`, `__progname`, the shim's `g_sFE` and
  logger globals). The `.init_array` constructor
  `_GLOBAL__sub_I_stdio_shims.cpp` runs before `main` and writes
  `axiom_stdin` (at `0x6521e8` in that link), which faults while the signal
  guard is not yet installed. The process dies before `axiom_log_init`, so no
  log is truncated or written - matching the untouched files.
- Checked against run 3's ELF: `.bss` alignment 16, gap 0, the same formula
  covers `.bss` with +8 bytes slack.

Fix (`70edd8d`): remove `alignas(16384)` from the storage and keep `.bss`
alignment at 16; allocate `64 KiB + 16 KiB` and round `ss_sp` up to a 16 KiB
boundary by hand, so the alternate stack is still 16 KiB aligned without
raising the section alignment. Local rebuild with the CI link order: `.bss`
align 16, gap 0, `Memsz` maps to `0x651690` vs `.bss` end `0x651688` (+8
bytes slack); undefined imports unchanged from run 4. CI run `51527420408` on
`70edd8d` is green. Run 5's console logs will show whether the watchdog
sampler, heartbeat and signal guard work as intended.

