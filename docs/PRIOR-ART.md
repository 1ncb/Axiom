# PRIOR-ART - ProsperoBlox / roblox-ps5

Status: researched 2026-12-23 for Phase 4. Read from the repositories at the
pinned commits below, never from a README summary alone. This file records what
is reusable, under which license, and which PS5 assumptions must NOT come along.

## 1. Pins and licenses

| Project | Pin | License | What it is |
| --- | --- | --- | --- |
| [donoigabriel6-a11y/ProsperoBlox](https://github.com/donoigabriel6-a11y/ProsperoBlox) | `e2df17555ce996f042933b2fffb4609471349662` (main, 2026-12-22) | **GPL-3.0** (top-level `LICENSE`) | The Roblox PS5 title `PPSA90001` built on **Hydroid**, an Android-on-PS5 engine. Runs Roblox's own x86-64 library natively on the PS5 CPU (ARM64 via dynarmic is the fallback). |
| [OdobGames/roblox-ps5](https://github.com/OdobGames/roblox-ps5) | `6364e8017d1b86c5d891a941d928cdf398c22dca` (main, 2026-12-16) | **GPL-3.0** | ProsperoBlox's upstream fork (Hydroid + Roblox work: native x86-64 path, cache repair, updater, haptics, per-thread signal stacks, keyboard/mouse). |
| FalsoJNI (bundled in ProsperoBlox `third_party/FalsoJNI`) | same ProsperoBlox pin | **MIT**, "Copyright 2022 Volodymyr Atamanenko" | A fake JNI implementation: `JNINativeInterface` table, method answers by name, `RegisterNatives` support, `jni.h`. |

Axiom is GPL-3.0 too, so GPL-3.0 code from either repository is
license-compatible. MIT FalsoJNI is compatible with everything. Every borrow
must keep its copyright notice and be recorded in `THIRD_PARTY.md`.

Bundled third-party trees in ProsperoBlox (not all evaluated): `FalsoJNI`,
`dlmalloc`, `dynarmic-shared`, `etcpak`, `ib-pvrtc`, `minimp3`, `sqlite`, `stb`
and `patches`. Only FalsoJNI was read for this document. The others carry their
own license files in-tree; re-check each before borrowing anything from them.

## 2. Reusable files (read at the pin)

| File | What it contains | Reuse for Axiom |
| --- | --- | --- |
| `src/gameactivity_host.c` | The **Java side of a GameActivity game** played by the host: Roblox startup order, `initializeNativeCode`, lifecycle natives, `InitParams` timing, surface/focus, idle-throttle fix, input plumbing. | **Design reference, high value.** The startup order in section 3 comes from this file. We write our own Orbis code; no PS5 calls copied. |
| `src/java_layer.c` / `.h` | A Java object layer above FalsoJNI: `StringBuilder`, `Class.forName`, `InputStream` over the APK, `List`/`Map`, `File`, `AssetManager`, `Activity`/`Context`, Roblox `DeviceParams`/`DeviceStaticParams`/`PlatformParams`, `NativeGLJavaInterface` answers. | **Design reference.** Shows which Roblox model fields matter (`osVersion` decides Vulkan vs GLES; `PlatformParams` fields; `InitParams` answers). Our `src/android/fake_jni.cpp` implements the same ideas in our own object model. |
| `src/jni_impl.c` / `.h` | FalsoJNI setup, `RegisterNatives` in the table, `jni_find_native(name)`, app/version/context values, screen size. | **Design reference.** Confirms Roblox registers natives at runtime and that a host looks them up by Java method name - the same API as our `axiom::jni::find_native`. |
| `third_party/FalsoJNI/*` | The fake JNI table and object model (`FalsoJNI.c`, `jni.h`, `converter.c`, logger). | **Candidate port** under MIT if our own layer proves insufficient. Not copied yet: our object model is smaller and Roblox-specific. Keep the copyright notice if any file is ever taken. |
| `src/arm_cpu.cpp` / `arm_cpu.h` | ARM translation, JNI env for the translated path, thread placement. | **Not reusable:** Axiom runs x86-64 natively; no ARM translation is planned. |
| `src/arm_modules.c`, `src/arm_imports.c`, `src/arm_jni_art.inc` | ARM64 module loading and import answers. | **Not reusable:** ARM-only. |
| `src/apk.c`, `apk_sign.c`, `apk_verify.c` | APK reading, signature check. | **Not needed now:** Axiom takes an extracted library directory and the user's own APK. Revisit if asset extraction moves on-console. |
| `src/thread_place.c` | Thread placement helpers. | **Not copied:** PS5 scheduler specifics. |
| `title/`, `tools/`, `vulkan_bridge.c`, `vk_ps5.c`, `display.c` | PS5 packaging, RADV/ANGLE, VideoOut. | **Not reused:** PS5 graphics and system code (explicitly out of scope). |

## 3. Startup call order observed in ProsperoBlox

From `gameactivity_run()` and `rbx_boot()` in `src/gameactivity_host.c`
(verbatim order, PS5/ARM plumbing removed):

1. Load the game's libraries; `JNI_OnLoad(vm, NULL)` **first** (GameActivity and
   the engine register their natives there).
2. `MainGameActivity` side, before `GameActivity.onCreate`:
   - assets unpacked; `nativeSetAssetPath(<assets>/content)`
   - `nativeEnableVersionBFlagCache(false)`
   - `NativeSettingsInterface`: `nativeSetExceptionReasonFilename`,
     `nativeSetBaseUrl`, `nativeSetRobloxChannel`,
     `nativeOverrideChannelPlatformName`, `nativeSetCacheDirectory`,
     `nativeSetFilesDirectory`, `nativeSetExternalDirectory`,
     `nativeSetBaseDataDirectories`, `nativeInitFastLog`,
     `nativeSetRobloxVersion`, `nativeSetHttpClientProxy`
   - `nativeSetDeviceInfo(DeviceParams)`
3. `GameActivity.initializeNativeCode(filesDir, obbDir, externalFilesDir, assets, savedState, configuration)`
   -> a 64-bit handle. It starts the engine's own `android_main` thread.
4. Lifecycle natives, looked up through `RegisterNatives` (not `Java_*`
   exports): `onStartNative(handle)`, `onResumeNative(handle)`,
   `onSurfaceCreatedNative(handle, surface)`,
   `onSurfaceChangedNative(handle, surface, format=1, width, height)`,
   `onWindowFocusChangedNative(handle, true)`.
5. **After** the engine's `NativeEngine` exists: `nativeAppBridgeSetInitParams(InitParams)`
   (sent too early they are dropped: "nativeEngine is not created!").
6. `NativeGLInterface` boot:
   `nativeInitClientSettings(json, ?, "GoogleAndroidApp")`,
   `nativeSetAppPreviousExitReasons(emptyList)`,
   `nativePostClientSettingsLoadedInitialization3(emptyList)`,
   `nativeGameGlobalInit()`, `nativeUpdateAdapterInit()`,
   `nativeAppBridgeV2InitWithParams(InitParams)`,
   `nativePassCurrentDisplayRefreshRate(60)`,
   `setTaskSchedulerBackgroundMode(0, "ASMA.start")`,
   `nativeAppBridgeV2StartAppWithParams(StartAppParams)`,
   `nativeAppBridgeStartLuaAppDM()`,
   `nativeAppBridgeV2UpdateSurfaceAppWithPlatformParams(surface, PlatformParams)`.

ProsperoBlox also notes that `RenderingThrottleDelayInMS` makes the Lua app draw
1 fps after idle and patches it to `0x7fffffff`; and that
`DeviceParams.osVersion` must be an Android **API level** string ("33"), not a
release name, or the engine drops Vulkan ("Android version is too old to
activate Vulkan").

**How much of this applies to 2.750.2046 is UNVERIFIED.** It is the best
available prior art, not a contract. The P4 probe logs every call before it
runs and stops at the first missing/unknown answer, and the console log decides
the next step. Cordial logs from PS4 Linux would be the reference for the call
order; the user has not supplied them, so nothing here claims Cordial's
contents.

## 4. What Axiom has taken so far

- The **order** in section 3 informed `spikes/P4/spike_p4.cpp` (GPL-compatible
  reference, no code copied).
- The **Java model field names** for `DeviceParams`, `DeviceStaticParams` and
  `PlatformParams` informed the defaults in `src/android/fake_jni.cpp`. Field
  names are interface facts, not copyrightable text; no source file was copied.
- Our fake JNI (`src/android/fake_jni.cpp` + the AOSP `jni.h`) is Axiom's own,
  not FalsoJNI. FalsoJNI remains the MIT-licensed fallback if our layer is too
  small.

Nothing from ProsperoBlox or roblox-ps5 has been copied into this repository
in this change. If that changes, the copied file keeps its header, the origin
and pin go in `THIRD_PARTY.md`, and the borrow is named in `HANDOFF.md`.

## 5. PS5 assumptions we must NOT carry

| PS5 (ProsperoBlox) | PS4 / Axiom |
| --- | --- |
| FreeBSD-based Orbis with PS5 SDK headers and PS5 kernel | FreeBSD-based Orbis 9 with **OpenOrbis v0.5.4**; 16 KiB mapping granularity |
| Zen 2 CPU **with AVX2** (so AVX2 code runs) | **Jaguar: no AVX2** (SSE4.2, AVX1, BMI1, F16C, MOVBE, POPCNT, LZCNT). AVX2 must be proven dispatched or emulated - still open |
| 16 GiB RAM, PS5 memory classes (`deviceTotalMemoryMB=16384`, `memoryClass=512`, `largeMemoryClass=1024`) | 8 GiB console, ~5 GiB usable by the app. Use our own honest numbers, not PS5's |
| RADV through PS5 Vulkan SDK / ANGLE / `vulkan_bridge.c` / VideoOut | RADV through the pinned orbis-ports stack (`docs/GRAPHICS.md`); no PS5 graphics code |
| PS5 packaging (`title/`, PPSA ids, `make_app.py`) | OpenOrbis `create-fself`/`create-gp4`/`PkgTool.Core`, TITLE_ID `[A-Z]{4}[0-9]{5}` |
| `sceKernelUsleep`, PS5 input modules, PS5 signal stacks | Orbis equivalents only; signal handling via our own `signal_guard.cpp` |
| dynarmic ARM64 path for the Roblox ARM64 library | x86-64 only; the user supplies the x86_64 APK split |

## 6. Roblox version targeted versus ours

- **ProsperoBlox** does not pin one Roblox version: it reads the user's installed
  APK/XAPK and downloads the matching x86-64 library. Its Java layer contains a
  fallback version string **2.748.1527** where the APK's real `versionName` is
  missing. Its model-field list was written against the mid-2026 client.
- **roblox-ps5** is the same family (release string `01.004.000` of the host,
  not the Roblox version) and likewise consumes the installed APK.
- **Axiom's target is fixed: Roblox Android 2.750.2046** (x86_64 split,
  `libroblox.so` sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`).
  Our JNI contract comes from `docs/phase4-jni-inventory.md`, generated from
  the user's own `classes.dex`, not from any prior-art name list.

So prior art tells us the shape of the startup, but the exact method names,
signatures and model classes are re-derived from our APK. Any name that differs
is logged by the fake JNI as `UNIMPLEMENTED <class>.<method><signature>`.

## 7. Import fixes / signal stacks (what we borrow conceptually)

- ProsperoBlox's `src/x86_imports.c` and `src/bionic_shim.c` answer the Android
  C library for the native path; Axiom already has its own `src/shims/` layer
  (Phase 2, console-verified) and does not need them.
- Per-thread **signal stacks** are credited upstream to OdobGames' roblox-ps5
  work. Axiom's Step 0 equivalent is `src/signal_guard.cpp`: an alternate signal
  stack plus SIGILL/SIGSEGV/SIGBUS/SIGFPE/SIGABRT handlers that log the faulting
  library and offset. It is Axiom's own implementation for Orbis, not a copy of
  the PS5 code.
