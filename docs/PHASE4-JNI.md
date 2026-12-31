# Phase 4 - fake JavaVM/JNIEnv bring-up

Status 2026-12-28: **run 15 verified the run-14 per-thread `JNIEnv` fix, passed lifecycle/surface setup and locale/theme calls, reached `nativeInitClientSettings`, and stopped on the old deferred DNS shim (`HttpError: DnsResolve`). Task 1 (`2a6c853`) implements the libSceNet resolver and `getaddrinfo`/`gethostbyname`; Task 2 (`eb012bb`) translates guest socket/cmsg/poll/ioctl ABI; the TLS CA bundle install (`a3d1a48`) mirrors the APK's Java copy so `CURLOPT_CAINFO` has a real file. Task 3 locale/theme is deferred (no evidence it blocked startup) and `ANativeWindow` requirements are documented for the graphics phase. Host tests pass locally and CI run `52254602665` is green on `a3d1a48`; flashable run-16 pkg is ready.**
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
  `PlatformParams` defaults, `Configuration.getLocales`/`LocaleList`/
  `Locale` defaults (non-null `en-US`), GameTextInput `State` fields/
  constructor, `InputConnection` no-op methods, `NativeGLJavaInterface`
  callback defaults, `Runnable`/listener no-ops.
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
- The guard/mutex wait path is futex-based. At run 5, Axiom's `syscall` shim
  implemented only gettid/getpid/getppid/getuid/geteuid and returned `ENOSYS`
  for anything else (futex = 202); the run-5 log contained **no**
  `syscall(...) -> ENOSYS` line, so that run gave no evidence the futex path
  was reached (it requires lock contention or guard re-entry, neither proven
  then). **Run-11 update:** syscall 202 is now implemented in
  `src/shims/futex_shims.cpp` (`b149f53`); run 11 did log
  `syscall(202) -> ENOSYS` at line 2720, so the shim is exercised next run.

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

### Run 5 (console, 2026-12-24) - sampler delivered once; Orbis/OpenOrbis ABI mismatch

The supplied `/data/axiom/logs/P4.log` and `P4.heartbeat` are run 5: they
carry the run-4 fix's markers (`P4 stack: main thread RLIMIT_STACK
soft=2097152 hard=2097152`, per-signal status, watchdog startup, real
constructor lines) and name `ctor libroblox.so 2/2378
fn=0x209343b40 libroblox.so+0x1b97b40`, not the stale run-3 files. The log is
3835 bytes; the heartbeat is 36 lines (3987 bytes), all with the same step.

What the run logged:
- `P4 signal guard: alternate stack=FAILED (sigaltstack errno=22 Invalid
  argument)`; all five `sigaction` calls returned 0 and read back `handler_ours=yes`.
- `P4 watchdog: every 5 s sends SIGUSR1 to the main thread ...`.
- Heartbeat: `samples=0` at HB 1-4 s, `samples=1` from HB 5-36 s, and
  `stuck=0s` on every line.
- One `SAMPLE:` block:
  `rip=0x20f26b698`, `module=libroblox.so offset=0x7abf698`,
  `rsp=0x209344f30 rbp=0x1`, `rdi=0x20e5cb38c`; `rax=` and `rsi=` are blank
  because `emit` omits zero values.
- Local read-only check of the user's `libroblox.so` (`6067...343d`, never
  committed): offset `0x7abf698` is inside `.bss` (`[0x7449200, 0x8416438)`,
  non-executable), so the logged RIP is not a real instruction pointer.

Root cause - OpenOrbis v0.5.4's musl headers expose a Linux-style ABI while
the console's libkernel implements the FreeBSD-derived Orbis ABI:
- `stack_t`: the header layout is `{sp@0, flags@8, size@16}`, but Orbis is
  `{sp@0, size@8, flags@16}` (24 bytes). Passing the header layout made
  `sigaltstack` read `ss_size=0` (from `flags`/padding) and
  `ss_flags=0x10000` (low half of 64 KiB), hence `EINVAL` (22).
- `ucontext_t`: the header puts Linux `mcontext` at offset `0x28` (gregs),
  while Orbis `Ucontext` is `0x500` bytes with the 16-byte sigmask, 48 reserved
  bytes and `Mcontext` at `0x40`. The old reads therefore landed on the wrong
  saved registers:

  | logged field | old read offset | actual Orbis slot | value |
  | --- | --- | --- | --- |
  | `rip` | `gregs[REG_RIP]` @ `0xa8` | `mc_r13` | `0x20f26b698` (`.bss`) |
  | `rsp` | `gregs[REG_RSP]` @ `0xa0` | `mc_r12` | `0x209344f30` (`libroblox.so+0x1b98f30`) |
  | `rbp` | `gregs[REG_RBP]` @ `0x78` | `mc_rax` | `1` |
  | `rdi` | `gregs[REG_RDI]` @ `0x68` | `mc_r8` | `0x20e5cb38c` |
  | `rsi` | `gregs[REG_RSI]` @ `0x70` | `mc_r9` | `0` (blank) |
  | `rax` | `gregs[REG_RAX]` @ `0x90` | `mc_r10` | `0` (blank) |

  These match constructor 2's callee saves at `libroblox.so+0x2c88ba0`
  (`r13=rdi=0x7abf698`, `r12=rsi=0x1b98f30` relocated) and prove the context
  itself was valid but was read at the wrong offsets.
- Signal flags: OpenOrbis defines Linux `SA_SIGINFO=4`,
  `SA_ONSTACK=0x08000000`, `SA_RESTART=0x10000000`; Orbis uses
  `SA_SIGINFO=0x40`, `SA_ONSTACK=1`, `SA_RESTART=2`, and bit `4` is
  `SA_RESETHAND`. The sampler was installed with flags `0x10000004`, so its
  first delivery reset signal 10 to `SIG_DFL`.
- Signal numbers: OpenOrbis Linux `SIGBUS=7` / `SIGUSR1=10` are Orbis
  `SIGEMT=7` / `SIGBUS=10` (Orbis `SIGBUS=10`, `SIGUSR1=30`). The watchdog
  sent 10 (Orbis SIGBUS) and the guard installed its labelled "SIGBUS" on 7
  (SIGEMT). The single delivered sample reset handler 10; at the next check
  `signal_guard_sampler_owns()` queried 10, saw default, and stopped. That
  explains `samples=0` through 4 s, `samples=1` from 5 s onward, and the single
  `SAMPLE:` block.
- `stuck=0s`: P4 called `clock_gettime(CLOCK_MONOTONIC)`, which the header
  defines as 1, but Orbis clock id 1 is `ORBIS_CLOCK_VIRTUAL` (process
  virtual/CPU time). With constructor 2 blocked, `tv_sec` stayed 0. Orbis wall
  monotonic is id 4.

Fixes:
- `cbcf8aa` (`src/signal_guard.cpp`): explicit `OrbisSigStack` (with
  static_asserts for offsets `0, 8, 16` and size 24); raw Orbis `Ucontext`
  reads at `rdi@0x48`, `rsi@0x50`, `rax@0x78`, `rbp@0x88`, `rip@0xe0`,
  `rsp@0xf8`; real Orbis flag bits; FreeBSD signal numbers (SIGILL=4,
  SIGABRT=6, SIGFPE=8, SIGBUS=10, SIGSEGV=11, SIGUSR1=30).
- `044ff1a` (`spikes/P4/spike_p4.cpp`): heartbeat uses clock id 4 under
  `AXIOM_ORBIS` with zero-initialized/error-checked timespecs, and P4's guard
  read-back list and watchdog target signal use the same Orbis signal numbers.

Verification: `make -C tests run` passes (host shims, fake JNI, loader); the
two files cross-compile with OpenOrbis v0.5.4; the built `signal_guard.o`
still has `.bss` alignment 16 (no `alignas`), `alt_stack_storage` at `.bss+0`,
Orbis stack fields at `+0/+8/+16`, fatal flags `0x41` / sampler flags `0x42`,
sampler signal 30, and the Orbis context offsets above. CI run `51535497263` on
`044ff1a` is recorded in `HANDOFF.md`.

At run 5 no futex shim was added because that run did not produce a valid
sampled RIP (the only sampled "rip" was `.bss` data). Other Axiom/Orbis call
sites and guest Bionic shim translations that use OpenOrbis compile-time clock
ids, signal numbers or signal flags (`src/shims/bionic_abi.cpp`,
`src/shims/runtime_shims.cpp`, `src/shims/libc_shims.cpp`,
`src/shims/linux_shims.cpp`, `src/android/fake_jni.cpp`) had the same header
mismatch but were not exercised by run 5; fix them from a dedicated ABI audit
or when a console run reaches them. The AVX2 gate remains open. **Run-11
update:** the futex shim (`b149f53`) and Orbis clock-id mapping (`a63b57b`,
including `src/shims/bionic_abi.cpp`) are now implemented; see the Run 11
record below.


### Run 6 (console, 2026-12-24) - ctor-2 allocator failure path; anonymous `mmap` ABI

Provenance:
- The supplied `~/P4.log` (7498 bytes, 199 lines) and `~/P4.heartbeat`
  (2334 bytes, 21 lines), both mtime 13:27:35, are run 6. They carry run 5's
  fixed Orbis signal/sampler output (`alternate stack=ok`, 10-frame rbp walk),
  `P4 allocator prewarm: skipped (calloc export missing)`, constructor 2, and
  four identical `SAMPLE:` blocks.
- `ci-artifacts/Axiom/eboot.bin` and the P4 `.pkg` are byte-for-byte the
  artifact from CI run `51568207877` on commit `54abc94` (downloaded 12:49,
  before `e8bde14`/`244050e`). `eboot.bin` sha256
  `4ef353f9b1b284aac27f0cae2cae3e9fdb65f3c8297f931620b367107f855dda`;
  P4 pkg sha256
  `e3c34203f41b42eadf6f841db2df55b7d9bd8ff65715600e62d76f266889b6a0`.
  Its strings contain `c81323e`'s table messages and lack `244050e`'s
  `%s fail addr=` diagnostic, confirming the source provenance. No `P4_2` or
  `P4_3` files were present.

What run 6 showed:
- Signal guard stayed installed (`guard=5/5`), sampler frames were valid
  (`rip=0x20a42e6bf` = `libroblox.so+0x2c826bf`, `rax=1`, `rdi=1`), and the
  heartbeat kept writing to 21 s.
- Frame chain:
  `0x2c88bc4 -> 0x1b98ef0 -> 0x6d56ffc -> 0x2c8c88b -> 0x2c8256c -> 0x2c82432 -> 0x2c88bc4 ...`
  Frame `0x2c8c88b` is the instruction after the allocator init's failure
  callback call at `0x2c8c889`, so constructor 2's allocator bootstrap took
  the failure path and its callback re-entered the same one-time init, whose
  guard stayed 1 (`rax=1` at the loser spin).

Static resolution against the user's `libroblox.so` (`6067...343d`):
- Allocator init `0x2c8c7e0` calls `sysconf(39)` (`_SC_PAGESIZE`), computes
  `len = (0x7b17ff + ps) & -ps`, then calls
  `mmap(NULL, len, PROT_NONE=0, 0x22, fd=0, off=0)` at `0x2c8c839`.
  Flags `0x22` are Bionic `MAP_PRIVATE(2)|MAP_ANONYMOUS(0x20)`.
  `mmap == -1` jumps directly to the failure path at `0x2c8c876`; only after
  a successful mapping does it call `mprotect(addr, len, RW)` at `0x2c8c852`.
- `axiom_sysconf(39)` translates to host `_SC_PAGESIZE`; OpenOrbis `libc.a`
  returns `0x4000` (Orbis 16 KB pages), so guest `len = 0x7b4000`.
- The OpenOrbis host headers use the FreeBSD-derived `MAP_ANON=0x1000`,
  `MAP_PRIVATE=2`, `MAP_FIXED=0x10`. FreeBSD 9
  `sys/vm/vm_mmap.c:sys_mmap` rejects `MAP_ANON` unless `fd == -1` and
  `offset == 0` with `EINVAL` (`(flags & MAP_ANON) && (fd != -1 || pos != 0)`).
  OpenOrbis `libc.a`'s `mmap.lo` is only `jmp mmap`; it does not normalize the
  fd/offset. The pre-fix shim translated the flags to host `0x1002` but passed
  the guest's `fd=0` straight to the Orbis host, so this first anonymous
  mapping fails with `EINVAL` and enters the allocator failure path above.
- The failure is earlier than the `mprotect` path; run 6's artifact already
  contained `c81323e`'s 16 KB mapping/table changes, so the earlier comment
  blaming a 4 KB-aligned base on `mprotect` was unsupported and has been
  corrected. Run 6 did not log the errno because the artifact predates the
  mmap/mprotect error logs (`244050e` only added the mprotect one).

Fix and instrumentation:
- `src/shims/libc_shims.cpp`: for guest `AX_MAP_ANONYMOUS`, always pass host
  `fd=-1`, `off=0` (Bionic ignores both for anonymous mappings). Log the first
  normalization, and log host mmap failures with guest and translated
  flags/fd/offset/errno (bounded budget), alongside the existing mprotect
  failure log. This makes the next console run confirm the normalization and
  any remaining failure reason.
- `tests/shims_host_test.cpp` + `tests/Makefile` (`-Wl,--wrap=mmap`): host
  test wraps `mmap` with the Orbis/FreeBSD contract (reject `MAP_ANONYMOUS`
  with `fd != -1 || off != 0` as `EINVAL`) and runs the exact guest allocator
  shape (`raw_len=0x7b17ff`, `PROT_NONE`, `AX_MAP_PRIVATE|AX_MAP_ANONYMOUS`,
  fd=0/off=0) followed by 16 KB mprotect and munmap. With the old shim the
  test fails with `p == MAP_FAILED` and `rejections=1`; with the fix
  `make -C tests run` passes all three test binaries.
- Local OpenOrbis cross-compile/link of the P4 ELF succeeds and the ELF has
  `.bss` alignment 16 with the RW segment covering `.bss`; `create-fself` is an
  x86_64 Linux binary and cannot execute on this aarch64 Termux host, so the
  flashable P4 artifact comes from CI.

Next console run should show either the constructors progressing past
constructor 2 (with `mmap: anon fd=0 ... -> fd=-1 ...` in `P4.log`) or a
specific `mmap fail` / `mprotect fail` line with errno.

### Run 7 (console, 2026-12-26) - all constructors + `JNI_OnLoad`; `current_path` crash; allocator fallback mmap failures

Provenance: the supplied `~/P4.log` (192,381 bytes, 2,730 lines) and
`~/P4.heartbeat` (1,867 bytes, 17 lines) carry run-7 markers (`mmap: anon
fd=0 ...`, `2378/2378` constructors called, `JNI_OnLoad -> 0x10006`, settings
and `nativeSetAssetPath` steps). They correspond to the run-7 package from
CI run `51579864598` (pkg sha256 `240d701f...c9e5`); the log itself does not
embed an artifact hash.

What run 7 showed:
- The anonymous-`mmap` normalization line appeared once and constructor 2 no
  longer blocked. All `2378/2378` constructor slots were called (`skipped=0`),
  `JNI_OnLoad` returned `0x10006`, all `NativeSettingsInterface` setters ran,
  and `MainGameActivity.nativeSetAssetPath` logged `setAssetFolder
  /data/axiom/assets`. The next line was `RBXCRASH: UnhandledException
  (N5boost10filesystem16filesystem_errorE boost::filesystem::current_path:
  Invalid argument)`. The supplied log ends there; no `SIGNAL:`/exit line or
  result block was present in the supplied files.
- The skipped allocator prewarm (`P4 allocator exports: ... calloc=0`;
  `allocator prewarm: skipped (calloc export missing)`) did not stop the run:
  constructors and `JNI_OnLoad` completed after it. No change made.
- `prctl(42)`, `prctl(41)` and repeated `prctl(1398164801)` were logged as not
  translated. `1398164801 = 0x53564d41` is Android `PR_SET_VMA_ANON_NAME`
  (naming an anonymous VMA); `42`/`41` are Linux `PR_GET_THP_DISABLE`/
  `PR_SET_THP_DISABLE`. Callers continued through constructors and
  `JNI_OnLoad`; these are not the run-7 blocker. No change made.
- Sixteen bounded `mmap fail` lines appeared starting after constructor 8,
  all identical: `addr=0 len=0x40010000 prot=0x3 flags=0x4022 fd=-1 off=0x0
  -> hflags=0x1002 hfd=-1 hoff=0x0 errno=22`. Guest flags `0x4022` are Bionic
  `MAP_PRIVATE(2)|MAP_ANONYMOUS(0x20)|MAP_NORESERVE(0x4000)`; OpenOrbis
  `bits/mman.h` undefines `MAP_NORESERVE`, so `mmap_flags_to_host` passes
  host `0x1002` (`MAP_PRIVATE|MAP_ANON`) and the host `mmap` fails with
  `EINVAL` (22). Static disassembly of the user's `libroblox.so` (`6067...343d`)
  traces the 1 GiB requests through `0x1b9dfad -> 0x1b99967 -> 0x1b99cde ->
  0x1b99e57 -> 0x1b99fc7`; `0x1b99fc7` is mimalloc's final regular fallback,
  which logs `unable to allocate OS memory (...)`; the huge-page fallback
  string at `0x4277ca` is `unable to allocate huge (1GiB) page, trying large
  (2MiB) pages instead (errno: %i)`. After the final fallback fails, the path
  returns error `0xc`/`NULL` and execution continues, matching the fact that
  all constructors and `JNI_OnLoad` completed. Axiom does not fake success or
  shrink the reservation; a bounded `caller=%p` field was added to the
  existing 16-line `mmap fail` log to confirm the requester on the next run.
- The host `EINVAL` is shown by the shim log. The internal Orbis cause is
  **inferred, not console-proven**: FreeBSD 9 `vm_map_insert` calls
  `swap_reserve(end - start)` for writable anonymous mappings and returns
  `KERN_RESOURCE_SHORTAGE` on failure; `vm_mmap_to_errno` maps that through
  `default:` to `EINVAL`. With `MAP_NORESERVE` dropped, a 1 GiB writable
  anonymous mapping attempts to charge swap and can hit that path. No fake
  `MAP_NORESERVE` flag bits or size workaround were added without proof.

`getcwd` root cause and fix (Task 1):
- Disassembly of the guest caller at `libroblox.so+0x21995bf` shows a 128-byte
  stack buffer passed to `getcwd(buf, 128)`, then a read of the guest
  `__errno()`: it retries on guest `ERANGE` (`0x22`, Bionic value 34), and
  otherwise records the error. Axiom had mapped guest `getcwd` directly to
  the host OpenOrbis libc `getcwd`, which is an always-failing stub (and
  `readlink` is an `ENOSYS` stub); it never updates Axiom's separate guest
  `errno`, leaving the stale guest `EINVAL` (22) that produced the boost
  `current_path` error.
- Implemented guest cwd state in `src/shims/libc_shims.cpp` (declared in
  `src/shims/internal.h`). On console the default cwd is the first existing
  writable directory among `/data/axiom/files`, `/data/axiom/cache`,
  `/data/axiom`; the host `getcwd` fallback is used only when no candidate
  exists (host tests). `getcwd` follows Linux semantics: `getcwd(NULL, 0)`
  allocates, `getcwd(NULL, size)` allocates only if it fits (else `ERANGE`),
  non-NULL `size == 0` is `EINVAL`, a short buffer is `ERANGE`, and all errors
  set guest errno. Added `chdir`/`fchdir` with guest errno translation and
  fd-path tracking, plus relative-path resolution in `open`/`__open_2`/`stat`/
  `lstat`/`statvfs`/`access`/`unlink`/`rmdir`/`mkdir`/`remove`/`rename`/
  `utime`/`utimes`/`readlink`/`__readlink_chk`/`realpath`/`opendir`/`fopen`.
  `realpath` resolves components itself with host `lstat`/`readlink` rather
  than the stubbed host `realpath`/`getcwd`; reading a symlink on console
  still depends on host `readlink`, which is an Orbis stub, so symlink
  targets are not console-verified.
- Added `test_guest_cwd` in `tests/shims_host_test.cpp` covering all `getcwd`
  forms, guest errno values, `/data/axiom`-independent host fallback, relative
  file operations after `chdir` without moving the host process cwd,
  `fchdir` errors/success, `realpath`, and rename/unlink/rmdir. Against the
  old shim the test fails (missing `chdir`/`fchdir`, stale guest errno); with
  the fix `make -C tests run` passes all three test binaries (registry 620
  symbols, coverage 505/505 P1 imports). Cross-syntax check with the
  OpenOrbis target succeeds. Console verification of run 9 is pending.

### Run 8 (console, 2026-12-26) - passed `getcwd`/path; `lstat("/")` stub crash; file/path fixes + log-once

Provenance: the supplied `~/P4.log` (192,692 bytes, 2,730 lines, mtime
2026-12-26 16:11:04) and `~/P4.heartbeat` (1,772 bytes, 16 lines) carry the
run-8 markers below. The log itself embeds no artifact hash; the package was
assumed to be the latest CI `main` artifact at run time per the prior handoff
(and must be matched to that CI run's artifact before run 9 is compared).

What run 8 showed:
- The getcwd/path-resolution fix worked for the tested calls: all `2378/2378`
  constructors ran, `JNI_OnLoad` returned `0x10006`, the 5/5 signal guard and
  settings setters ran, and the line before the crash was
  `setAssetFolder /data/axiom/assets` (`P4.log:2729`). `P4.heartbeat` stops at
  `HB 16 s alive step=call nativeSetFilesDirectory` while the log continued.
- `P4.log:2730`: `RBXCRASH: UnhandledException
  (N5boost10filesystem16filesystem_errorE boost::filesystem::status: Function
  not implemented: "/")`. Guest disassembly at `libroblox.so+0x2199f6f`
  calls `lstat@plt` at `0x2199fae` with `"/"`; OpenOrbis `libc.a` `lstat`
  tail-calls `fstatat`, whose stub writes host `0x4e` (`ENOSYS`, FreeBSD 78)
  and returns `-1`. Axiom exposed that as guest `AX_ENOSYS` (38), hence
  `"Function not implemented"`. Full import/stub evidence is in
  [docs/STUB-AUDIT.md](STUB-AUDIT.md).
- The 16 bounded `mmap fail` lines were identical, now with caller:
  `caller=0x2093460ad len=0x40010000 prot=0x3 flags=0x4022 -> hflags=0x1002
  errno=22` (guest `MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE`, host
  `MAP_NORESERVE` dropped, host `EINVAL`), and were non-fatal (execution
  continued to `nativeSetAssetPath`). 140 `prctl(1398164801)` lines repeated
  (`PR_SET_VMA_ANON_NAME`), with `prctl(42)` and `prctl(41)` once; also
  non-fatal. The allocator prewarm skip message and one
  `mmap: anon fd=0 off=0x0 -> fd=-1 off=0` line were present.

Task 1 - fix file/path imports (implemented in `src/shims/`):
- `stat`/`lstat` under `AXIOM_ORBIS` call `sceKernelStat(path, raw)` and
  `fstat` calls `_fstat(fd, raw)`; `detail::raw_stat_to_guest` translates the
  kernel's 120-byte raw FreeBSD amd64 layout by offset (offsets from
  orbis-compat `6922a7b6f4291a28edd239f1a4db50ed7aa00359`) into Bionic
  `Stat`. Kernel errors (`0x8002xxxx` or `-1`+host errno) go through
  `set_guest_errno_from_sce`/`errno_to_guest`. Host builds use host `stat`/
  `lstat`/`fstat` and fall back to `stat` if wrapped host `lstat` returns
  `ENOSYS`.
- `readlink`/`__readlink_chk` fall back on host `ENOSYS`: existing
  non-symlink -> guest `EINVAL`, missing -> `stat` error; `realpath` uses a
  component-walking resolver instead of host `realpath`/`getcwd`/`readlink`.
- `statvfs` under `AXIOM_ORBIS` opens the path, calls `fstatfs` (weak
  `__fstatfs` -> `_fstatfs`) and fills Bionic `StatVfs` fields; OpenOrbis
  libc's `statvfs` had discarded its result and never filled output.
- `utime`/`utimes` under `AXIOM_ORBIS` open + `sceKernelFutimes` + close
  (host libc's `utimensat` is an `ENOSYS` stub); `remove` stats first then
  chooses `rmdir`/`unlink` (host libc only retried on `EISDIR`);
  `readdir` copies `d_fileno`/`d_namlen` under Orbis.
- `posix_fallocate` now returns a guest error number and logs once on the
  host `ENOSYS` stub (functional allocation still unsupported); `gethostname`
  returns `"localhost"` rather than failing through the stub host `uname`;
  `fchown` fails with guest `ENOSYS` and logs once.
- Host tests extended in `tests/shims_host_test.cpp` and wrapped
  `lstat`/`readlink` in `tests/Makefile`: `"/"` stat/lstat/realpath,
  missing-path `ENOENT`, wrapped-`readlink` `EINVAL`, crafted 120-byte raw
  stat translation, `statvfs("/")`, `fstat` on `.`, `utime`/`utimes`,
  directory `remove`, `posix_fallocate`, `gethostname`. `make -C tests run`
  passes all three binaries (registry 620 symbols, coverage 505/505 P1
  imports).

Task 2 - unimplemented shims log once:
- `detail::log_once(key)` (mutex-protected, 256 entries) was added in
  `src/shims/shim_registry.cpp`; used for `prctl` per option, `syscall` per
  number, `fcntl` cmd/locks, `ioctl`, `clock_gettime`, `sysconf`,
  `tcgetattr`/`tcsetattr`, `system`, `fork`/`exec*`, `mallinfo`, gcov,
  GLES/EGL per function, media deferred calls, DNS deferred messages,
  `getauxval`, `__system_property_get` missing property,
  `ANativeWindow_fromSurface`, `timerfd`, `posix_fallocate`, `fchown`, and
  unresolved trap logs (first hit per symbol, hit counter still increments).

Task 3 - allocator behavior when the 1 GiB reservation fails (analysis only,
no allocator code changed):
- Static disassembly of the guest `libroblox.so` shows the outer allocator
  function at `0x1b99e57`; its mapping wrapper at `0x1b9a095` calls
  `mmap@plt` at `0x1b9a0a8` with `(addr, len, prot, flags, -1, 0)`, checks the
  result at `0x1b9a0ad`, and on success calls
  `prctl(0x53564d41, 0, addr, len)` at `0x1b9a0cf` (`PR_SET_VMA_ANON_NAME`);
  it returns the mapping or 0 on `MAP_FAILED` (the `caller=0x2093460ad`
  logged in run 8 is this wrapper's return address, not the outer callsite).
- When the caller's allow-large argument is zero, the outer function jumps
  directly from `0x1b99e81` to the regular fallback at `0x1b99fc7`. Otherwise
  it calls the wrapper at `0x1b99f2f` with flags `0x78040022` (or
  `0x54040022` depending on the global at `0x8415850`). If that first
  attempt fails, `0x1b99f4e` tests flag bits; for `0x78040022` it logs the
  huge-page fallback string at `0x4277ca` via `0x1b99f75` when the
  commit/allow flag permits, then retries at `0x1b99f89` with `0x54040022`.
  If the retry also fails (and the caller allows it), `0x1b99fc7` computes
  final regular fallback flags `(global_0x74285f0 << 14) | 0x22` and calls
  the wrapper at `0x1b99fdb`; on success it conditionally checks flags at
  `0x1b9a03f` and may call `madvise(addr, len, 14)` at `0x1b9a00d`, then
  returns the mapping or NULL at `0x1b9a012`. Other strings: `0x409b7a`
  `unable to allocate OS memory (...)` and `0x5e7e1c` `mimalloc`.
- Thus a failed 1 GiB mapping is handled without crashing or looping: the
  wrapper returns 0 for `MAP_FAILED`, the allocator tries its larger-page
  fallbacks when enabled and otherwise the regular fallback, and returns
  NULL/error to its caller if every attempt fails. In run 8 all 16 logged
  failures are regular-fallback calls (`flags=0x4022 -> hflags=0x1002`,
  `len=0x40010000`, host `errno=22`), consistent with the direct fallback
  path; no huge-page fallback log appeared. The host `EINVAL` is shown by the
  shim log. Why Orbis rejects the mapping is not proven: OpenOrbis drops
  `MAP_NORESERVE`, and a kernel swap-reservation failure is only the leading
  hypothesis from run 7. The failures were non-fatal: constructors and
  `JNI_OnLoad` continued (`prctl(1398164801)` was logged for other,
  successful mappings).
  No allocator behavior was changed without proof; the added caller field
  identifies the wrapper return address in the next log.


### Run 9 (console, 2026-12-26) - `nativeSetAssetPath` path layout fix (`<assets>/content`) and missing-folder logs

Provenance: the supplied `~/P4.log` and `~/P4.heartbeat` carry run-9
markers (`JNI_OnLoad -> 0x10006`, settings setters, then
`MainGameActivity.nativeSetAssetPath`). The log itself embeds no artifact
hash.

What run 9 showed:
- All `2378/2378` constructors ran, `JNI_OnLoad` returned `0x10006`, and all
  `NativeSettingsInterface` directory setters ran. The last logged native
  call was `MainGameActivity.nativeSetAssetPath`, which produced
  `[FLog::Output] setAssetFolder /data/axiom/assets`.
- The very next line was `RBXCRASH: UnhandledException
  (N5boost10filesystem16filesystem_errorE boost::filesystem::canonical: No such
  file or directory: "/data/axiom/android")`. The user's console has
  `/data/axiom/assets/content` and `/data/axiom/assets/android` (both
  populated), but no `/data/axiom/android`.
- `roblox_x86_64.apk` has the same layout: files under `assets/content/`
  (413 entries) and `assets/android/` (45 entries), e.g.
  `android/textures`, `android/fonts`, `android/terrain` are siblings of
  `content/`, not children of `assets/content`.

Disassembly of the user's `libroblox.so` (`6067...343d`) explains the path:
- `nativeSetAssetPath` (`0x2d25329`) calls internal `0x219839e`, which logs
  `setAssetFolder %s` (`0x4cb2a7`) with the raw argument, copies the string,
  and derives a sibling path from its parent. Helper `0x207570e` returns the
  parent prefix of a path (slash scan `0x2075762`, substring `0x2075830`);
  `0x21985c6` constructs the literal `"android"` (`0xa5b482`), `0x20754d8`
  appends it (`path::operator/=`), and `0x21994e0`/`0x219971b` canonicalize the
  result. With input `/data/axiom/assets`, the parent is `/data/axiom`, so the
  derived folder is `/data/axiom/android` - exactly the failing path. Passing
  `/data/axiom/assets/content` makes the parent `/data/axiom/assets`, so the
  sibling resolves to `/data/axiom/assets/android`, matching the APK and the
  console upload. This also matches ProsperoBlox's
  `nativeSetAssetPath(<assets>/content)` in [PRIOR-ART.md](PRIOR-ART.md).
- Other `NativeSettingsInterface` directory setters were checked by
  disassembly and only copy their own jstring argument into globals:
  `nativeSetCacheDirectory` (`0x207363e`), `nativeSetFilesDirectory`
  (`0x20736f1`), `nativeSetExternalDirectory` (`0x2d07b31`), and
  `nativeSetBaseDataDirectories` (`0x212d0c1`, two strings). None derives a
  sibling folder like `setAssetFolder`, so no equivalent path bug was found.
- `getProcessTimestamp` and `Class.getClassLoader` still log as
  unimplemented, but run 9 proceeded through the setters to
  `nativeSetAssetPath`; no evidence they blocked this run. Left unchanged.

Fix:
- Added `src/asset_layout.h`: derives `<root>`, `<root>/content`, and
  `<root>/android` from the APK assets root and checks for missing required
  folders without creating them.
- `spikes/P4/spike_p4.cpp`: keeps the AAssetManager root at
  `/data/axiom/assets` (guest asset names are `content/...` or `android/...`)
  for both the libandroid shim and fake JNI, but passes
  `/data/axiom/assets/content` to `MainGameActivity.nativeSetAssetPath`.
  Removed the unconditional `mkdir("/data/axiom/assets")`; startup now logs
  the derived paths and a `P4 required asset folder MISSING: <path>` line for
  each missing required folder (never creating it to hide the error).
- Added `tests/asset_layout_host_test.cpp` + Makefile target: verifies the
  `/content` path passed to the engine has parent `/data/axiom/assets` and
  sibling `/data/axiom/assets/android`, checks missing-folder reporting, and
  confirms the check does not create directories. `make -C tests run` passes
  all four binaries.
- CI run `51992083851` on code commit `ef00931` is green (`build`,
  `s1v-vulkan`, `s3-tls`); the build job ran all four host tests
  (`asset_layout_host_test: PASS`) and uploaded artifact `Axiom` id
  `17928979076` (P4 pkg `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`,
  6,619,136 bytes). Console verification is pending run 10.


### Run 10 (console, 2026-12-26) - ALooper NULL, `attr_for(NULL)` crash, blank signal fields

Provenance: supplied `~/P4.log` and `~/P4.heartbeat` carry run-10
evidence (run-9 asset-path fix active).  The log embeds no artifact hash;
CI run `51992432836` on `71dba90` built the run-10 package.

What run 10 showed:
- Asset startup passed: `P4 required asset folders: content and android
  present`, `setAssetFolder /data/axiom/assets/content`, and no
  `/data/axiom/android` canonical error.
- All `2378/2378` constructors ran and `JNI_OnLoad` returned `0x10006`;
  all `NativeSettingsInterface` setters and `MainGameActivity` natives ran.
- Step 6 `GameActivity.initializeNativeCode` logged
  `GameActivity: SDK version: 33`, then
  `GameActivity: Unable to retrieve native ALooper`, then
  `P4 initializeNativeCode -> 0x0`.
- The harness continued into step 7 (`no native handle - lifecycle natives
  not called`) and step 8 (`nativeAppBridgeSetInitParams` ->
  `nativeEngine is not created!`, `nativeInitClientSettings`, dictionary
  warning), then `SIGNAL: caught SIGSEGV tag=P4`:
  `fault address=` blank, `module=unknown offset=`, `rip=0x42996c (` /
  `unknown+0x0)`, `rax=`/`rdi=`/`rsi=` blank, `si_code=0x1`.

ALooper root cause and fix (commit `beff023`):
- Disassembly of `libroblox.so`
  `Java_com_google_androidgamesdk_GameActivity_initializeNativeCode`
  (`0x2c7c920` body) calls `ALooper_forThread@plt` at `0x2c7ca1b`; a NULL
  result logs `Unable to retrieve native ALooper` (`0x4de3c5`) and
  returns 0.
- Axiom's `axiom_ALooper_forThread()` returned the thread-local looper,
  which is NULL on the unprepared main thread.  ProsperoBlox
  `src/native_activity.c` returns `my_looper ? my_looper : &the_looper`
  (first prepared looper shared by unprepared threads).
- `src/shims/android_shims.cpp` now implements per-thread loopers with the
  shared fallback, wake pipe drain, Android `ALOOPER_EVENT_*` <->
  Linux `POLL*` translation, callback-return-0 fd removal, and exports
  `ALooper_pollAll`.
- `tests/shims_host_test.cpp` `test_alooper()` first failed (missing
  `ALooper_pollAll` and behavior checks), then passed after the fix.

Crash at `0x42996c` root cause and fix (commit `eff418a`):
- Exact CI clang-14 P4 ELF was uploaded by the workflow change in `8e7ec42`
  (CI run `52022808991`; source identical to run-10 `71dba90`):
  `spikes/P4/build/obj/spike_p4.elf` sha256
  `991da0cc0b32481335954c3f3f31bdee2dff70e6272d8d8d0d07871f57aaea21`.
- P4 load base is `0x400000`: `g_env_obj` is at ELF offset `0xed268`
  (matching `vm->GetEnv -> env=0x4ed268` in the log), so
  `rip=0x42996c` -> offset `0x2996c`.
- `addr2line`/`nm` on the exact ELF resolves `0x2996c` to
  `axiom::shim::(anonymous namespace)::attr_for(void*)`; the instruction
  at `0x2996c` is `movq (%rax), %rax` after loading the argument into
  `%rax`.  The blank fault address/`rax`/`rdi` are zeros hidden by the
  formatter: `attr_for(NULL)` dereferenced NULL.  Its caller
  `axiom_pthread_create` (`0x28744`) passed `attr` unconditionally even
  when the guest calls `pthread_create(thread, NULL, ...)`, which is valid.
- `src/shims/pthread_shims.cpp`: `attr_for()` returns nullptr for NULL
  argument and `axiom_pthread_create` guards `attr`.  Host test
  `test_pthread_null_attr` (shims_host_test.cpp) first segfaulted, then
  passed, covering `pthread_create(..., NULL, ...)` and `EINVAL` from
  `pthread_attr_setdetachstate(NULL, ...)`.

Signal formatter fix (commit `53788ff`):
- `emit()` printed `0x...` only when the value was nonzero, so zero fault
  address/registers/module offset appeared blank.  Presence is now
  explicit (`emit_fields`/`emit_hex`/`emit_hex2`).
- New `tests/signal_guard_host_test.cpp` (Makefile target) forks children
  that fault at NULL and in a registered PROT_NONE page, and checks
  `fault address=0x0`, `si_code=0x1`, `module=unknown offset=0x0`,
  `module=fakemod offset=0x0`, and (on x86_64) zero `rax`/`rdi`/`rsi`.
  It failed first with blank fields and passes locally and in CI x86_64.

P4 harness (commit `7b49256`):
- Registers the P4 executable range via linker symbols
  `__text_start`..`__eh_frame_end` as `spike_p4.elf` so future crashes in
  the harness name it instead of `module=unknown`.
- If `initializeNativeCode` returns 0, step 6 logs
  `initializeNativeCode returned 0; lifecycle natives and NativeGLInterface
  boot skipped`, writes a FAIL result with
  `GameActivity.initializeNativeCode returned 0`, and stops (skips steps
  7-9).  The dictionary warning and `getTheme` were left unchanged: run 10
  showed no evidence they caused the failure (the crash symbolicated to
  Axiom's `attr_for(NULL)`).

CI/artifact for run 11:
- `make -C tests run`: all five host test binaries PASS (shims, fake JNI,
  loader, asset layout, signal guard).
- CI run `52023934878` on `7b49256` is green (`build`, `s1v-vulkan`,
  `s3-tls`); build job ran all five host tests and uploaded artifact
  `Axiom` id `17941309507` (24,898,601 bytes):
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
    `28aab18c06b5eb815b136af0c2e0f89c38b64c4c72cd0a059253a70093e6a1b6`.
  - `build/eboot.bin`, 935,824 bytes, sha256
    `7f8a2b351fe8fd5b51659c92283f3b4993faa2abf75e572ab0c17639d9ff4f07`.
  - `spikes/P4/build/obj/spike_p4.elf`, 1,283,368 bytes, sha256
    `b8c22e0ea6654d10e1cf658b9846f11e1f115dda5a5f41eeb0940153437876c2`.
  Console verification is pending run 11.

### Run 11 (console, 2026-12-27) - guest-thread canary/TLS, futex 202, Orbis clocks

Provenance: supplied `~/P4.log` (198,252 bytes, 2,722 lines, mtime
2026-12-27 01:30:31) and `~/P4.heartbeat` (1,753 bytes, 16 lines).

Verified from the log:
- Line 3: `P4 required asset folders: content and android present`.
- Line 2593: `setAssetFolder /data/axiom/assets/content` (line 2594:
  `setExtraAssetFolder /data/axiom/assets/ExtraContent`), confirming the
  run-10 asset-path fix.
- Line 2596: `STEP: step 6: GameActivity.initializeNativeCode`; line 2683
  registers `GameActivity.initializeNativeCode(...)J`; line 2714 reaches
  `[android_main] Create a new NativeEngine:`.

Tail of the run:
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
Line 2722 is truncated/partial (the log ends there).  Heartbeat tail:
`HB 16 s alive step=entering JNI_OnLoad fn=0x2097fa853
libroblox.so+0x204e853 stuck=1s guard=5/5 samples=3`.

Root causes and fixes:
- **Process-wide guest stack canary (`b52cec9`)**: Bionic shares one canary
  between the `__stack_chk_guard` symbol and every thread's `%fs:0x28`.
  The old `thread_init()` reused a host thread's `fs:0x28` or generated a
  per-thread value and wrote it globally, so guest threads diverged without
  any overflow.  `AttachCurrentThread` bypassed guest TL init and
  `thread_fini()` never restored the host canary.  `ensure_stack_guard()`
  now atomically initializes one process-wide guard once; every guest thread
  writes that same value to `fs:0x28`; `ThreadCtx` saves the host canary and
  `thread_fini()` restores it; `AttachCurrentThread` /
  `AttachCurrentThreadAsDaemon` invoke the weak
  `axiom_shim_thread_init_for_jni()` bridge.  No checks were disabled and
  `__stack_chk_fail` still aborts.
- **TLS/caller logging and log integrity (`a8580e1`)**:
  `module_resolve_address()` in `src/loader.cpp` resolves an address inside a
  loaded module to module name + bias-relative offset under the registry
  lock.  `thread_init()` logs once per guest thread
  `thread start: tid=... self=... fs0=... fs28_old=... fs28_new=...
  guard=... errno=...`.  `axiom_stack_chk_fail` logs the same thread/TLS
  fields and `caller: module=... offset=... raw=...`, then calls `abort()`
  (with `_exit(127)` fallback).  `src/axiom_log.h` now opens the log
  `O_WRONLY|O_CREAT|O_TRUNC|O_APPEND` with `fdopen(..., "a")` so
  `signal_guard`'s separate `O_APPEND` writes cannot be overwritten by stale
  stdio offsets (addresses the truncated line 2722).  Run-11's old log had
  no caller/thread detail, so the exact failing function in that run is not
  recoverable; the new logging will identify it on any recurrence.
- **Futex syscall 202 (`b149f53`)**: new `src/shims/futex_shims.cpp`,
  dispatched from `axiom_syscall` in `src/shims/libc_shims.cpp`.  Implements
  `FUTEX_WAIT`, `FUTEX_WAKE`, `FUTEX_WAIT_BITSET`, `FUTEX_WAKE_BITSET`
  (private/shared flags), `FUTEX_CLOCK_REALTIME` only with WAIT_BITSET,
  relative WAIT and absolute BITSET deadlines using monotonic or realtime
  clocks, bitset matching, wake counts, alignment/null errors
  (`EINVAL`/`EFAULT`), wrong-value `EAGAIN`, timeout `ETIMEDOUT`, and
  logged-once `ENOSYS` for unsupported ops.  A global mutex plus a
  stack-allocated condition variable per waiter prevents lost wakeups.
- **Orbis clock-id mapping (`a63b57b`)**: OpenOrbis headers carry
  Linux/Android clock ids while the Orbis libkernel ABI is FreeBSD-style
  (0 realtime, 4 wall-clock monotonic, 1 process virtual).  Under
  `AXIOM_ORBIS`, `clock_to_host()` maps realtime/coarse-realtime to 0 and
  monotonic/raw/coarse/boottime to 4; futex deadlines/condattrs and guest
  `clock_gettime` use it.  Reference: orbis-ports/orbis-compat
  `src/orbis_clock.cpp` and `src/orbis_cv_fix.cpp` at
  `6922a7b6f4291a28edd239f1a4db50ed7aa00359`.
- **Host stack-protector fix (`4a2b871`)**: `thread_init`, `thread_fini`,
  the JNI init bridge and `AttachCurrentThread(AsDaemon)` are marked
  `no_stack_protector`; switching `fs:0x28` inside a frame whose own
  prologue saved the old canary would fail that frame's epilogue on x86_64.

Host tests (`make -C tests run`, all five PASS locally and in CI x86_64):
- `test_process_wide_canary`: 8 threads, fake pre-existing `fs:0x28`,
  shared guard stability/idempotence, host-canary restore; plus fake-JNI
  `AttachCurrentThread` initialization test.
- `test_thread_start_log` and fork-based `test_stack_chk_fail_log`: once-only
  start line with required fields; fatal path produces SIGABRT, does not
  return, and logs thread + caller module/offset.
- Loader tests: `module_resolve_address` base/offset, rejects addresses
  outside modules, forgets unloaded modules.
- Futex tests: wrong-value EAGAIN, wake/no-waiter counts, bad alignment/null
  pointers, zero bitset EINVAL, bad timespecs, unsupported ops/clock
  combination ENOSYS, relative WAIT and absolute MONOTONIC/REALTIME
  timeouts, 3-waiter wake counts, bitset masks, realtime waiter wake.
- Cross-compiled `bionic_abi.cpp`, `futex_shims.cpp`, `runtime_shims.cpp`
  and `fake_jni.cpp` with OpenOrbis v0.5.4 for
  `x86_64-pc-freebsd12-elf -DAXIOM_ORBIS=1` (RC=0).
- Earlier CI runs `52077866529` (`b149f53`) and `52078372148` (`a63b57b`)
  failed `Host shim tests` on x86_64 due to the stack-protector interaction;
  `4a2b871` fixed it.

CI/artifact for run 12:
- CI run `52078739955` on `4a2b871` is green (`build`, `s1v-vulkan`,
  `s3-tls`); build log confirms all five host test binaries PASS on x86_64.
- Artifact `Axiom` id `17963128759`, 24,903,491 bytes, downloaded under
  `/data/data/com.termux/files/usr/tmp/opencode/run12`:
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
    `ca59f29f7556be0a01f88d78d7968609eb256ee4e39cf7fd8a3f8b8ce74d91da`.
  - `build/eboot.bin`, 952,240 bytes, sha256
    `809a8895c0896ac23d8322d4f79431aa3abb6a63c12713f04805d9d5140ed6d7`.
  - `spikes/P4/build/obj/spike_p4.elf`, 1,284,944 bytes, sha256
    `356274a0c8114316317613dc5218d2fb0c4b2dc7242bee401f30df8ac489e49b`.
- Console verification is pending run 12.  Do not reuse the run-11 pkg
  (`28aab18c06b5eb815b136af0c2e0f89c38b64c4c72cd0a059253a70093e6a1b6`).

### Run 12 (console, 2026-12-27) - silent death after State field resolution; Task 1 visibility + Task 2 JNI defaults

Provenance: supplied repo-root `P4.log` (208,336 bytes, 2,894 lines) and
`P4.heartbeat` (1,869 bytes, 17 lines); no `last_step.txt` was present.

Verified from the log:
- Run-11 canary/TLS fixes worked: two guest threads logged
  `thread start` with matching `fs28_new=0x361428b1273300` and
  `guard=0x361428b1273300`; `JNI: vm->AttachCurrentThread -> env=0x4f1268 call#1`
  appeared; there was no `FATAL: __stack_chk_fail` and no
  `syscall(202) -> ENOSYS` in the log.
- The engine reached `GameActivity: SDK version: 33`,
  `[android_main] Create a new NativeEngine:`, and
  `[FLog::NativeEngine] initializing.`.
- The log ended at line 2894 with no `SIGNAL`, `RESULT`, exit line, or
  heartbeat stop:
  ```
  2873 JNI: call android/content/res/Configuration.getLocales()Landroid/os/LocaleList; (hit 1)
  2874 JNI: UNIMPLEMENTED Java method android/content/res/Configuration.getLocales()Landroid/os/LocaleList;
  2875 JNI: call android/os/LocaleList.size()I (hit 1)
  2876 JNI: UNIMPLEMENTED Java method android/os/LocaleList.size()I
  2878 thread start: tid=... fs28_new=0x361428b1273300 guard=0x361428b1273300 ...
  2879 JNI: FindClass(com/google/androidgamesdk/gametextinput/State)
  2880 JNI: FindClass(com/google/androidgamesdk/gametextinput/InputConnection)
  2887 JNI: vm->AttachCurrentThread -> env=0x4f1268 call#1
  2892 JNI: GetFieldID com/google/androidgamesdk/gametextinput/State.textLjava/lang/String; -> slot 0
  2893 JNI: GetFieldID com/google/androidgamesdk/gametextinput/State.selectionStartI -> slot 1
  2894 JNI: GetFieldID com/google/androidgamesdk/gametextinput/State.selectionEndI -> slot 2
  ```
  Heartbeat ended at
  `HB 17 s alive step=step 6: GameActivity.initializeNativeCode stuck=1s guard=5/5 samples=3`
  with no `HB stopped`.  The cause of this run-12 silent termination is not
  proven by the log; Task 1 adds the missing visibility rather than guessing.

Evidence-proven fake-JNI behavior needed (disassembly of libroblox
`0x2c7e030` + GameActivity/GameTextInput initialization):
- `Configuration.getLocales()`, `LocaleList.size()/get(i)`, and
  `Locale.getLanguage()/getScript()/getCountry()/getVariant()` were resolved
  on the SDK 33 path.  When a locale list is non-empty, the native helper
  calls each Locale getter, passes the result to `GetStringUTFChars`, and
  unconditionally calls `strlen`; non-null strings are required.  Run 12's
  NULL list/0 size made it skip the loop, so the stubs did not crash there.
- `State` fields `text`, `selectionStart`, `selectionEnd`,
  `composingRegionStart`, `composingRegionEnd` are read directly by native
  code; `State.<init>(String;IIII)V` is invoked via `NewObjectV`.  Default
  fields were NULL/0, so native `GetStringUTFLength/UTFChars` saw a NULL
  `text` jstring (safe only because fake JNI maps NULL text to `""`, not
  because the object was valid).
- `InputConnection.setState(State)V`, `setSoftKeyboardActive(ZI)V`, and
  `restartInput()V` were resolved; invoking them would have hit the
  generic unimplemented fallback.

Task 1 (`e6d21fd`) - visibility and per-thread signal safety:
- Per-thread alternate signal stacks in `src/signal_guard.{h,cpp}`: runtime
  `malloc(64 KiB + 16 KiB)` rounded manually to 16 KiB, pre-touched, tracked
  by thread id in a heap-linked list guarded by an atomic spinlock, installed
  by `signal_guard_install()` and `thread_init()`, and released by
  `thread_fini()` only when it is the thread's active altstack.  The static
  `alt_stack_storage` buffer was removed to avoid the run-4 `.bss` alignment
  under-mapping.
- `thread_init()` logs the real pthread stack via
  `pthread_getattr_np`/`pthread_attr_getstack` plus
  `altstack=ok sp=... alt_size=... alt_err=...`.
- `shim log/logf` and fake-JNI `slog` prefix every line with `[tid=<id>] `;
  JNI, signal, and exit-path lines carry the thread id.
- `pthread_exit`, `exit`, `_exit`, `_Exit`, `abort`, `quick_exit` log their
  tid/path; `at_quick_exit` exists; `raise`, `sigaction`, `signal`, and
  `sigaltstack` shims log tid/path; guest handler replacement warns even when
  resetting to `SIG_DFL`/`SIG_IGN`; `axiom_assert`,
  `__android_log_assert`, and `__stack_chk_fail` log the explicit `-> abort()`
  branch.
- `signal_guard.cpp` logs a nested fault inside the guard handler and logs
  `default re-raise returned; calling _exit(128+sig)` before `_exit`.
- Orbis ABI corrections in `src/shims/bionic_abi.cpp`, `internal.h`,
  `libc_shims.cpp`: FreeBSD signal numbers (SIGBUS=10, SIGUSR1=30, ...),
  FreeBSD `SA_*` bits, and Orbis's 24-byte `stack_t` layout
  (`sp@0,size@8,flags@16`).
- Tests updated: `shims_host_test` links `signal_guard.cpp`;
  `signal_guard_host_test` links `-pthread`; tests cover per-thread
  altstack/exit/tid logging and Orbis ABI constants.  `spikes/P1/Makefile`
  links `signal_guard.cpp`.

Task 2 (`019e7bb`) - safe fake JNI defaults for the run-12 exposed methods:
- `Configuration.getLocales()` returns a new non-null
  `android/os/LocaleList` (K_LIST) containing one `java/util/Locale`;
  `LocaleList.size()` returns 1 and `get(0)` returns that Locale.
- `Locale.getLanguage()="en"`, `getScript()=""`, `getCountry()="US"`,
  `getVariant()=""`; all are non-null new `java/lang/String` objects
  (consistent with the shims' `ro.product.locale=en-US`).
- `State` field defaults are `text=""` (non-null) and zero for all four int
  fields; `State.<init>(String;IIII)V` stores its five arguments into the
  fields (with a non-null empty-string fallback for a NULL text argument).
- `InputConnection.setState`, `setSoftKeyboardActive`, and `restartInput`
  return safely without calling the unimplemented fallback.
- `tests/fake_jni_host_test.cpp` exercises the full locale chain, State
  defaults and constructor, and InputConnection callbacks, and checks
  `unimplemented_count()` does not increase.

Host tests (`make -C tests run`, all five PASS locally and in CI x86_64):
- `shims_host_test` `RESULT: PASS`; `fake_jni_host_test: PASS
  (unimplemented=0)`; `loader_host_test: PASS`; `asset_layout_host_test:
  PASS`; `signal_guard_host_test: RESULT: PASS`.
- New assertions cover per-thread `stack=`/`altstack=ok` logs, matching
  guards, tid prefixes on all JNI lines, and no unimplemented methods for
  locale/State/InputConnection.

CI/artifact for run 13:
- CI run `52085169033` on `019e7bb` is green (`build`, `s1v-vulkan`,
  `s3-tls`); build log confirms all five host test binaries PASS on x86_64.
- Artifact `Axiom` id `17966785118`, 24,908,994 bytes, downloaded under
  `/data/data/com.termux/files/usr/tmp/opencode/run13`:
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
    `01b3008d1a3edfb9acf9eb92f6302a5380bbc94de21764476e1f8ea0ab72dc0b`.
  - `build/eboot.bin`, 952,608 bytes, sha256
    `d3ee5ca15edf31f35b99c5b6327beea169c6fac0e6e86adc959a2d0d75a3709f`.
  - `spikes/P4/build/obj/spike_p4.elf`, 1,286,248 bytes, sha256
    `6b7790304c2c0c32ac7c338c2a9b38e622fa67bf66a9a031291d5e7f6308da30`.
- Console verification is pending run 13.  Do not reuse the run-12 pkg
  (`ca59f29f7556be0a01f88d78d7968609eb256ee4e39cf7fd8a3f8b8ce74d91da`).

### Run 13 (console, 2026-12-27) - stack exhaustion at `axiom_getspecific`; bounded rbp backtrace + guest stack defaults

Provenance: `~/P4.log` 215,551 bytes / 2,912 lines, sha256
`105e9520305c335c695c5b040e5b80fb444207a883849c1e2b9f4d64ffebc67e`, and
`~/P4.heartbeat` 1,876 bytes, sha256
`0344c0d1f91c1fa6a0e04a68f059395f3c3c46b648131a9eabd2080c1bf840cc`
(both mtime 2026-12-27 11:13; no `last_step.txt`).  The repo-root `P4.log` /
`P4.heartbeat` are older run-12 copies, not run 13.  Exact run-13 CI ELF:
`spikes/P4/build/obj/spike_p4.elf` sha256
`6b7790304c2c0c32ac7c338c2a9b38e622fa67bf66a9a031291d5e7f6308da30`
(downloaded under `.../run13`).

Verified from run 13:
- Canary/TLS and real stack logs: main tid `36523263296`
  `stack=0x7eedfc000 size=2097152`; worker tid `36523266752`
  `stack=0x7eeca0000 size=1048576`; third thread tid `36523267904`
  `stack=0x7eec8c000 size=65536`; all matching
  `fs28_new=guard=0x36e9b1ef1da300 errno=0 altstack=ok`.
- Locale and GameTextInput/InputConnection paths proceeded with no
  `UNIMPLEMENTED` lines in the fault region; the faulting worker logged
  `[android_main] Create a new NativeEngine:`, repeated
  `onDataModelNotification: bind DataModel services...`,
  `[FLog::NativeEngine] initializing.`, and
  `JNI: vm->GetEnv(version=0x10006) -> env=0x4dd278 call#10`.
- The 64 KiB thread started during that init and logged
  `JNI: vm->AttachCurrentThread -> env=0x4dd278 call#1` (not the faulting
  thread).
- Fatal block: `SIGNAL: caught SIGSEGV tag=P4`,
  `fault address=0x7eec9fff8`, `si_code=0x2`,
  `module=unknown offset=0x0`, `rip=0x42c205` (`spike_p4.elf+0x2c205`),
  `rsp=0x7eeca0000 rbp=0x7eeca0020`, `rax=0x2 rdi=0x0 rsi=0x0`.
  Exact-ELF symbolization: `axiom::shim::(anonymous namespace)::axiom_getspecific(unsigned int)`
  at `src/shims/pthread_shims.cpp`, at its call to `key_vals_get()`
  (`0x2c205`); `rdi=0` is pthread key 0.  `rsp` is the 1 MiB worker's stack
  base and the fault address is 8 bytes below it (guard page), proving stack
  exhaustion.  The caller chain that exhausted the stack was not in run 13's
  log; Task 1 adds a bounded rbp walk for the next run.

Task 1 (`5c09787`) - bounded stack-exhaustion-safe rbp backtrace:
- `src/signal_guard.{h,cpp}`: lock-free fixed table of per-thread readable
  stack windows (`kMaxStackWindows=256`, keyed by `thread_key()`), registered
  automatically by `signal_guard_ensure_thread_altstack` and managed by
  `signal_guard_set_thread_stack` / `_clear_thread_stack` /
  `_get_thread_stack`.
- The fatal-signal and SIGUSR1 sampler walks are bounded to 32 frames and
  every candidate frame/return address read is checked against the current
  thread's registered stack window, so a stack overflow cannot recurse into
  the handler or probe the guard page.  On Linux/Bionic hosts the window is
  read from `/proc/self/maps` or `pthread_attr_getstack` minus guard page;
  Orbis uses `pthread_attr_getstack`.
- `regs_from` covers x86_64, aarch64, and Orbis ucontext layouts; tests cover
  registry, bad/beyond-window rbp, guard-page rbp, fake chains, real 64 KiB
  overflow, and SIGUSR1 sampler.

Task 2 (`088e0e9`, test fix `c6e09ff`, x86_64 test frame fix `129688f`) -
guest stack defaults and guard sizes:
- `HostAttr` has `kDefaultGuestStackSize = 1 MiB` (Bionic's default), now
  applied to `pthread_create(attr == NULL)` and uninitialized attrs rather
  than inheriting Orbis's 64 KiB host default.
- `HostAttr` records `guardsize_set` separately from `guardsize` so an
  explicit guest 0 is propagated while an unset value leaves the host default
  guard page alone.  `axiom_pthread_create` calls host
  `pthread_attr_setguardsize` when set; `axiom_attr_getguardsize` was added
  and registered; `axiom_pthread_getattr_np` reports guardsize;
  `axiom_attr_setstacksize` rejects `< AX_PTHREAD_STACK_MIN` (16 KiB).
- Host tests in `tests/shims_host_test.cpp` cover NULL attr, initialized
  default attr, explicit 2 MiB + 64 KiB guard, 3 MiB + 0 guard, invalid
  stacksize, and attr propagation.  `c6e09ff` makes stack-size checks
  allocator-independent (>1 MiB explicit sizes).  `129688f` makes
  `fault_null` keep a real rbp frame on x86_64 GCC.

Task 3 audit - Android/Orbis thread stack defaults, invoker, shim gaps:
- Guest/Bionic default stack recorded by the shim is 1 MiB
  (`AX_PTHREAD_STACK_MIN=16384`); Orbis's native pthread default is 64 KiB
  (measured by orbis-ports; `docs/GRAPHICS.md`, `docs/SPIKES.md`,
  `PROJECT_SPEC.md`).
- Pre-Task-2 shim honored initialized guest attr `stacksize`, but not
  `attr == NULL` (left host attr default 64 KiB), stored but never applied
  `guardsize`, omitted `pthread_attr_getguardsize`, and did not report
  guardsize from `pthread_attr_get_np`.  Task 2 fixes all four.
- Static scan of the user's stripped `libroblox.so` (sha256
  `60678784...`) found 55 direct `callq pthread_create@plt` sites in 47
  FDE functions.  46 sites pass NULL/zero attr (requesting Orbis's 64 KiB
  default under the old shim); 9 pass non-NULL attr.  Non-NULL explicit
  stack sizes: 2 MiB (`0x2c81fa2`, `0x2c8886e`), 2,000,000 bytes
  (`0x4474b21`), 128 KiB (`0x68bd4d3`/`0x68bd52e`), and one dynamic wrapper
  at `0x2e59db6` (`caller r9d + 0x8000`, sole caller `0x2e53311`).  No
  direct site explicitly requests 65536 bytes; the run-13 64 KiB thread is
  consistent with a NULL-attr `pthread_create` inheriting Orbis's default.
  Exact libroblox caller of thread `36523267904` is **not proven** from the
  stripped binary; after Task 2 all NULL/uninit-attr sites get 1 MiB.

Host tests and CI/artifact for run 14:
- Local Termux aarch64 `make -C tests run`: all five host binaries PASS
  (`shims_host_test`, `fake_jni_host_test` `unimplemented=0`,
  `loader_host_test`, `asset_layout_host_test`, `signal_guard_host_test`).
- CI run `52120341180` on `129688f` is green (`build`, `s1v-vulkan`,
  `s3-tls`); `build` log confirms host tests PASS on x86_64
  (`RESULT: PASS`, `fake_jni_host_test: PASS (unimplemented=0)`,
  `loader_host_test: PASS`, `asset_layout_host_test: PASS`,
  `RESULT: PASS`).
- Artifact `Axiom` id `17979284995`, 24,911,858 bytes, downloaded under
  `/data/data/com.termux/files/usr/tmp/opencode/run14`:
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
    `73772f46ddc3fdc9e347761fb7c4cde73fca7ceb67dc07b6111df95f9f055c09`
    (run-14 console package).
  - `build/eboot.bin`, 952,784 bytes, sha256
    `1824636f6448a3996ea612e261fcd0c1fe0d10f5326a74522f74fda5bedd8434`.
  - `spikes/P4/build/obj/spike_p4.elf`, 1,303,616 bytes, sha256
    `c34e61f968559f32ab8213b28758909ec68079ceda50166b4add0c4ddc77647d`.
- Console verification is pending run 14.  Do not reuse the run-13 pkg
  (`01b3008d1a3edfb9acf9eb92f6302a5380bbc94de21764476e1f8ea0ab72dc0b`).

### Run 14 (console, 2026-12-27) - per-thread JNIEnv wrapper recursion on a shared fake JNIEnv

Provenance: `~/P4.log` 216,925 bytes / 2,942 lines, sha256
`2ec457b393cdcc55903e456b1a784376ca72393509e2c1902b98340e45df7792`; and
`~/P4.heartbeat` 1,876 bytes, sha256
`f51b0062925ba3124f22564d13ccea8faae66cb347a348bde0a09a1596351fab`
(both mtime 2026-12-27 17:45:53; no `last_step.txt`; repo-root
`P4.log`/`P4.heartbeat` remain stale and were not used).  The guest binary
`libroblox.so` used for disassembly is sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`.

Verified from run 14:
- All 2378/2378 constructors ran; `JNI_OnLoad` logged
  `P4 JNI_OnLoad -> 0x10006` (called at `libroblox.so+0x204e853`), steps 4-6
  ran, and `P4 initializeNativeCode -> 0x200f55800`.  The heartbeat reached
  `HB 17 s alive step=step 6: GameActivity.initializeNativeCode stuck=2s
  guard=5/5 samples=3`.
- Both new worker threads now received the 1 MiB guest default:
  `tid=36523266752` had `stack=0x7eeca0000 size=1048576`, and
  `tid=36523267904` had `stack=0x7eeb9c000 size=1048576`, both with matching
  canary/`altstack=ok`.  The recurring-run-13 64 KiB NULL-attr thread issue is
  gone.
- Every thread's `GetEnv`/`AttachCurrentThread` in the log returned the same
  address: main `tid=36523263296` `GetEnv -> env=0x4e2a88` calls #1-#9,
  `tid=36523267904` `AttachCurrentThread -> env=0x4e2a88` call #1, and
  faulting worker `tid=36523266752` `GetEnv(version=0x10006) ->
  env=0x4e2a88 call#10`.
- The bounded rbp walk caught stack exhaustion on worker `tid=36523266752`:
  `SIGNAL: caught SIGSEGV tag=P4`, `fault address=0x7eec9fff8`, `si_code=0x2`,
  `rip=0x42cdc5 (spike_p4.elf+0x2cdc5)`, `rsp=0x7eeca0000 rbp=0x7eeca0020`,
  `rax=0x2 rdi=0x0 rsi=0x0`.  `rsp` is the worker stack base and the fault is
  8 bytes below it (guard page).  Innermost frames:
  `0x0: libroblox.so+0x2c823c7`, `0x1: +0x2c88e64`,
  `0x2: +0x20501ee`, and `0x3..0x1f: +0x2050268` repeated.

Disassembly proof on the exact `libroblox.so`:
- `JNI_OnLoad+0x9e7` (`0x204f23a`) replaces the process-wide `JavaVM`
  `functions` table with Roblox's static `JNIInvokeInterface` wrappers
  (`GetEnv` at `0x6d9a750`, `AttachCurrentThread` at `0x6d9a8b0`,
  `DetachCurrentThread` at `0x6d9aacc`, `AttachCurrentThreadAsDaemon` at
  `0x6d9ac6a`) and saves the original table at `0x7ac15d0`.
- Each of those VM wrappers calls the original VM function, then stores the
  returned `JNIEnv*` into the current thread's 32-byte context at `+0x18`
  (`0x1ba2ad0`, descriptor `0x7378928`) and calls `0x204f391(JNIEnv*)`.
- `0x204f391` obtains a zeroed per-thread `0x748`-byte `JNINativeInterface`
  from `0x2050080` -> `0x2cee960` (descriptor `0x7378968`, size `0x748`).
  If `env->functions` differs from that new table, it saves the previous
  `env->functions` in a per-thread 8-byte slot from `0x20500a0` ->
  `0x2cee960` (descriptor `0x7378948`, initial value copied from zeroed
  `.rodata` at `0x65c1a0`), copies the first four entries, fills slots
  `0x20..0x740` with Roblox wrappers, and writes `env->functions = new`.
  Slot `0x720` (`JNI_OnLoad+0x196f` = `0x20501c2`) is the wrapped
  `ExceptionCheck`.
- `0x20501c2` calls `0x2c88e50(&local, 0, 0)`.  In run 14 that returns false
  (`0x2c82350` uses guest pthread key `0x744bdc8`; the check loads
  `[*(0x2c82350())+0x28]`, which is null).  The false path at `0x205024e`
  loads the saved `JNIEnv*` from the per-thread context `+0x18`, gets the
  current thread's saved table via `0x20500a0`, and calls
  `saved_table[0x720](env)` at `0x2050262`; the return address is `0x2050268`,
  exactly the repeated frame in the signal walk.  The true path at
  `0x20501f2` uses the exception callback machinery and also returns via
  `0x2050268`.
- Axiom's old fake JNI returned the single global `_JNIEnv g_env_obj` for
  `GetEnv`/`AttachCurrentThread`.  The first thread set
  `g_env_obj.functions` to wrapper table `T1` and saved the original
  `&g_native_table` in its own TLS slot.  The worker then received the same
  `g_env_obj`, saw `env->functions == T1 != T2`, saved `T1` as its
  "original" table, and installed `T2`.  Its wrapper then called `T1[0x720]`
  = the same `0x20501c2`, which re-read the worker's saved table `T1` and
  looped forever until the stack hit the guard page.  This is a wrapper
  self-dispatch recursion, not an error-return shim retry loop.

API-layout check and fix:
- Real ART has one process-wide `JavaVMExt` (`JavaVM*`) but a per-thread
  `JNIEnvExt` (`JNIEnv*`); `GetEnv`/`AttachCurrentThread` return the calling
  thread's `JNIEnv`, and each `JNIEnv` has its own mutable `functions`
  pointer.  ProsperoBlox/FalsoJNI remains prior art only (`docs/PRIOR-ART.md`);
  Axiom's object model is its own, and no third-party code was copied.
- `f00970d` adds a failing-first host test in `tests/fake_jni_host_test.cpp`
  that simulates Roblox's per-thread wrapper installation and `ExceptionCheck`
  delegation across two threads.  On the old code it failed with
  `wr.env != env`, wrong `old_table`, recursion detected, and pending
  exception check false; `tests/Makefile` links `fake_jni_host_test` with
  `-pthread`.
- `e0ea199` replaces the global `_JNIEnv` with a host pthread-keyed,
  lazily allocated per-thread `_JNIEnv` whose `functions` starts at
  `&g_native_table`; `env()`, `GetEnv`, `AttachCurrentThread`, and
  `AttachCurrentThreadAsDaemon` all return the current thread's object, while
  `JavaVM` stays shared.  Each thread now independently saves the original
  table before installing its wrapper table.
- Local Termux aarch64 `make -C tests run`: all five host binaries PASS,
  including the new fake-JNI two-thread test (`unimplemented=0`).
- CI run `52134221404` on `e0ea199` is green (`build`, `s1v-vulkan`,
  `s3-tls`); the `build` log confirms `fake_jni_host_test: PASS
  (unimplemented=0)` and all host tests PASS.
- Artifact `Axiom` id `17985184050`, 24,912,167 bytes, downloaded under
  `/data/data/com.termux/files/usr/tmp/opencode/run15`:
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
    `5aeda5de30777cf91e15c98ec3f33c5f5115f7b98ae55b7d5adcf3820499dd18`
    (run-15 console package).
  - `build/eboot.bin`, 952,784 bytes, sha256
    `15b42cc3e63dda32c8e8a473d938bdcae792cb3d7c4ed8607fb2e1bc4e5c66e9`.
  - `spikes/P4/build/obj/spike_p4.elf`, 1,303,888 bytes, sha256
    `ed5a85a6baf63d37982f5f7518f3f3b2f390de03d48db31f6e9586090f1480b2`
    (use this exact ELF for symbolizing run 15).
  - Other packages: `IV0000-AXIM00001_00-AXIOMPS400000000.pkg` sha256
    `12e347089499f6cc0290aab7079a5378e637af3c8e0a57a8e0605b2ec2912445`;
    `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
    `fed2732e3c0325572246d73a2b0c7c470550f0cc4b80269cdd6384da51c5b32c`;
    `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
    `fc0a8e95d1dbf8c41b6d820f15f2112432ee815d94184ddecbc8c65fa4c09167`.
- Console verification is pending run 15.  Do not reuse the run-14 pkg
  (`73772f46ddc3fdc9e347761fb7c4cde73fca7ceb67dc07b6111df95f9f055c09`).

### Run 15 (console, 2026-12-27) - per-thread JNIEnv fixed; lifecycle/surface and locale/theme calls proceed; DNS blocks flags

Provenance: `~/P4.log` 233,696 bytes / 3,042 lines, sha256
`b08c9cbcd9a5936a54a8db6c3038fe487024fbfdec4cc0b9c3826f760972561a`;
`~/P4.heartbeat` 1,876 bytes / 17 lines, sha256
`1617c640ef28a1e60210697a3de076f5e7e8041027efa03fab01ac663ace61d0`
(both mtime 2026-12-27 18:14; no `last_step.txt`; repo-root
`P4.log`/`P4.heartbeat` remain stale and were not used).  The guest binary
used for static analysis is `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`.

Verified from run 15:
- All 2378/2378 constructors ran; `P4 JNI_OnLoad -> 0x10006` (line 2692),
  `P4 initializeNativeCode -> 0x200f55800` (line 2874), and the engine
  reached `[FLog::NativeEngine] initializing.`.
- The run-14 per-thread `JNIEnv` fix worked: main `tid=36523263296` logged
  `env=0x2003a14a0`, `tid=36523266752` logged `env=0x201e05340`, and
  `tid=36523267904` logged `env=0x201e05280`.  There was no `SIGNAL` block
  and no repeated `libroblox.so+0x2050268` recursion frame.
- Lifecycle and surface setup flowed: `STEP: step 7: lifecycle + surface`,
  `onSurfaceCreatedNative(8606013440)` logged
  `ANativeWindow_fromSurface: graphics layer not up yet` once,
  `APP_CMD_INIT_WINDOW: ... hasWindow = true, hasFocus = false`,
  `onSurfaceChangedNative(8606013440, 1920x1080)`, `APP_CMD_WINDOW_RESIZED`,
  and `APP_CMD_GAINED_FOCUS`.
- `NativeLocaleJavaInterface.getLocale()` (line 2981), `getRobloxLocale()`
  (line 3008), `getGameLocale()` (line 3011) and
  `NativeUserJavaInterface.getTheme()` (line 3014) each hit once and logged
  `UNIMPLEMENTED Java method`, but the engine then logged
  `[FLog::NativeEngine] setEngineSettings:` and continued to
  `nativeInitClientSettings`.  No error attributed to locale/theme appeared.
- The blocker was DNS: line 2955 logged
  `getaddrinfo(clientsettingscdn.roblox.com): DNS resolution deferred to
  Phase 5`; the flags worker logged `fetch flag exception: HttpError:
  DnsResolve`; line 3025 `P4 nativeInitClientSettings -> 1`;
  `nativePostClientSettingsLoadedInitialization3` ran; the last line (3042)
  was `RBXCRASH: FatalRuntimeError (Can't initialize the TaskScheduler before
  flags have been loaded)`.  Run 15 never reached TLS/CA loading.

Task 1 - DNS resolver (`2a6c853`):
- `src/shims/net_shims.cpp` now resolves IPv4 names on Orbis through
  libSceNet after network initialization: `sceSysmoduleLoadModuleInternal`
  with internal Net module `0x8000001C`, `sceNetInit()`,
  `sceNetPoolCreate("AxiomDns", 64*1024, 0)` once under a mutex,
  `sceNetResolverCreate`, `sceNetResolverStartNtoa(..., 5*1000*1000, 2, 0)`,
  then `sceNetResolverDestroy`.  The sequence was informed by ps4-kit's
  `runtime/ps4_net.cpp` (pinned in `docs/PRIOR-ART.md`; no code copied).
- `getaddrinfo`, `gethostbyname`, and `freeaddrinfo` synthesize Bionic
  layouts/results with Bionic `EAI_*` errors.  A 32-entry cache keeps
  successes 60 s and failures 5 s (lowercased names, trailing dots
  stripped); `localhost` resolves locally.  Safe logs record hostname,
  stage, error/native code, and the resolved address on success.  Host tests
  inject a resolver backend; `Makefile`, `spikes/P1/Makefile` and
  `spikes/P4/Makefile` link `-lSceNet -lSceSysmodule`.

Task 2 - socket/cmsg/poll/ioctl ABI translation (`eb012bb`):
- `bionic_abi.cpp` / `net_shims.cpp` explicitly translate guest Linux
  `MSG_*` flags to PS4/FreeBSD kernel values (`MSG_NOSIGNAL` -> `0x20000`,
  etc.) and poll bits in both directions; socket levels/options are mapped
  only where the kernel ABI is evidenced (`SO_*` names, `TCP_NODELAY`,
  `IPV6_V6ONLY` 26->27), with unsupported/unverified options returning a
  logged safe error rather than passing raw numbers.  `SO_ERROR` gets guest
  errno translation.
- Guest-layout control messages are converted to/from kernel layout for
  `sendmsg`/`recvmsg`; unsupported cmsg types log
  `sendmsg/recvmsg stage=cmsg level=... type=... error=unsupported` and fail
  instead of corrupting memory.  `MSG_CMSG_CLOEXEC` is handled in software.
- `accept4` is emulated with accept + `fcntl`; `recvmmsg`/`sendmmsg` loop
  over guest shims; `fcntl` translates `F_GETFL`/`F_SETFL` and emulates
  `F_DUPFD_CLOEXEC`; `FIONBIO`/`FIONREAD` are translated on `ioctl`; `writev`,
  `poll`/`select`/epoll translate guest errno and poll bits.  Host tests
  cover the new paths; Orbis cross-compilation succeeded.

TLS/CA path audit and fix (`a3d1a48`):
- Static analysis of the guest APK/native engine found:
  - Kotlin/Java startup (`classes.dex` `Lfi/f.invokeSuspend` ->
    `Lzj/d.c(AssetManager, Path)`) copies asset `ssl/cacert.pem` to
    `context.getFilesDir().resolve("exe/ssl/cacert.pem")` with
    `REPLACE_EXISTING`.
  - Native `nativeSetFilesDirectory` stores the files dir; its path builder
    produces `<filesDir>/exe`, and the engine checks
    `<filesDir>/exe/ssl/cacert.pem`, falling back to
    `<filesDir>/exe/cacert.pem` when the first stat is not a regular file;
    HTTP init passes that path to `CURLOPT_CAINFO`.
  - `libroblox.so` contains a statically linked OpenSSL and embeds the exact
    APK `assets/ssl/cacert.pem` (248,842 bytes, sha256
    `869545a59e7cf5f7f8edb9e1dfd28ff4472d2e237948ef65507c7659be69fcc2`)
    at file offset 6,876,388 (151 certificates), but the runtime path still
    expects the Java-copied file.
- Because Axiom does not execute ART/Kotlin, `src/asset_layout.h` adds
  `install_ca_bundle()` and `spikes/P4/spike_p4.cpp` copies
  `/data/axiom/assets/ssl/cacert.pem` to
  `/data/axiom/files/exe/ssl/cacert.pem` at startup (creating
  `files/exe/ssl`, writing a `.tmp` then renaming).  It logs
  `P4 TLS CA bundle: installed <src> -> <dst>` or
  `P4 TLS CA bundle: NOT installed (<reason>); source=<src> dest=<dst>`.
  Certificate checking is never disabled.  Host tests cover install,
  overwrite, missing-source failure and cleanup.  The console must contain
  the source asset `/data/axiom/assets/ssl/cacert.pem`.

Task 3 decision and `ANativeWindow` requirements:
- No fake locale/theme settings were added.  Run 15 proves the calls
  returned null/unimplemented yet startup continued through
  `setEngineSettings`; there is no evidence they matter to the blocker, so
  `getRobloxLocale`, `getGameLocale` and `getTheme` remain deferred.
- `ANativeWindow` real implementation is deferred to the graphics phase.  Run
  15 showed the current fake 1280x720 window did not block progress.  Guest
  dynamic imports include `ANativeWindow_fromSurface`,
  `ANativeWindow_acquire`, `ANativeWindow_release`,
  `ANativeWindow_getWidth`, `ANativeWindow_getHeight`,
  `AHardwareBuffer_acquire`, `AHardwareBuffer_release`,
  `eglCreateWindowSurface`, `eglCreatePbufferSurface`; strings also reference
  `ANativeWindow_setFrameRateWithChangeStrategy` (2) and
  `AHardwareBuffer_describe` (1).  Current shims (`src/shims/android_shims.cpp`)
  return one static fake window, no-op acquire/release, and lack those two
  optional symbols; fake JNI only has `android/view/Surface`,
  `SurfaceHolder`, `SurfaceTexture` placeholders.  Next graphics work needs a
  per-`Surface` native-window handle wired to
  `onSurfaceCreatedNative`/`onSurfaceChangedNative`/`onSurfaceDestroyedNative`,
  dimensions from the lifecycle (`1920x1080` in run 15), refcounted thread-safe
  acquire/release, `ANativeWindow_setFrameRateWithChangeStrategy` (no-op/logged
  or frame pacing), and `AHardwareBuffer_acquire/describe/release` for the
  RADV/VideoOut presentation path.

CI and artifact for run 16:
- CI run `52254602665` on `a3d1a48` is green (`build`, `s1v-vulkan`,
  `s3-tls`); the `build` log confirms all host tests PASS on x86_64 including
  `asset_layout_host_test: PASS` and `fake_jni_host_test: PASS
  (unimplemented=0)`.
- Artifact `Axiom` id `18033915653`, 24,927,621 bytes, downloaded under
  `/data/data/com.termux/files/usr/tmp/opencode/run17`:
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
    `eba62c9c8ff20791d5c33c529cf569bd67948fd24ab22df17e2eabccb8f406bd`
    (run-16 console package).
  - `build/eboot.bin`, 970,896 bytes, sha256
    `f4a16c49fa181ed542e006461744b6e520cd111d03051741c92a7a97dad4242a`.
  - `spikes/P4/build/obj/spike_p4.elf`, 1,324,088 bytes, sha256
    `ed4a10b73f6fcf6f4f818ae865a5703dbf751a9bc3023eaf8724f3b3e2f0ade2`
    (use this exact ELF for symbolizing run 16).
  - Other packages: `IV0000-AXIM00001_00-AXIOMPS400000000.pkg` sha256
    `9953309037e0d858006f557b53f1abf7a131c1da42239f1b1f4ed7c09d84332e`;
    `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
    `683690d760c71a71b577551d5ecdaed288129f96a410dfcfb68366ef05d0274f`;
    `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
    `ec9828edbb07e47f0bc1d2139740ad15e282ea911d1b9fe56603e441a7aa4afb`.
- Console verification of the DNS, socket ABI and CA fixes is pending run 16.
  Do not reuse the intermediate Task-2 artifact (`52252866079`, pkg sha256
  `fdd126e1d866a1cc9e1a5643106e603a653922afcea9a25d5792d1ba71dfef69`) or
  the run-15 pkg (`5aeda5de...`).

### Run 17 (console, 2026-12-29) - DNS resolves; `HttpError: InvalidUrl` blocks flags; CA still inaccessible; side-table diagnostic added

Provenance: `~/P4.log` 3,040 lines, sha256
`f569309bbf85eed729a9ebfa88da56bd4fe440ea68b2f4ddacda04c9d8b5812a`;
`~/P4.heartbeat` 19 lines, sha256
`35609c9a8bc95ace266c1a7974f069b6a08f7daea8a1d41c9a824196f64cb514`
(no `last_step.txt`).  The guest binary used for static analysis is
`libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`.

Verified from run 17:
- All 2,378/2,378 constructors ran; `P4 JNI_OnLoad -> 0x10006`,
  `P4 initializeNativeCode -> 0x200f55800`, and startup steps 1-8 ran.
  There was no `SIGNAL:` block: the run-16 logger crash did not recur.
- `MainGameActivity.getNativeHelper()` and `bootstrapTheApp()` no longer
  logged `UNIMPLEMENTED`; the async bootstrap request line appeared and the
  callback chain proceeded to `nativePostClientSettingsLoadedInitialization3`.
- The Zstd client-settings dictionary warnings remained:
  `Dictionary file does not exist or is empty: a2efd5754a08f408724fb4ddddc139a9ece835ccb7fd620517255ab955187eee.dict`
  and `Dictionary not found at /data/axiom/assets/android/, disabling for
  client settings`.
- The CA bundle is still **NOT installed** (line 6):
  `P4 TLS CA bundle: NOT installed (source
  /data/axiom/assets/ssl/cacert.pem missing or not a regular file
  (stat_rc=-1 errno=13 st_mode=0x00000000 st_size=0 isreg=0));
  source=/data/axiom/assets/ssl/cacert.pem
  dest=/data/axiom/files/exe/ssl/cacert.pem`.
  `errno=13` is `EACCES`; the reason for the inaccessible expected source
  path is unproven.  Certificate verification remains enabled.
- DNS now works on console: `dns: clientsettingscdn.roblox.com
  stage=sce-resolver address=143.204.4.82` (line 2994), then the resolver
  thread exited.
- Both the startup flag fetch and `nativeInitClientSettings` failed with
  `HttpError: InvalidUrl`.
  - Flag worker `tid=36523272512` logged `settingsUrl:
    https://clientsettingscdn.roblox.com/v2/settings/application/GoogleAndroidApp`
    at 18.002438 and `fetch flag exception: HttpError: InvalidUrl` at
    18.195229.
  - Curl/network worker `tid=36523273664` logged
    `pthread side table full (256 slots)` (line 2945), then keepalive
    `setsockopt level=6 opt=4/5/6` failures (`ENOPROTOOPT`, lines
    2998/3000/3002), so the request reached connection setup before
    `InvalidUrl`; the raw curl completion code was not logged.
  - Main thread `tid=36523263296` logged `getFlags: success = false`,
    `NativeHelper.gameActivity_onFlagsFailed: flag fetch reported
    failure`, a second `settingsUrl` at 18.207237 and `InvalidUrl` at
    18.208635 (no DNS line, consistent with a DNS cache hit), then
    `P4 nativeInitClientSettings -> 1`; at 18.225210 startup logged
    `RBXCRASH: FatalRuntimeError (Can't initialize the TaskScheduler
    before flags have been loaded)`.
- Static analysis of `libroblox.so` proved the normal curl completion path
  maps raw curl result 1/3 to engine enum 1 (`InvalidUrl`), while raw 77
  (CA bundle problem) maps to 12, not `InvalidUrl`.  Alternate direct
  paths remain: URL validation failure at `0x2090ae0` and HTTP
  method/header/newline validation failure at `0x2091370`.  The root cause
  of `InvalidUrl` is therefore **unproven** until run 18 exposes the
  per-call network sequence and errors; do not alter HTTP behavior yet.

Task 1 (`e7669f0`) - identify exhausted pthread side-table pool:
- `pool_get` now receives the pool name and logs
  `pthread side table full pool=%s used=%zu capacity=%zu` for
  `mutex`/`cond`/`rwlock`/`sem`.  Run 17's `pthread side table full
  (256 slots)` did not say which pool; run 18 will.  Host tests cover the
  diagnostic and pool behavior.

Task 2 (`f61bf12`) - per-call bounded network logging with errno preserved:
- `src/shims/net_shims.cpp` logs bounded, sanitized `net:`/`dns:` lines
  for socket/connect/bind/listen/accept/accept4/shutdown, sockname/peername,
  sockopt, sendto/recvfrom, sendmsg/recvmsg, sendmmsg/recvmmsg,
  getaddrinfo/getnameinfo/gethostbyname, and `__sendto_chk`, recording
  safe lengths/flags/addresses/sanitized hostnames/services/results and
  guest errno across success and failure.
- Payloads, cookies, tokens, raw headers, and control characters are not
  logged; hostnames are bounded to 96 chars and services to 32 chars; the
  shim logger is bounded to 512 bytes per line.
- Added failing-first host tests in `tests/shims_host_test.cpp` covering
  every wrapper, errno preservation, payload non-leakage, and bounds.

Java/fake-JNI behavior after `bootstrapTheApp`:
- Real Java `MainGameActivity.bootstrapTheApp()` submits async unpack task
  `Loj/k0` and returns.  Fake JNI logs `MainGameActivity.bootstrapTheApp:
  async asset unpack requested (executor not run; InitParams not
  fabricated)` and returns; it does not run asset unpack, fabricate
  settings/flags/InitParams, or synchronously call
  `nativeAppBridgeSetInitParams`.
- Run 17 showed the later `InitParams` getters remained unimplemented and
  returned defaults, but did not block immediate progression to step 8 and
  `nativeInitClientSettings`; `InvalidUrl` was the observed blocker there.
  Graphics work remains deferred.

Local host tests for run 18:
- `make -C tests run` PASS on Termux aarch64: `shims` `RESULT: PASS`
  (`coverage: 505/505`, `previously resolved: 24/24 still provided`),
  `fake_jni_host_test: PASS (unimplemented=0)`, `loader_host_test: PASS`,
  `asset_layout_host_test: PASS`, `log_host_test: PASS`.

CI/artifact for run 18:
- CI run `52712806485` on `f61bf125c814a228e0ad132cd54f0e0bd305e1a8`
  is green (`build`, `s1v-vulkan`, `s3-tls`); the build log confirms all
  host tests PASS on x86_64, including the coverage and `unimplemented=0`
  output above.
- Artifact `Axiom` id `18224408264`, 24,941,981 bytes, downloaded under
  `/data/data/com.termux/files/usr/tmp/opencode/run18-ci-f61bf12`:
  - `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes,
    sha256
    `e82c88202844eb762dd37da6a04d7c17c8fa9c372418ab811102bdf7c19f0503`
    (run-18 console package).
  - `build/eboot.bin`, 987,920 bytes, sha256
    `fa700baae3bc88ed6800029db1f06e3cc7e94d26d9e3a32a49098bc872099677`.
  - `spikes/P4/build/obj/spike_p4.elf`, 1,342,168 bytes, sha256
    `91018454730363c916ab52e146e5fdec44ade830eb108fabc775a929808da383`
    (use this exact ELF for symbolizing run 18).
  - Other packages:
    `IV0000-AXIM00001_00-AXIOMPS400000000.pkg` sha256
    `56672cba15151829dcbc849cb0406d3520277bf060a3555eb73bd37b656ff081`;
    `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
    `f11ad00c11fe07b14b770d24ccc0be0c1766f85d4665b73a16a6c9c86e3cbab5`;
    `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
    `a4d11f3fb9713d6ecfcfd55fd1deafb2255f9d7bd658b2b4fc66b307d0facbd5`.
- Console verification is pending run 18.  Do not reuse the run-17 pkg
  (`ccfcd9f138c3da74980c24ec94837d18d58e15be8d07693ebbaf0bc1b5313f5f`).

### Run 19 (console, 2026-12-30) - F_SETFL aborted connect; CA directory was 0700 root-owned; flag failure guard

Run 19 facts (`~/P4.log` 668 lines sha256 `d0f67cfb...6215`; `~/P4.heartbeat`
8 lines sha256 `70c201d2...78e5`; guest ELF sha256 `60678784...343d`):

- Line 6: CA source still failed `stat_rc=-1 errno=13`, uid/euid/gid/egid=1,
  and `/data/axiom/assets/ssl mode=0x000041c0 uid=0 gid=0` (0700 root-owned).
- Line 469: `pthread side table full pool=rwlock used=256 capacity=256`.
- Lines 619-639: DNS resolved two addresses, each attempt created socket fd 31,
  set `TCP_NODELAY`/`SO_KEEPALIVE` successfully, got `ENOPROTOOPT` (92) for
  keepalive options 4/5/6 even after mapping to 256/512/1024, then logged
  `fcntl fd=31 cmd=3 arg=0x0 result=2` and `fcntl fd=31 cmd=4 arg=0x802
  result=-1 errno=13`.  No `net: connect` occurred.
- Lines 642-668: `HttpError: InvalidUrl`, `nativeInitClientSettings -> 1`,
  `gameActivity_onFlagsFailed`, then the harness still called
  `nativeSetAppPreviousExitReasons`/`nativePostClientSettingsLoadedInitialization3`,
  ending in `RBXCRASH: FatalRuntimeError (Can't initialize the TaskScheduler
  before flags have been loaded)`.

Fixes for run 20:

- `4589166`: `fcntl_setfl_arg_to_host` strips access mode and non-settable
  open flags before translating `F_SETFL`; host tests cover exact `0x802`.
- `00d9bd0`: `install_ca_bundle` creates dirs `0755` and bundle `0644`
  regardless of umask; CA diagnostic prefixes a `chmod 755/644` fix hint;
  `tools/stage_assets.sh` stages assets with uid=1-readable modes; README
  documents it.  Console source path owned by uid 0 still needs a one-time
  permission fix (or staged re-upload) because uid 1 cannot chmod it.
- `3f65566`: fake JNI records `flags_failed()`; after
  `nativeInitClientSettings` the harness logs a FAIL result and shuts down
  cleanly before post-settings/TaskScheduler if flags failed.  rwlock side
  table enlarged 256 -> 1024 slots.

Host tests pass (`make -C tests run`), Orbis target compiles/links locally,
and CI run `52922892161` on `3f65566` is green.
