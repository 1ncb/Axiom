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

## 4. `ls_rbx_dyninit*`

P1 established that `__start/__stop_ls_rbx_dyninit1/4` are weak and bind to 0:
those sections do not exist in this build. Roblox's real initialization is
driven from its runtime (the Java-driven calls above), not from `.init_array`
(2,378 zero entries). P4 logs the constructors and each native call; if the
engine ever reads or registers a dyninit section, the trap/registry logs will
show it. This remains an open question until the console run.

## 5. Files on the console

- Libraries: `/data/axiom/lib/` (the user's extracted APK x86_64 libraries).
- Assets: `/data/axiom/assets/`.
- Writable: `/data/axiom/files/`, `/data/axiom/cache/`.
- Logs: `/data/axiom/logs/P4.log` (normal lines + signal lines),
  `/data/axiom/logs/last_step.txt` (last completed step).
- Optional: `/data/axiom/jni_strict` (trap on the first unknown JNI answer),
  `/data/axiom/log_target.txt` (UDP log target), `/data/axiom/trace_relocs`.
