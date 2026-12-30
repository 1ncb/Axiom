# HANDOFF

## Stage
Phase 4: run-16 crash/CA/startup triage complete | status: **WAITING FOR CONSOLE RUN 17** (final CI artifact pending/download next)

## Summary
Run 16 was supplied as `~/P4.log` 2,959 lines, sha256
`2cacbd151433126754f71a7d1aae223ca9810b90679ab6953ab91f3537382f4d`,
and `~/P4.heartbeat` 19 lines, sha256
`7f76cc0a1e310cc0bae80abccf703d0e83c0b4d56bc0c5a4e8e8f2e51669f82b`
(no `last_step.txt` reported).  The repo-root `P4.log` / `P4.heartbeat`
remain stale and were not used.  The previous handoff was archived as
`docs/handoff/31-phase4-run16-status.md` (it describes the run-15 state and
the run-16 package instructions).

Run-16 facts verified from `~/P4.log` (exact guest ELF sha256
`ed4a10b73f6fcf6f4f818ae865a5703dbf751a9bc3023eaf8724f3b3e2f0ade2`):
- All 2,378/2,378 constructors ran; the lifecycle/surface path reached
  `STEP: step 7: lifecycle + surface` and `STEP: call onStartNative(8606013440)`.
- At line 6, startup logged
  `P4 TLS CA bundle: NOT installed (source /data/axiom/assets/ssl/cacert.pem
  missing or not a regular file); source=/data/axiom/assets/ssl/cacert.pem
  dest=/data/axiom/files/exe/ssl/cacert.pem`.  The console was reported to
  contain `/data/axiom/assets/ssl/cacert.pem`; run 16 had no stat diagnostics
  to distinguish an `ENOENT`/path mismatch, a non-regular `st_mode`, or a
  guest `stat` ABI/translation failure.
- `MainGameActivity.getNativeHelper()` was unimplemented (line 2885) and
  returned null.  `[FLog::NativeDM] initialize: state:1. areFlagsLoaded:false.`
  and `getFlagsFromEngine_:` still ran, followed by `bootstrapTheApp_:`.
- Client settings dictionary loading failed (lines 2888-2889):
  `[DFLog::LoadSettingsZstdDictionary] Dictionary file does not exist or is
  empty: a2efd5754a08f408724fb4ddddc139a9ece835ccb7fd620517255ab955187eee.dict`
  and `Dictionary not found at /data/axiom/assets/android/, disabling for
  client settings`.
- `MainGameActivity.bootstrapTheApp()` was also unimplemented.  During that
  call the main logger and JNI logging ran concurrently and crashed at
  `spike_p4.elf+0x41095` (musl `fputc`) with `fault address=0xf4`, `SIGSEGV`,
  inside the shared console log path; this is the run-16 crash, not a guest
  engine fault.
- `Resources.getDisplayMetrics()` was unimplemented during surface/engine
  setup and produced `[FLog::NativeEngine] API version 0, Density 0.000.`; it
  is not part of the Task 3 startup-helper fix and remains unimplemented.

## Work completed for run 17 (source current as of `ac064fa`)
- **Task 1 - console logger crash (commit `ad3750b`)**:
  - Serialized all console logger state, stdout/file/UDP writes with a
    `pthread_mutex_t`; screen callbacks are invoked outside the mutex, and the
    signal handler still uses raw `write(2)` on its own `O_APPEND` fd.
  - Added `tests/log_host_test.cpp` + Makefile target.  Host test passes.
  - Root cause of run-16 crash: concurrent unsynchronized logging from the
    native flag/bootstrap path and JNI calls corrupted shared stdio state;
    fix removes the race rather than masking the fault.
- **Task 2 - Orbis stat layout + CA diagnostics (commit `0623a8e`)**:
  - Added strong Orbis `stat`/`fstat`/`lstat`/`fstatat` in
    `src/shims/orbis_stat.cpp` + `src/shims/orbis_stat.h`, translating the
    raw 120-byte kernel/FreeBSD stat into OpenOrbis's declared 128-byte
    `struct stat` layout while preserving `S_ISREG` and error semantics.
    Relative paths go through `detail::resolve_path`; `lstat` follows `stat`
    (PS4 has no symlinks); `fstatat` handles absolute/`AT_FDCWD`/empty-path
    fd forms and returns `ENOSYS` for unsupported `dirfd`-relative forms.
  - `src/asset_layout.h` now reports
    `stat_rc=<n> errno=<n> st_mode=0x... st_size=<n> isreg=<0|1>` in the
    `NOT installed` reason on run 17, and `spikes/P4/spike_p4.cpp` carries the
    expanded `ca_err[512]` buffer.  `tests/asset_layout_host_test.cpp` and
    `tests/shims_host_test.cpp` cover install failure, raw-stat translation
    and diagnostics.
  - Important: the raw-stat layout mismatch alone is **not proven** to have
    caused run 16's CA failure (the raw mode low bits still contain regular
    file bits); run 17's `stat_rc`/`errno`/`st_mode`/`st_size` fields will
    identify the actual cause.  Do not claim the CA issue is fixed until that
    log is read.
- **Task 2b - exact console asset destinations**:
  - Zstd client-settings dictionary (filename is the 64-char lowercase
    sha256): upload/copy to
    `/data/axiom/assets/android/shared_compression_dictionaries/a2efd5754a08f408724fb4ddddc139a9ece835ccb7fd620517255ab955187eee.dict`
    (1,584,287 bytes; sha256 equals the filename hash).  Verified present
    locally under `axiom_apk/base/assets/...`, `axiom_apk/merged/...`,
    `axiom_apk/apkm/base.apk`, and `roblox_x86_64.apk`.  Run 16 proves it is
    missing at the console path above; the engine also logs
    `Dictionary not found at /data/axiom/assets/android/`.
  - CA bundle source: `/data/axiom/assets/ssl/cacert.pem` (248,842 bytes,
    sha256 `869545a59e7cf5f7f8edb9e1dfd28ff4472d2e237948ef65507c7659be69fcc2`);
    runtime copy destination:
    `/data/axiom/files/exe/ssl/cacert.pem` (created by `install_ca_bundle`).
    It is the APK's `assets/ssl/cacert.pem`.
- **Task 3 - startup JNI callbacks (commit `ac064fa`)**:
  - `MainGameActivity.getNativeHelper()` now returns a stable non-null
    `NativeHelper` associated with the activity's `M` field (populated in
    `populate_defaults`); `NativeHelper.a` back-references the activity,
    matching `MainGameActivity.<init>`.
  - `MainGameActivity.bootstrapTheApp()` records an async unpack request and
    returns immediately, logging
    `JNI: MainGameActivity.bootstrapTheApp: async asset unpack requested
    (executor not run; InitParams not fabricated)`.  It does **not** run the
    real executor/`Loj/k0` task, does not fabricate settings/flags/InitParams,
    and does not synchronously call `nativeAppBridgeSetInitParams`.
  - `NativeHelper` is preloaded and mapped to `java/lang/Object`.
    `gameActivity_getShellFlagKeys()` returns a fresh empty `String[]` (no
    shell flags are loaded in fake JNI).  `gameActivity_onFlagsLoaded(ByteBuffer)`
    consumes only the supplied buffer's remaining bytes (logging the byte
    count) without parsing JSON or inventing flags; `onFlagsFailed` and
    `onEngineInitialized` log; all remaining `NativeHelper` callbacks evidenced
    by `libroblox.so`/DEX are explicitly acknowledged as safe no-ops instead
    of hitting `UNIMPLEMENTED`.  No account data, flags, settings, or
    InitParams values are fabricated.
  - Added host coverage in `tests/fake_jni_host_test.cpp` for stable
    non-null `getNativeHelper`, async `bootstrapTheApp` request counting,
    empty shell-flag keys, buffer consumption, and every covered callback
    without incrementing `unimplemented_count()`.
  - The fake JNI native-callback behavior is static/DEX-disassembly driven and
    host-tested only; console startup progression must be verified in run 17.
    Native `initEngine_` still aborts if engine settings are null/invalid, so
    real setting/flag production must come from the engine flow, not fakes.

## Repo state
- GitHub repo: `1ncb/Axiom`, branch `main`.
- Commits since `8f7ba04` (run-15 handoff): `ad3750b` (logger),
  `0623a8e` (stat/CA diagnostics), `ac064fa` (startup JNI).  This handoff
  archive/docs update is a separate docs commit on top.
- Local Termux aarch64 `make -C tests run`: all six host binaries PASS
  (`shims`, `fake_jni` with `unimplemented=0`, `loader`, `asset_layout`,
  `signal_guard`, `log`).
- Local Orbis cross-compile: `fake_jni.o` compiled and `spike_p4.elf` linked
  with the Android toolchain; full packaging cannot run in Termux because
  `PkgTool.Core`/`create-fself` are Linux binaries, so CI is the packaging
  source.
- Untracked local files intentionally not committed: `P4.heartbeat`,
  `ci-artifacts/`, `tools/__pycache__/`.

## Final CI/artifact for run 17
- CI run `52467590544` on `ac064fa` is **GREEN**: `build`, `s1v-vulkan`,
  `s3-tls` all succeeded.  Downloaded artifact `Axiom` id `18122336592`
  (24,933,620 bytes) to
  `/data/data/com.termux/files/usr/tmp/opencode/run17-ci-ac064fa`.
- Run-17 P4 package:
  `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
  `ccfcd9f138c3da74980c24ec94837d18d58e15be8d07693ebbaf0bc1b5313f5f`.
- Run-17 `build/eboot.bin`: 987,920 bytes, sha256
  `e7eb1c637f92d9ddd974151ea3c6044ae15fbf35bf2fbe9b71f6b680b5243c02`.
- Run-17 `spikes/P4/build/obj/spike_p4.elf`: 1,325,048 bytes, sha256
  `035cca776d5b01b6f708140f7867b1342015c5a9d70844e15d4890d3e33c2a19`
  (symbolize any run-17 crash against this exact ELF).
- Other packages in the artifact: `IV0000-AXIM00001_00-AXIOMPS400000000.pkg`
  sha256 `79f91ec5e745f0f1cfe1bbbce634d25cb6416115c48f407aa3a14ff14940fae8`;
  `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
  `44a713ed4ab3761bfe138cb1b55a5436de07b4d05c875d877129b47f95a1e66c`;
  `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
  `0e32d13765856e902940af907fc5450c8de7b2d36bf85f2b8c9a3608d335de5e`.
- Do not reuse run-16 pkg (`IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` sha256
  `eba62c9c8ff20791d5c33c529cf569bd67948fd24ab22df17e2eabccb8f406bd`).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Run-16 console crash was unsynchronized logging in `fputc` at ELF+0x41095 | **VERIFIED from run-16 log/source; fix UNVERIFIED on console** | Run-16 signal block lines 2891-2900; logger mutex fix `ad3750b`; host log test passes. Confirm no `SIGNAL:` in run 17. |
| Run-16 `getNativeHelper()` returned null after `UNIMPLEMENTED` | **VERIFIED from run-16 log** | `~/P4.log` line 2885; fixed in `ac064fa`; host test covers stable non-null helper and class/field association. Console verification pending. |
| `bootstrapTheApp()` is unimplemented in fake JNI and async in real Java | **VERIFIED from DEX/native disassembly; fake JNI behavior host-tested only** | Native helper `0x2d14ba0`; `MainGameActivity` DEX submits `Loj/k0` and returns; fake JNI records request without InitParams. Console verification pending. |
| Zstd `.dict` exact console FTP path | **VERIFIED against APK/merged assets and run-16 log; presence on console UNVERIFIED** | Exact 64-char hash filename above; run-16 warning proves missing console file. |
| CA bundle `/data/axiom/assets/ssl/cacert.pem` was reported missing/non-regular despite console file | **CAUSE UNVERIFIED** | Run 16 line 6 has no `stat_rc`/`errno`/`st_mode`; Task 2 adds those fields. `stat` ABI translation tested on host, not yet console-verified. |
| Strong Orbis stat translation preserves regular-file detection | **UNVERIFIED on console** | `0623a8e`; host tests pass; need run-17 `P4 TLS CA bundle:` diagnostics. |
| Locale/theme calls (`getRobloxLocale`/`getGameLocale`/`getTheme`) | **UNIMPLEMENTED; no evidence they block startup** | Run-15/16 progressed past them; revisit only if a run logs a direct failure. |
| `Resources.getDisplayMetrics()` | **UNIMPLEMENTED** | Run-16 log lines 2876-2880 (`API version 0, Density 0.000`); not part of Task 3, may be addressed if it blocks later stages. |
| AVX2 dispatch safe | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; gate remains open. |

## What the user must do next
1. On the console, ensure the Zstd dictionary exists at the exact path above
   (create `/data/axiom/assets/android/shared_compression_dictionaries/` if
   needed).  Keep `/data/axiom/assets/ssl/cacert.pem` at its exact path
   (248,842 bytes, sha256
   `869545a59e7cf7f7f8edb9e1dfd28ff4472d2e237948ef65507c7659be69fcc2`); do not
   move or rename it before run 17, because run 17's diagnostics will tell us
   why the stat failed.
2. Download the `Axiom` artifact from the final green CI run on `ac064fa`
   (see the artifact details filled above / the conversation report), install
   the new `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, and run P4 (run 17).
   Do not reuse the run-16 pkg (`eba62c9c...`).
3. Wait ~30 s if it looks stuck, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`, and
   `/data/axiom/logs/last_step.txt` (include retry files, naming which run
   produced which), and report whether the console closed normally, froze, or
   showed a CE error.  The pkg/eboot/elf are build artifacts, not files to
   send back.
4. In the run-17 log check:
   - `P4 TLS CA bundle: installed ...` or `NOT installed (... stat_rc=...
     errno=... st_mode=... st_size=... isreg=...)`; send the whole line.
   - No `Dictionary file does not exist or is empty` / `Dictionary not found
     at /data/axiom/assets/android/` warnings.
   - No `UNIMPLEMENTED ... MainGameActivity.getNativeHelper()` or
     `.bootstrapTheApp()` and no `UNIMPLEMENTED` for the `NativeHelper`
     callbacks; look for the async bootstrap request log line.
   - No `SIGNAL:` block; if a crash occurs, symbolize against the new
     `spike_p4.elf` sha256 reported above (not the run-16 ELF).

## Open questions
- Why did run 16's `stat("/data/axiom/assets/ssl/cacert.pem")` fail while the
  console file was reported present?  Run-17 diagnostics will distinguish
  errno/path/mode/ABI causes.
- Does the engine proceed without crashing now that `getNativeHelper()` is
  non-null and `bootstrapTheApp()` is acknowledged?  The real Java asset
  unpack/executor/InitParams flow is still not executed by fake JNI; watch for
  the next concrete blocker rather than fabricating settings.
- Does the Zstd dictionary warning disappear once the exact `.dict` path is
  populated, and what flag/settings stage follows?
- Do locale/theme or `getDisplayMetrics` ever block later startup? Keep them
  deferred unless a run shows a concrete failure.
- What real `Surface`/`ANativeWindow`/`AHardwareBuffer` behavior will be needed
  after network/flags/startup progresses?  Keep fake window until graphics
  phase; requirements remain in `docs/PHASE4-JNI.md`.
- AVX2 dispatch remains unproven; gate open.

## Next stage plan
1. Read run-17 `P4.log`/`P4.heartbeat`/`last_step.txt`; verify logger crash is
   gone, `getNativeHelper`/`bootstrapTheApp` are handled, dictionary warning
   clears, and capture the CA diagnostic fields.
2. If CA still fails, act only on the logged cause (`stat_rc`/`errno`/mode/
   size/path) with a host test and console recheck; keep console claims
   separate from static/host proof.
3. Follow the first new concrete startup blocker (flags/settings/network/TLS
   or JNI) with redacted logs and host tests; do not fabricate settings,
   flags, account info, or InitParams.
4. Keep locale/theme/display-metrics/`ANativeWindow` real behavior deferred
   until evidence or graphics phase; keep AVX2 gate open.
