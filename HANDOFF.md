# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING FOR CONSOLE RUN 16 (CI artifact ready; run 15 verified the per-thread JNIEnv fix and stopped on DNS)**

## Summary
P4 run 15 (supplied `~/P4.log` 233,696 bytes / 3,042 lines, sha256
`b08c9cbcd9a5936a54a8db6c3038fe487024fbfdec4cc0b9c3826f760972561a`;
`~/P4.heartbeat` 1,876 bytes / 17 lines, sha256
`1617c640ef28a1e60210697a3de076f5e7e8041027efa03fab01ac663ace61d0`,
both mtime 2026-12-27 18:14; no `last_step.txt` was present) verified the
run-14 per-thread `JNIEnv` fix, passed lifecycle/surface setup and
`nativeInitClientSettings`, then failed network initialization on the old
deferred DNS shim.  The repo-root `P4.log` / `P4.heartbeat` remain stale and
were not used.  The previous handoff was archived as
`docs/handoff/30-phase4-run14-status.md`.

Run-15 facts verified from `~/P4.log` (exact guest binary sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`):
- All 2378/2378 constructors ran; `P4 JNI_OnLoad -> 0x10006` (line 2692),
  `P4 initializeNativeCode -> 0x200f55800` (line 2874), lifecycle callbacks
  through step 7, and the engine reached NativeEngine initialization.
- The per-thread `JNIEnv` fix worked: main `tid=36523263296` logged
  `env=0x2003a14a0`, `tid=36523266752` logged `env=0x201e05340`, and
  `tid=36523267904` logged `env=0x201e05280`.  No recursive
  `libroblox.so+0x2050268` frames or `SIGNAL` block appeared.
- Surface/lifecycle path ran without blocking: `STEP: step 7: lifecycle +
  surface`, `onSurfaceCreatedNative(8606013440)` logged
  `ANativeWindow_fromSurface: graphics layer not up yet` once, then
  `APP_CMD_INIT_WINDOW ... hasWindow = true, hasFocus = false`,
  `onSurfaceChangedNative(8606013440, 1920x1080)`,
  `APP_CMD_WINDOW_RESIZED`, and `APP_CMD_GAINED_FOCUS`.
- The run-12/13/14 locale/theme calls were reached but did not stop startup:
  `NativeLocaleJavaInterface.getLocale()` (line 2981),
  `getRobloxLocale()` (line 3008), `getGameLocale()` (line 3011) and
  `NativeUserJavaInterface.getTheme()` (line 3014) each logged
  `UNIMPLEMENTED Java method` once, then the engine logged
  `[FLog::NativeEngine] setEngineSettings:` and continued to
  `nativeInitClientSettings`.
- The real blocker was DNS: line 2955 logged
  `getaddrinfo(clientsettingscdn.roblox.com): DNS resolution deferred to
  Phase 5`; the flags worker logged `fetch flag exception: HttpError:
  DnsResolve`; `P4 nativeInitClientSettings -> 1`; then
  `nativePostClientSettingsLoadedInitialization3` ran and the process ended
  with `RBXCRASH: FatalRuntimeError (Can't initialize the TaskScheduler before
  flags have been loaded)` (line 3042).  Run 15 never reached TLS/CA loading.

## Work completed for run 16 (source current as of `a3d1a48`)
- **Task 1 - DNS (commit `2a6c853`)**:
  - Added a real Orbis IPv4 resolver in `src/shims/net_shims.cpp` using the
    libSceNet sequence after network init:
    `sceSysmoduleLoadModuleInternal(0x8000001C)`, `sceNetInit()`,
    `sceNetPoolCreate("AxiomDns", 64*1024, 0)` once under a mutex,
    `sceNetResolverCreate`, `sceNetResolverStartNtoa(..., 5 s, 2 retries, 0)`,
    `sceNetResolverDestroy`.
  - Implemented Bionic-compatible `getaddrinfo`, `gethostbyname`, and
    `freeaddrinfo` results/errors; 32-entry cache (successes 60 s, failures
    5 s; lowercased names, trailing dots stripped); `localhost` is local;
    logs carry hostname, stage, error/native code, and address on success.
  - Link flags updated in `Makefile`, `spikes/P1/Makefile`,
    `spikes/P4/Makefile` with `-lSceNet -lSceSysmodule`; host tests inject a
    resolver backend (`tests/shims_host_test.cpp`).
- **Task 2 - socket ABI audit/translation (commit `eb012bb`)**:
  - Explicit translation of guest Linux MSG flags to PS4/FreeBSD kernel
    values (`MSG_NOSIGNAL` -> `0x20000`, etc.), poll bits, socket levels/
    options, `SO_ERROR` errno, and `F_GETFL`/`F_SETFL`/`F_DUPFD_CLOEXEC`.
  - Guest/Bionic to kernel control-message conversion for `recvmsg`/`sendmsg`
    with explicit rejection (`stage=cmsg error=unsupported`) for unsupported
    cmsg types instead of corrupting/passing raw values; `MSG_CMSG_CLOEXEC`
    handled in software.
  - `accept4` emulated via host accept + `fcntl`; `sendmmsg`/`recvmmsg`
    loops over guest shims; `FIONBIO`/`FIONREAD` ioctl translation; `writev`,
    `poll`/`select`/epoll guest errno and poll-bit translation; unverified
    TCP/IP/IPv6 options fail safely with logging.
  - Host tests added; Orbis cross-compile of touched objects passed; CI run
    `52252866079` green on `eb012bb`.
- **CA bundle path fix (commit `a3d1a48`)**:
  - Static audit of the guest APK/native engine showed the Java/Kotlin layer
    (`classes.dex` `Lfi/f` -> `Lzj/d.c`) copies APK
    `assets/ssl/cacert.pem` to `<filesDir>/exe/ssl/cacert.pem`
    (REPLACE_EXISTING); native code builds
    `<filesDir>/exe/ssl/cacert.pem`, falls back to
    `<filesDir>/exe/cacert.pem` if missing, and sets `CURLOPT_CAINFO`.
    `libroblox.so` also embeds the identical bundle at file offset 6876388,
    but the runtime path requires the copied file.  Axiom does not run
    ART/Kotlin, so the file was previously never created.
  - `src/asset_layout.h` adds `install_ca_bundle()`, and
    `spikes/P4/spike_p4.cpp` now copies
    `/data/axiom/assets/ssl/cacert.pem` to
    `/data/axiom/files/exe/ssl/cacert.pem` at startup (creating
    `files/exe/ssl`, writing `.tmp` then rename; no certificate checking
    disabled).  It logs either
    `P4 TLS CA bundle: installed <src> -> <dst>` or
    `P4 TLS CA bundle: NOT installed (<reason>); source=<src> dest=<dst>`.
  - Host tests cover install, replacement, missing-source failure, cleanup;
    CI run `52254602665` green on `a3d1a48`.
  - Expected source bundle: `/data/axiom/assets/ssl/cacert.pem`, 248,842
    bytes, sha256
    `869545a59e7cf5f7f8edb9e1dfd28ff4472d2e237948ef65507c7659be69fcc2`
    (the APK's `assets/ssl/cacert.pem`).

## Task 3 decision and next-stage `ANativeWindow` requirements (not implemented)
- **Locale/theme**: run 15 proves `getRobloxLocale`, `getGameLocale` and
  `getTheme` were called during startup and returned the unimplemented
  null/default values; the engine continued through `setEngineSettings` and
  `nativeInitClientSettings` with no error attributed to them.  There is no
  evidence they matter to the current blocker, so they remain deliberately
  **deferred/unimplemented** rather than faked.  Revisit only if a later run
  logs an error or failure tied to locale/theme.  (Do not invent client
  settings.)
- **`ANativeWindow` (graphics phase, do not build yet)**: run 15's surface
  callback returned the current fake 1280x720 window and the engine passed
  into `APP_CMD_INIT_WINDOW` and later steps, so this is not today's blocker.
  Requirements for the next surface/graphics step:
  - `libroblox.so` dynamic imports:
    `ANativeWindow_fromSurface`, `ANativeWindow_acquire`,
    `ANativeWindow_release`, `ANativeWindow_getWidth`,
    `ANativeWindow_getHeight`, `AHardwareBuffer_acquire`,
    `AHardwareBuffer_release`, `eglCreateWindowSurface`,
    `eglCreatePbufferSurface`.  Strings also reference
    `ANativeWindow_setFrameRateWithChangeStrategy` (2 occurrences) and
    `AHardwareBuffer_describe` (1), suggesting optional/dlsym use; the shim
    registry currently lacks those two.
  - `src/shims/android_shims.cpp` currently provides a single static
    `{width=1280,height=720}` fake window, no-op acquire/release, and logs
    `ANativeWindow_fromSurface: graphics layer not up yet` once.  The fake
    JNI layer has `android/view/Surface`, `SurfaceHolder`,
    `android/graphics/SurfaceTexture` class entries but no real surface
    object/handle yet.
  - Next graphics work needs a real per-`Surface` native-window handle tied to
    `onSurfaceCreatedNative` / `onSurfaceChangedNative` /
    `onSurfaceDestroyedNative`, dimensions taken from the lifecycle
    (`onSurfaceChangedNative(..., 1920x1080)`), reference-counted
    acquire/release semantics safe across threads, a
    `ANativeWindow_setFrameRateWithChangeStrategy` shim (or logged no-op),
    and `AHardwareBuffer_acquire/describe/release` support for the RADV/
    VideoOut presentation path.  Do not implement ahead of the graphics
    phase; keep the fake window until then.

## Repo state
- GitHub repo: `1ncb/Axiom`, branch `main`.
- Commits since the run-14 docs commit (`2f0d19d`): `2a6c853` (DNS/resolver),
  `eb012bb` (socket/cmsg/poll/ioctl ABI), `a3d1a48` (CA bundle install).
  This handoff/archive/docs update is a separate docs commit on top.
- Local Termux aarch64 `make -C tests clean && make -C tests run`: all five
  host binaries PASS (`shims_host_test`, `fake_jni_host_test:
  PASS (unimplemented=0)`, `loader_host_test`, `asset_layout_host_test`,
  `signal_guard_host_test`).
- Local Orbis cross-compile of touched objects passed; full P4 link/packaging
  cannot run in Termux (`PkgTool.Core` cannot execute there), so CI is the
  packaging source.
- CI: **GREEN** on `a3d1a48` - run `52254602665`; jobs `build`,
  `s1v-vulkan`, `s3-tls` all succeeded.  The `build` log confirms all host
  tests PASS on x86_64 (`RESULT: PASS`, `coverage: 505/505`,
  `fake_jni_host_test: PASS (unimplemented=0)`, `loader_host_test: PASS`,
  `asset_layout_host_test: PASS`).
- Final artifact `Axiom` id `18033915653`, 24,927,621 bytes, downloaded
  under `/data/data/com.termux/files/usr/tmp/opencode/run17` (from run
  `52254602665`):
  - `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes,
    sha256 `eba62c9c8ff20791d5c33c529cf569bd67948fd24ab22df17e2eabccb8f406bd`
    — the run-16 P4 console package.
  - `build/eboot.bin`, 970,896 bytes, sha256
    `f4a16c49fa181ed542e006461744b6e520cd111d03051741c92a7a97dad4242a`.
  - `spikes/P4/build/obj/spike_p4.elf`, 1,324,088 bytes, sha256
    `ed4a10b73f6fcf6f4f818ae865a5703dbf751a9bc3023eaf8724f3b3e2f0ade2`
    — use this exact CI ELF for symbolizing run 16.
  - Other packages: `IV0000-AXIM00001_00-AXIOMPS400000000.pkg` sha256
    `9953309037e0d858006f557b53f1abf7a131c1da42239f1b1f4ed7c09d84332e`;
    `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
    `683690d760c71a71b577551d5ecdaed288129f96a410dfcfb68366ef05d0274f`;
    `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
    `ec9828edbb07e47f0bc1d2139740ad15e282ea911d1b9fe56603e441a7aa4afb`.
  - Superseded intermediate Task 2 artifact: run `52252866079`, artifact id
    `18032172373`, P4 pkg sha256
    `fdd126e1d866a1cc9e1a5643106e603a653922afcea9a25d5792d1ba71dfef69`
    (before `a3d1a48`).  Do not reuse it or the run-15 pkg
    (`5aeda5de30777cf91e15c98ec3f33c5f5115f7b98ae55b7d5adcf3820499dd18`).

## Files created or changed
- 2026-12-27 - `src/shims/net_shims.cpp`, `src/shims/internal.h`,
  `Makefile`, `spikes/P1/Makefile`, `spikes/P4/Makefile`,
  `tests/shims_host_test.cpp` - Task 1 libSceNet DNS resolver and
  `getaddrinfo`/`gethostbyname`.
- 2026-12-28 - `src/shims/bionic_abi.cpp`, `src/shims/net_shims.cpp`,
  `src/shims/libc_shims.cpp`, `src/shims/linux_shims.cpp`,
  `src/shims/internal.h`, `tests/shims_host_test.cpp` - Task 2 socket/cmsg/
  poll/ioctl ABI translation and tests.
- 2026-12-28 - `src/asset_layout.h`, `spikes/P4/spike_p4.cpp`,
  `tests/asset_layout_host_test.cpp` - CA bundle install from assets into
  `<filesDir>/exe/ssl/cacert.pem` plus tests.
- 2026-12-28 - `docs/handoff/30-phase4-run14-status.md` - archived previous
  (run-14) handoff.
- 2026-12-28 - `docs/PHASE4-JNI.md`, `docs/STUB-AUDIT.md`,
  `docs/PRIOR-ART.md`, `THIRD_PARTY.md`, `README.md` - run-15 findings,
  Task 1/2/CA details, Task 3 decision, `ANativeWindow` requirements,
  pinned prior-art/license ledger updates.
- 2026-12-28 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Run-14 per-thread `JNIEnv` fix eliminates shared-env recursion | **VERIFIED in run 15** | `~/P4.log` lines 2597-3013 show distinct `env=` pointers per thread; no `SIGNAL`/repeated `0x2050268`; reached `nativeInitClientSettings`. |
| Run-15 lifecycle/surface path reaches NativeEngine init | **VERIFIED in run 15** | `~/P4.log` lines 2874-3042; `ANativeWindow_fromSurface` log once; `APP_CMD_INIT_WINDOW` hasWindow=true; `onSurfaceChangedNative(..., 1920x1080)`; step 7/8 continued. |
| Run-15 DNS failure is the next blocker (`HttpError: DnsResolve`) | **VERIFIED in run 15** | `~/P4.log` lines 2955, 3025, 3042 (`getaddrinfo(...): DNS resolution deferred to Phase 5`, `DnsResolve`, `RBXCRASH ... TaskScheduler before flags loaded`). |
| `getRobloxLocale`/`getGameLocale`/`getTheme` unimplemented calls did not stop startup in run 15 | **VERIFIED in run 15; sufficiency UNVERIFIED for later stages** | `~/P4.log` lines 2981-3015 followed by `setEngineSettings` and `nativeInitClientSettings`; no locale/theme error logged. Deferred by decision, not faked. |
| DNS resolver (`2a6c853`) produces real answers/errors on console via libSceNet | **UNVERIFIED on console** | Host tests inject backend; Orbis cross-compile passed; CI run `52254602665` green. Needs run 16 `dns:` log lines. |
| Socket/cmsg/poll/ioctl ABI translation (`eb012bb`) on console | **UNVERIFIED on console** | Run 15 stopped at DNS before sockets/TLS. Host tests + Orbis cross-compile green; needs run 16 socket/TLS logs. |
| CA bundle install (`a3d1a48`) places file expected by CURLOPT_CAINFO | **UNVERIFIED on console** | Host tests + CI green; run 15 never reached TLS. Needs run 16 `P4 TLS CA bundle:` log and TLS outcome. Requires `/data/axiom/assets/ssl/cacert.pem` to exist on console. |
| `ANativeWindow` fake window was not a blocker through run 15 | **VERIFIED in run 15** | `~/P4.log` `ANativeWindow_fromSurface: graphics layer not up yet` at line 2908, then hasWindow=true and progress to DNS failure. Real window/graphics requirements documented above for next phase. |
| AVX2 dispatch safe | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; gate remains open. |
| `PlatformParams.assetFolderPath` value | **OPEN** | Still `<assets>` root; run 15 progressed past it, no new evidence. |
| Host-side fake_jni `stat` layout | **OPEN RISK** | `src/android/fake_jni.cpp` calls OpenOrbis libc `stat` directly; unchanged (see `docs/STUB-AUDIT.md`). |

## What the user must do next
1. Ensure the CA source file exists on the console at
   `/data/axiom/assets/ssl/cacert.pem` (248,842 bytes, sha256
   `869545a59e7cf5f7f8edb9e1dfd28ff4472d2e237948ef65507c7659be69fcc2`).
   It is the APK's `assets/ssl/cacert.pem`.  If it is missing, upload that one
   file into `/data/axiom/assets/ssl/` (creating the `ssl` folder); do not
   modify `content/` or `android/`.  Without it, the new startup log will say
   `P4 TLS CA bundle: NOT installed` and certificate verification will not
   work.
2. Download the `Axiom` artifact from green CI run `52254602665` (artifact id
   `18033915653`) and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes; sha256
   `eba62c9c8ff20791d5c33c529cf569bd67948fd24ab22df17e2eabccb8f406bd`)
   from `/data/pkg` as before.  Do not reuse the run-15 pkg
   (`5aeda5de...`).
3. Install and run P4 (run 16); wait ~30 s if it looks stuck, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`, and
   `/data/axiom/logs/last_step.txt` (include any retry files, naming which
   run produced which file).  Also report whether the console closed
   normally, froze, or showed a CE error, and confirm the pkg hash if
   convenient.  The list of files to send back is just those logs plus the
   run outcome; the pkg/eboot/elf are build artifacts, not files to send back.
4. In the new log, check:
   - The first lines after asset checks should include
     `P4 TLS CA bundle: installed /data/axiom/assets/ssl/cacert.pem ->
     /data/axiom/files/exe/ssl/cacert.pem`.  If it says `NOT installed`,
     send the whole line (it includes the reason and paths).
   - DNS should log `dns: clientsettingscdn.roblox.com stage=sce-resolver
     address=...` on success, or `dns: ... stage=... error=...` with a native
     code on failure.  There should no longer be the old
     `DNS resolution deferred to Phase 5` line.
   - If a socket/TLS step fails, send any `net:` / `dns:` / `ANativeWindow` /
     `SIGNAL:` block and symbolize any crash against run-16
     `spike_p4.elf` sha256 `ed4a10b7...`.
   - Confirm whether `NativeEngine` moves past flags loading into later game
     initialization, and note any new blocker, `UNIMPLEMENTED` call, or
     crash.

## Open questions
- Does the libSceNet resolver succeed on the console, and does the engine
  proceed past `nativeInitClientSettings` to later initialization?
- Does the installed CA bundle reach `CURLOPT_CAINFO`, and do HTTPS requests
  get past DNS/TLS to Roblox endpoints?
- Which socket/cmsg/poll/ioctl ABI translation path, if any, is exercised
  first and does it need a new mapping backed by console logs?
- Do locale/theme values ever matter beyond run 15? No evidence yet; keep
  them unimplemented until a log shows a dependency.
- What real `Surface`/`ANativeWindow` and `AHardwareBuffer` behavior will the
  graphics phase need once the network/flags path proceeds?
- AVX2 dispatch remains unproven; gate open.

## Next stage plan
1. Read run-16 `P4.log`/`P4.heartbeat`/`last_step.txt`; verify CA install log,
   libSceNet DNS result, and whether flags/TLS progress.
2. If DNS fails on console, inspect `stage=...` and `native=0x...` and fix
   only that failure (e.g., module/init ordering, pool reuse, timeout, error
   mapping) with host tests; keep console claims separate from static proof.
3. If DNS succeeds, follow the first concrete socket/TLS/HTTP failure from
   the log; fix only proven ABI/behavior issues, add redacted logs (hostname/
   stage/error/CA path only; never headers, cookies, tokens, or full URLs with
   queries) and host tests.
4. Keep locale/theme and `ANativeWindow` real implementation deferred until
   evidence/phase requires them; keep the AVX2 gate open.
