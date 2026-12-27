# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING FOR CONSOLE RUN 11 (CI artifact ready)**

## Summary
P4 run 10 (supplied `~/P4.log` and `~/P4.heartbeat`) verified the run-9
asset-path fix: the log shows
`P4 required asset folders: content and android present` and
`setAssetFolder /data/axiom/assets/content`, with no `/data/axiom/android`
canonical error.  Constructors `2378/2378`, `JNI_OnLoad -> 0x10006`, all
`NativeSettingsInterface` setters and `MainGameActivity` natives ran.

Run 10 then exposed three blockers:
1. `GameActivity.initializeNativeCode` logged `SDK version: 33` and
   `Unable to retrieve native ALooper`, returning `0x0`.
2. The probe ignored that 0 handle and continued into steps 7-8
   (`nativeAppBridgeSetInitParams` -> `nativeEngine is not created!`,
   `nativeInitClientSettings`, dictionary warning), then SIGSEGV.
3. The crash log had blank hex fields (`fault address=`, `offset=`,
   `rax=`, `rdi=`, `rsi=`) and `module=unknown` for `rip=0x42996c`.

Root causes (verified):
- **ALooper**: `libroblox.so` `GameActivity.initializeNativeCode`
  (`0x2c7c920` body) calls `ALooper_forThread@plt` at `0x2c7ca1b`; NULL
  logs `Unable to retrieve native ALooper` (`0x4de3c5`) and returns 0.
  Axiom's `ALooper_forThread()` returned the thread-local looper, which
  was NULL on the unprepared main thread.  ProsperoBlox
  `src/native_activity.c` returns `my_looper ? my_looper : &the_looper`
  (the first looper is shared by unprepared threads).
- **Crash `0x42996c`**: the exact CI clang-14 P4 ELF was captured by the
  added upload step (`8e7ec42`, CI run `52022808991`; source identical to
  run-10 `71dba90`), sha256
  `991da0cc0b32481335954c3f3f31bdee2dff70e6272d8d8d0d07871f57aaea21`.
  P4 load base `0x400000` is proven by `g_env_obj` ELF offset `0xed268`
  matching `env=0x4ed268` in the log, so `0x42996c` = offset `0x2996c`.
  `addr2line`/`nm` resolve it to
  `axiom::shim::(anonymous namespace)::attr_for(void*)`; instruction
  `0x2996c` is `movq (%rax), %rax`, with the blank fault address/`rax`/
  `rdi` actually zero.  `axiom_pthread_create` called `attr_for(attr)`
  unconditionally, so a valid `pthread_create(thread, NULL, ...)` crashed
  dereferencing NULL.  This is Axiom code, not libroblox.
- **Blank signal fields**: `emit()` in `src/signal_guard.cpp` only wrote
  `0x...` when the value was nonzero; zero fault address/registers/offset
  were omitted.  The P4 executable was also not registered as a signal
  module.

Fixes landed:
- `beff023` - `src/shims/android_shims.cpp`: per-thread ALooper with a
  shared fallback for unprepared threads, wake pipe drained, Android
  `ALOOPER_EVENT_*` <-> Linux `POLL*` translation, callback return-0
  removes fd, and `ALooper_pollAll` exported.
  `tests/shims_host_test.cpp` adds `test_alooper()` (failed first on
  missing `ALooper_pollAll` and behavior, now PASS).
- `eff418a` - `src/shims/pthread_shims.cpp`: `attr_for(NULL)` returns
  nullptr and `axiom_pthread_create` handles NULL attr.
  `tests/shims_host_test.cpp` adds `test_pthread_null_attr()` (first run
  segfaulted in the new test, now PASS).
- `53788ff` - `src/signal_guard.cpp`: explicit hex presence via
  `emit_fields`/`emit_hex`/`emit_hex2` so zero values print as `0x0`.
  New `tests/signal_guard_host_test.cpp` + `tests/Makefile` target forks
  children to check zero fault address/si_code/module offset/fake-module
  offset 0 and, on x86_64, zero `rax`/`rdi`/`rsi`; failed first with blank
  fields, now PASS locally and in CI.
- `7b49256` - `spikes/P4/spike_p4.cpp`: registers
  `spike_p4.elf` range `__text_start`..`__eh_frame_end`; if
  `initializeNativeCode` returns 0 it logs a clear failure, writes a FAIL
  result (`GameActivity.initializeNativeCode returned 0`), and stops after
  step 6 instead of entering steps 7-9.  `.gitignore` ignores the new test
  binary.
- Dictionary `LoadSettingsZstdDictionary` warning and `getTheme` were left
  unchanged: no evidence they caused this failure (the crash was Axiom's
  `attr_for(NULL)`).

## Repo state
- GitHub repo: `1ncb/Axiom`, branch `main`, HEAD `7b49256`.
- Commits since run-10 source (`71dba90`): `8e7ec42` (upload P4 ELF),
  `beff023` (ALooper), `eff418a` (NULL attr), `53788ff` (signal formatter
  + test), `7b49256` (P4 range + early stop).
- Local host tests: `make -C tests run` PASS for all five binaries:
  `shims_host_test`, `fake_jni_host_test`, `loader_host_test`,
  `asset_layout_host_test`, `signal_guard_host_test`.
- Local OpenOrbis P4 `spike_p4.elf` compiles and links; packaging still
  runs on x86_64 CI.
- CI: **GREEN** - run `52023934878` on `7b49256`; jobs `build`,
  `s1v-vulkan`, `s3-tls` all succeeded.  Build job ran all five host tests
  (including `signal_guard_host_test: PASS` on x86_64).
- Artifact `Axiom` (build job), artifact id `17941309507`, 24,898,601
  bytes, downloaded and inspected under
  `/data/data/com.termux/files/usr/tmp/opencode/run11`:
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
    `28aab18c06b5eb815b136af0c2e0f89c38b64c4c72cd0a059253a70093e6a1b6`
    (this is the run-11 console package).
  - `build/eboot.bin`, 935,824 bytes, sha256
    `7f8a2b351fe8fd5b51659c92283f3b4993faa2abf75e572ab0c17639d9ff4f07`
    (main app eboot, not the P4 binary).
  - `spikes/P4/build/obj/spike_p4.elf`, 1,283,368 bytes, sha256
    `b8c22e0ea6654d10e1cf658b9846f11e1f115dda5a5f41eeb0940153437876c2`
    (run-11 P4 ELF, now uploaded for symbolization).
  - Do not reuse run-10 pkg sha256
    `ec5dc3ed35a215d2b6031b85a7a3f86b7122a40f50deed51b82ed794b3257f6e`.

## Files created or changed
- 2026-12-27 - `.github/workflows/build.yml` - upload P4 `spike_p4.elf`
  in the build artifact.
- 2026-12-27 - `src/shims/android_shims.cpp` - per-thread ALooper,
  shared fallback, event translation, callback removal, wake drain,
  `ALooper_pollAll`.
- 2026-12-27 - `src/shims/pthread_shims.cpp` - NULL `attr_for` guard and
  NULL attr handling in `axiom_pthread_create`.
- 2026-12-27 - `src/signal_guard.cpp` - explicit hex printing including
  zero values.
- 2026-12-27 - `spikes/P4/spike_p4.cpp` - P4 main signal range and stop on
  `initializeNativeCode` 0.
- 2026-12-27 - `tests/shims_host_test.cpp`, `tests/signal_guard_host_test.cpp`,
  `tests/Makefile`, `.gitignore` - ALooper/NULL-attr tests, formatter test,
  ignore rule.
- 2026-12-27 - `docs/PHASE4-JNI.md` - run 10 record, disassembly evidence,
  fixes and CI artifact.
- 2026-12-27 - `docs/handoff/25-phase4-run9-status.md` - archived previous
  handoff.
- 2026-12-27 - `README.md` - status for run 10 outcome / run 11 pending.
- 2026-12-27 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Run 10 asset path fix passed (`content`/`android` present, `setAssetFolder /data/axiom/assets/content`, no canonical error) | **VERIFIED** | Supplied `~/P4.log` lines 2-3 and 2592. |
| Run 10 `initializeNativeCode -> 0x0` due to NULL `ALooper_forThread` | **VERIFIED (static)** | `libroblox.so` `0x2c7ca1b` calls `ALooper_forThread@plt`; NULL path logs `0x4de3c5` and returns 0; Axiom old `axiom_ALooper_forThread` returned NULL on unprepared thread; ProsperoBlox reference returns shared fallback. |
| Run-10 crash `rip=0x42996c` is `attr_for(NULL)` in Axiom | **VERIFIED** | Exact CI P4 ELF (sha `991da0...`) base `0x400000` verified via `g_env_obj` offset `0xed268` == log `env=0x4ed268`; `addr2line 0x2996c` -> `attr_for`, `movq (%rax), %rax`; `pthread_create` caller `0x28744` passes NULL-capable attr unprotected. |
| ALooper fixes match Android/ProsperoBlox semantics | **VERIFIED locally + CI host** | `test_alooper()` PASS; ProsperoBlox `native_activity.c` cross-check. Console behavior **UNVERIFIED until run 11**. |
| NULL attr crash fixed | **VERIFIED locally + CI host** | `test_pthread_null_attr()` segfaulted before fix and PASS after; console **UNVERIFIED until run 11**. |
| Signal formatter prints zero fields, all values | **VERIFIED locally + CI x86_64** | New `signal_guard_host_test` PASS both locally (aarch64) and CI (x86_64, including zero register assertions); failed before fix. Console log **UNVERIFIED until run 11**. |
| P4 main signal module range and early stop on handle 0 | **VERIFIED compile/link + CI** | Local P4 ELF links with `__text_start`..`__eh_frame_end`; CI run 52023934878 builds package. Console behavior **UNVERIFIED until run 11**. |
| Dictionary warning / `getTheme` caused the crash | **NO EVIDENCE** | Crash is in Axiom `attr_for(NULL)`; warning appeared before crash but not shown causal. Left unchanged. |
| AVX2 dispatch safe | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; gate remains open. |
| `PlatformParams.assetFolderPath` value | **OPEN** | Still `<assets>` root (`g_asset_dir`); run 10 reached `nativeInitClientSettings` before crash, no evidence it blocked. |
| Host-side fake_jni `stat` layout | **OPEN RISK** | `src/android/fake_jni.cpp` calls OpenOrbis libc `stat` directly; unchanged (see `docs/STUB-AUDIT.md`). |

## What the user must do next
1. Download the `Axiom` artifact from green CI run `52023934878` (artifact
   id `17941309507`) and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes; sha256
   `28aab18c06b5eb815b136af0c2e0f89c38b64c4c72cd0a059253a70093e6a1b6`)
   from `/data/pkg` as before.  Do not reuse the run-10 pkg.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged
   (`assets/content` and `assets/android` already present); `/data/axiom/files`
   and `/data/axiom/cache` already exist.
3. Install and run P4; wait ~30 s if it looks stuck, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`, and
   `/data/axiom/logs/last_step.txt` (include any retry files, naming which
   run produced which file).  Also report whether the console closed
   normally, froze, or showed a CE error, and confirm the pkg hash if
   convenient.
4. In the new log, check:
   - `P4 signal range spike_p4.elf: 0x400000..0x...` appears.
   - `GameActivity.initializeNativeCode` logs a nonzero handle and no
     `Unable to retrieve native ALooper`.
   - Lifecycle natives (`onStartNative`, `onResumeNative`, surface) are
     actually called, then report the next step/crash.
   - If it still returns 0, the probe now stops after step 6 with
     `=== AXIOM RESULT: P4 ===` / `FAIL` and
     `GameActivity.initializeNativeCode returned 0`; send that log.
   - If a SIGSEGV/SIGILL occurs, send the full `SIGNAL:` block; zero
     fields should now print as `0x0` and module should be `spike_p4.elf`
     or `libroblox.so`, not blank/`unknown`.

## Open questions
- What does the engine do next once `initializeNativeCode` returns a
  real handle: do lifecycle callbacks (`onStartNative` etc.) succeed, and
  where does the next blocker appear?
- Will `nativeAppBridgeSetInitParams` / `nativeInitClientSettings` behave
  differently with a valid native engine handle; does the dictionary
  warning matter later?
- Does `PlatformParams.assetFolderPath` need `<assets>/content` rather
  than `<assets>` root? Still no run evidence.
- Do `getProcessTimestamp` and `Class.getClassLoader` return values ever
  matter? Still no evidence.
- AVX2 dispatch remains unproven; gate open.

## Next stage plan
1. Read run-11 `P4.log`/`P4.heartbeat`/`last_step.txt`; confirm the ALooper
   fix yields a nonzero `initializeNativeCode` handle and lifecycle natives
   run.
2. If a new crash appears, symbolize its RIP against the uploaded run-11
   `spike_p4.elf` (sha `b8c22e...`) or libroblox offset, and fix the next
   concrete Axiom/guest-shim blocker.
3. Only touch dictionary/`getTheme` or other warnings if run-11 evidence
   shows they block startup.
4. Keep the AVX2 gate open until console evidence or emulation justifies
   lifting it.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan
1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046**
(x86_64 split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
