# PRIOR-ART - prior-art projects referenced by Axiom

Status: ProsperoBlox/roblox-ps5 researched 2026-12-23 for Phase 4; ps4-kit,
OrbisWeb and orbis-compat added 2026-12-28 for the Phase 4 run-15 DNS/socket/
TLS audit. Non-blocking socket behavior re-read at the same pins on
2026-12-31 after P4 run 21 (`F_SETFL` still returned `EACCES` on the console).
Read from the repositories at the pinned commits below, never from a README
summary alone. This file records what is reusable, under which license, and
which PS5 assumptions must NOT come along.

## 1. Pins and licenses

| Project | Pin | License | What it is |
| --- | --- | --- | --- |
| [donoigabriel6-a11y/ProsperoBlox](https://github.com/donoigabriel6-a11y/ProsperoBlox) | `e2df17555ce996f042933b2fffb4609471349662` (main, 2026-12-22) | **GPL-3.0** (top-level `LICENSE`) | The Roblox PS5 title `PPSA90001` built on **Hydroid**, an Android-on-PS5 engine. Runs Roblox's own x86-64 library natively on the PS5 CPU (ARM64 via dynarmic is the fallback). |
| [OdobGames/roblox-ps5](https://github.com/OdobGames/roblox-ps5) | `6364e8017d1b86c5d891a941d928cdf398c22dca` (main, 2026-12-16) | **GPL-3.0** | ProsperoBlox's upstream fork (Hydroid + Roblox work: native x86-64 path, cache repair, updater, haptics, per-thread signal stacks, keyboard/mouse). |
| FalsoJNI (bundled in ProsperoBlox `third_party/FalsoJNI`) | same ProsperoBlox pin | **MIT**, "Copyright 2022 Volodymyr Atamanenko" | A fake JNI implementation: `JNINativeInterface` table, method answers by name, `RegisterNatives` support, `jni.h`. |
| [iHaiDeeZ/ps4-kit](https://github.com/iHaiDeeZ/ps4-kit) | `a59130492a134443ba7ce747e56968127fe11142` | **MIT**, "Copyright (c) 2026 ShiroKlein" (Mesa patches under Mesa's MIT; dlmalloc keeps Doug Lea's notice) | Integrated PS4 toolchain/runtime kit. Relevant files read at the pin: `runtime/ps4_net.cpp` (libSceNet resolver setup/cache/error handling) and `toolchain/libc-overlay/` (`sys/socket.h`, `poll.h`, `netinet/in.h`). |
| [iHaiDeeZ/OrbisWeb](https://github.com/iHaiDeeZ/OrbisWeb) | `fe99bc0cc7aa9cd86466762413559357101c5888` | **GPL-2.0** (top-level `LICENSE`) | Android/WebKit-style app runtime on Orbis. Inspected for app-local CA bundle/`SSL_CERT_FILE` handling (`app/package.sh`, `app/src/...`, `app/data/ca-certificates.crt`). |
| [orbis-ports/orbis-compat](https://github.com/orbis-ports/orbis-compat) | `6922a7b6f4291a28edd239f1a4db50ed7aa00359` | **MIT**, with named exceptions: `include/sys/ioccom.h` BSD-3-Clause and `cmake/orbis-tls.ld` **GPL-3.0-only** (see `LICENSING.md`, `NOTICE.md`) | Platform overlay over OpenOrbis v0.5.4. Read for FreeBSD-shaped ioctl/stat constants and platform behavior (`include/sys/ioctl.h`, `include/orbis_stat.h`, `src/orbis_stat.cpp`). |

Axiom is GPL-3.0. GPL-3.0 code from ProsperoBlox/roblox-ps5 and MIT code from
ps4-kit/orbis-compat (whose GPL-3.0-only linker-script exception is also
compatible) are license-compatible if ever copied; MIT FalsoJNI is compatible
with everything. OrbisWeb is **GPL-2.0** and was used strictly as a read-only
design reference (no code copied, to avoid GPL-2.0/GPL-3.0 mixing). Every
borrow must keep its copyright notice and be recorded in `THIRD_PARTY.md`. No
third-party source code was copied in the Phase 4 network/TLS work
(`2a6c853`, `eb012bb`, `a3d1a48`): the resolver sequence, constant tables and
CA-install behavior are reimplemented in Axiom's own code from
interface/behavior evidence.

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

## 8. Network/TLS prior art (Phase 4 run-15 audit, 2026-12-28)

These repositories were inspected at the pins in section 1 before changing
DNS/socket/TLS shims. Only interface/behavior evidence was used; no source
code, headers or assets were copied, so `THIRD_PARTY.md` records them as
references, not borrowed components.

| Project | What Axiom used from it | Axiom implementation |
| --- | --- | --- |
| ps4-kit (`runtime/ps4_net.cpp`) | The observed Orbis resolver sequence: load internal Net sysmodule (`0x8000001C`), `sceNetInit`, one `64 * 1024` net pool, create resolver, `sceNetResolverStartNtoa(5 s, 2 retries, 0)`, destroy; 32-entry cache with 60 s success / 5 s failure; `localhost` loopback special case. | Axiom's own `src/shims/net_shims.cpp` `orbis_resolve_ipv4` and DNS cache; Axiom adds Bionic `getaddrinfo`/`gethostbyname` result synthesis and `dns:` logs. |
| ps4-kit (`toolchain/libc-overlay/sys/socket.h`, `poll.h`, `netinet/in.h`) | PS4/FreeBSD kernel ABI constants: `MSG_*` values (including `MSG_NOSIGNAL=0x20000`), FreeBSD-shaped `poll` bits, `SO_NOSIGPIPE=0x800`, and `IPV6_V6ONLY=27`; OpenOrbis headers instead expose Linux-shaped values. | Axiom's `src/shims/bionic_abi.cpp` explicit translation tables; unverified options fail logged instead of passing raw numbers. |
| OpenOrbis v0.5.4 `include/netinet/tcp.h` + FreeBSD `stable/9` `sys/netinet/tcp.h` (kernel ABI reference; pinned orbis-compat tree has no `netinet/tcp.h`) | OpenOrbis's `netinet/tcp.h` carries Linux-shaped `TCP_KEEPIDLE=4`, `TCP_KEEPINTVL=5`, `TCP_KEEPCNT=6`; the FreeBSD 9.3 headers matching the PS4 kernel define `256/512/1024`. | Axiom maps guest/Linux 4/5/6 to kernel 256/512/1024 in `ps4_socket_optname_to_kernel` and translates back to host values in `socket_optname_to_host`; host test verifies the mapping and real `setsockopt` success on a TCP socket; unknown TCP options still fail logged `ENOPROTOOPT`. Run 19 console log lines 627-629/635-637 showed the PS4 kernel still returns `ENOPROTOOPT` (`errno=92`) for the mapped options, so Axiom preserves that real logged failure rather than faking success. |
| orbis-compat (`include/sys/ioctl.h`, `orbis_stat.*`) | FreeBSD-shaped ioctl request encoding evidence: `FIONBIO = _IOW('f', 126, int) = 0x8004667e`, `FIONREAD = 0x4004667f`; ps4-kit's `toolchain/libc-overlay/sys/ioctl.h` confirms the same two values. Plus the raw-stat layout reference already recorded in `docs/STUB-AUDIT.md`. | Axiom's `axiom_ioctl` and shared non-blocking helper use the FreeBSD-shaped `0x8004667e` `FIONBIO` under `AXIOM_ORBIS` (host tests use the host constant), never OpenOrbis/Linux `LINUX_FIONBIO=0x5421`; `FIONREAD` uses the FreeBSD-shaped request only where supported; other requests fail logged. |
| ProsperoBlox (`src/net_shim.c`, `src/linux_abi.c`) | Run-21 behavioral evidence read at the pin: `src/linux_abi.c:4680-4745` and `src/net_shim.c:270-470,1000-1350,1390-1455,1680-1765`. On the console `fcntl(F_SETFL)` on sockets returns `EACCES`; a per-fd shadow non-blocking table backs `F_GETFL`/`F_SETFL`; `FIONBIO` is tried as a fallback but can be refused too; send/recv/sendto/recvfrom/sendmsg/recvmsg and read/write on a shadow socket inject `MSG_DONTWAIT`; non-blocking STREAM `connect` is offloaded to a background thread that polls `POLLOUT` and stores `SO_ERROR`, returning `EINPROGRESS` while pending, `EALREADY` on a repeat, and `EISCONN`/error after completion. Also design reference for Linux->FreeBSD poll bit translation and `SO_NOSIGPIPE` use. | Reimplemented independently in Axiom's own `src/shims/net_shims.cpp` / `libc_shims.cpp` from this behavioral evidence, not copied (ProsperoBlox is GPL-3.0; no file was copied). Axiom adds bounded `method=fcntl|fionbio|shadow` logging, `MSG_DONTWAIT` injection into the existing Orbis `0x80` flag mapping, background connect state/deduplication per fd, `poll` recording of the background result, and `getsockopt(SO_ERROR)` delivery in guest errno numbering. `SO_NBIO` does not exist in any pinned prior art and was not added. |
| OrbisWeb (`app/package.sh`, `app/src/ui/main.cpp`, `app/src/child/child_main.cpp`, `app/data/ca-certificates.crt`) | Design reference only: shipping the CA bundle as an app file and pointing TLS (`SSL_CERT_FILE`) at that file, never disabling verification. | Axiom replicates the APK's own Java CA-copy behavior: `install_ca_bundle()` copies `/data/axiom/assets/ssl/cacert.pem` to `/data/axiom/files/exe/ssl/cacert.pem` so the engine's `CURLOPT_CAINFO` path exists. Destination dirs are created/chmodded `0755` and the bundle `0644` (`00d9bd0`); `tools/stage_assets.sh` stages source assets with the same readability modes for uid=1. No OrbisWeb file was copied. |

Related PS4-kit warning retained from `THIRD_PARTY.md`: ps4-kit's runtime also
contains DNS/SMB/NFS client code we did not import or evaluate for reuse; only
the specific resolver and libc-overlay header facts above were read.
