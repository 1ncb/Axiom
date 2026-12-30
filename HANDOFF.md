# HANDOFF

## Stage
Phase 4: run-17 startup/network triage complete | status: **WAITING FOR CONSOLE RUN 18** (CI artifact ready)

## Summary
Run 17 was supplied as `~/P4.log` 3,040 lines, sha256
`f569309bbf85eed729a9ebfa88da56bd4fe440ea68b2f4ddacda04c9d8b5812a`,
and `~/P4.heartbeat` 19 lines, sha256
`35609c9a8bc95ace266c1a7974f069b6a08f7daea8a1d41c9a824196f64cb514`
(no `last_step.txt` reported).  The repo-root `P4.log` / `P4.heartbeat`
remain stale and were not used.  The previous handoff was archived as
`docs/handoff/32-phase4-run17-status.md` (it describes the run-16 state and
the run-17 package instructions).

Run-17 facts verified from `~/P4.log` (exact guest ELF sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`):
- All 2,378/2,378 constructors ran; `P4 JNI_OnLoad -> 0x10006`,
  `P4 initializeNativeCode -> 0x200f55800`, and startup steps 1-8 ran.
  The run-16 logger crash did not recur: there was no `SIGNAL:` block.
- `MainGameActivity.getNativeHelper()` and `bootstrapTheApp()` no longer
  hit `UNIMPLEMENTED`; the async bootstrap request line was logged.  The
  handshake proceeded through `nativePostClientSettingsLoadedInitialization3`.
- The Zstd client-settings dictionary warning remained:
  `Dictionary file does not exist or is empty:
  a2efd5754a08f408724fb4ddddc139a9ece835ccb7fd620517255ab955187eee.dict`
  and `Dictionary not found at /data/axiom/assets/android/, disabling for
  client settings`.
- The startup flag fetch and `nativeInitClientSettings` both failed with
  `HttpError: InvalidUrl`.
  - Flag worker `tid=36523272512` logged `settingsUrl:
    https://clientsettingscdn.roblox.com/v2/settings/application/GoogleAndroidApp`
    at 18.002438 and `fetch flag exception: HttpError: InvalidUrl` at
    18.195229.
  - DNS worker `tid=36523274816` resolved `clientsettingscdn.roblox.com`
    to `143.204.4.82` (`sce-resolver`, line 2994) and exited.
  - Curl/network worker `tid=36523273664` logged
    `pthread side table full (256 slots)` (line 2945), then keepalive
    `setsockopt level=6 opt=4/5/6` failures (`ENOPROTOOPT`, lines
    2998/3000/3002).  This shows the request reached connection setup
    before `InvalidUrl`; the raw curl completion code was not logged.
  - Main thread `tid=36523263296` logged `getFlags: success = false`,
    `NativeHelper.gameActivity_onFlagsFailed: flag fetch reported failure`,
    then a second `settingsUrl` at 18.207237 and `InvalidUrl` at 18.208635
    (no DNS line; consistent with the DNS cache hit), followed by
    `P4 nativeInitClientSettings -> 1`.
  - Startup then logged `RBXCRASH: FatalRuntimeError (Can't initialize the
    TaskScheduler before flags have been loaded)` at 18.225210.
- The CA bundle is still **NOT installed** (line 6):
  `P4 TLS CA bundle: NOT installed (source /data/axiom/assets/ssl/cacert.pem
  missing or not a regular file (stat_rc=-1 errno=13 st_mode=0x00000000
  st_size=0 isreg=0)); source=/data/axiom/assets/ssl/cacert.pem
  dest=/data/axiom/files/exe/ssl/cacert.pem`.
  `errno=13` is `EACCES`; the reason the source path is inaccessible is not
  yet proven.  This will likely be the next blocker after `InvalidUrl`.
  Do **not** bypass certificate verification or disable CA checks.

### Java/fake-JNI behavior after `bootstrapTheApp`
- Real Java `MainGameActivity.bootstrapTheApp()` submits an asynchronous
  unpack task (`Loj/k0`) and returns.
- Fake JNI currently logs
  `JNI: MainGameActivity.bootstrapTheApp: async asset unpack requested
  (executor not run; InitParams not fabricated)` and returns immediately.
  It does not run the real asset-unpack executor, does not fabricate
  settings/flags/InitParams, and does not synchronously call
  `nativeAppBridgeSetInitParams`.
- In run 17 the later `InitParams` getters were still `UNIMPLEMENTED` and
  returned defaults, but this did not stop the engine from continuing to
  step 8 and `nativeInitClientSettings`; the observed blocker there was
  `InvalidUrl`.  Do not build graphics yet and do not fabricate settings.

## Work completed for run 18 (source current as of `f61bf12`)
- **Commit `e7669f0` - identify the exhausted pthread side-table pool**:
  - `pool_get` now takes the pool name and logs
    `pthread side table full pool=%s used=%zu capacity=%zu` for
    `mutex`, `cond`, `rwlock`, or `sem`.  Run 17's old diagnostic
    (`pthread side table full (256 slots)`) could not identify which
    pool was exhausted; run 18 will.
  - Added host coverage in `tests/shims_host_test.cpp` for pool exhaustion
    diagnostics and pool behavior.
- **Commit `f61bf12` - log every network call with bounded safe arguments**:
  - `src/shims/net_shims.cpp` now emits one bounded `net:`/`dns:` line per
    network call with sanitized, bounded host/service names and addresses,
    result, and guest errno preserved across both success and failure.
  - Covered families include `socket`, `socketpair`, `bind`, `connect`,
    `listen`, `accept`/`accept4`, `shutdown`, `getsockname`/`getpeername`,
    `getsockopt`/`setsockopt`, `sendto`/`recvfrom`, `sendmsg`/`recvmsg`,
    `sendmmsg`/`recvmmsg`, `getaddrinfo`, `getnameinfo`, `gethostbyname`,
    and `__sendto_chk`.  The `sendto_guest` routing makes `sendto` and
    `__sendto_chk` log once; mmap wrappers log the aggregate call plus
    per-message internal lines.
  - Logs record only safe metadata (lengths, flags, addresses, sanitized
    hostnames/services, results, errno); payloads, cookies, tokens, raw
    HTTP headers, and control characters are not logged.  Hostnames are
    bounded to 96 chars and services to 32 chars; the existing shim logger
    limits each line to 512 bytes.
  - Added failing-first host tests in `tests/shims_host_test.cpp` covering
    every network wrapper, errno preservation, payload non-leakage, and
    bounded/sanitized names.
- Local `make -C tests run`: all host test binaries PASS
  (`shims` 505/505 coverage with 24/24 previously resolved still provided,
  `fake_jni_host_test` with `unimplemented=0`, `loader_host_test`,
  `asset_layout_host_test`, `log_host_test`).

### Why `InvalidUrl` is not yet "fixed"
Static analysis of the guest engine proved the normal curl completion path
maps raw curl result 1/3 to engine enum 1 (`InvalidUrl`), while raw 77 (CA
bundle problem) maps to 12, not `InvalidUrl`.  Alternate direct paths also
exist: URL validation failure at `0x2090ae0` and HTTP method/header/newline
validation failure at `0x2091370`.  Run 17 shows the request reached
connection setup before `InvalidUrl`, but the raw curl code and request
fields are still unobserved.  Run 18's new `net:`/`dns:` logs are intended
to distinguish these causes.  Do not change HTTP/curl behavior without
that console evidence.

## Repo state
- GitHub repo: `1ncb/Axiom`, branch `main`.
- Commits since `a827a5e` (run-16/17 handoff): `e7669f0` (pthread pool
  diagnostic) and `f61bf12` (per-call network logging).  This handoff/doc
  update is a separate docs commit on top.
- Local Termux aarch64 `make -C tests run`: all host binaries PASS.
- Untracked local files intentionally not committed: `P4.heartbeat`,
  `ci-artifacts/`, `tools/__pycache__/`.  Never commit console logs,
  credentials, cookies, tokens, or guest binaries.

## Final CI/artifact for run 18
- CI run `52712806485` on `f61bf125c814a228e0ad132cd54f0e0bd305e1a8`
  is **GREEN**: `build`, `s1v-vulkan`, `s3-tls` all succeeded.  Build
  log confirms all host tests PASS on x86_64, including
  `shims` `RESULT: PASS` / `coverage: 505/505` /
  `previously resolved: 24/24 still provided`,
  `fake_jni_host_test: PASS (unimplemented=0)`,
  `loader_host_test: PASS`, `asset_layout_host_test: PASS`, and
  `log_host_test: PASS`.
- Downloaded artifact `Axiom` id `18224408264`, 24,941,981 bytes, under
  `/data/data/com.termux/files/usr/tmp/opencode/run18-ci-f61bf12`.
- Run-18 P4 package (install this exact one):
  `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
  `e82c88202844eb762dd37da6a04d7c17c8fa9c372418ab811102bdf7c19f0503`.
- Run-18 `build/eboot.bin`: 987,920 bytes, sha256
  `fa700baae3bc88ed6800029db1f06e3cc7e94d26d9e3a32a49098bc872099677`.
- Run-18 `spikes/P4/build/obj/spike_p4.elf` (download at
  `.../run18-ci-f61bf12/spikes/P4/build/obj/spike_p4.elf`): 1,342,168
  bytes, sha256
  `91018454730363c916ab52e146e5fdec44ade830eb108fabc775a929808da383`
  (use this exact ELF if run 18 crashes).
- Other packages in the artifact:
  `IV0000-AXIM00001_00-AXIOMPS400000000.pkg` sha256
  `56672cba15151829dcbc849cb0406d3520277bf060a3555eb73bd37b656ff081`;
  `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
  `f11ad00c11fe07b14b770d24ccc0be0c1766f85d4665b73a16a6c9c86e3cbab5`;
  `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
  `a4d11f3fb9713d6ecfcfd55fd1deafb2255f9d7bd658b2b4fc66b307d0facbd5`.
- Do not reuse run-17's package
  `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` sha256
  `ccfcd9f138c3da74980c24ec94837d18d58e15be8d07693ebbaf0bc1b5313f5f`.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Run-16 logger crash fixed | **VERIFIED on console run 17** | No `SIGNAL:` block in run-17 log; startup reached steps 7-8 and TaskScheduler fatal. |
| `getNativeHelper()` / `bootstrapTheApp()` fake-JNI fixes | **VERIFIED on console run 17** | No `UNIMPLEMENTED` for those calls; async bootstrap request logged; bootstrap callback chain reached `nativePostClientSettingsLoadedInitialization3`. |
| Java `bootstrapTheApp()` is async and fake JNI does not unpack assets/InitParams | **VERIFIED from DEX/native disassembly and run-17 log; real asset unpack remains unimplemented** | Native helper `0x2d14ba0`; run-17 fake JNI logged async request; `InitParams` getters remain `UNIMPLEMENTED` with defaults and did not immediately block progression. |
| DNS resolution works on console | **VERIFIED in run 17** | `dns: clientsettingscdn.roblox.com stage=sce-resolver address=143.204.4.82` (line 2994). |
| Startup flag fetch and `nativeInitClientSettings` fail with `InvalidUrl` | **VERIFIED from run-17 log; root cause UNPROVEN** | Lines 3007/3018-3023; need run-18 `net:`/`dns:` lines and raw curl code evidence. |
| CA bundle source `/data/axiom/assets/ssl/cacert.pem` accessible on console | **FAILED in run 17; cause UNPROVEN** | Line 6: `stat_rc=-1 errno=13 st_mode=0 st_size=0 isreg=0`; expected 248,842 bytes, sha256 `869545a59e7cf5f7f8edb9e1dfd28ff4472d2e237948ef65507c7659be69fcc2`. Do not disable TLS verification. |
| Zstd dictionary console path exists | **WARNING UNCHANGED in run 17; presence UNVERIFIED** | Exact 64-char hash filename under `/data/axiom/assets/android/shared_compression_dictionaries/`; engine still logs missing/empty and disables it for client settings. |
| `pthread side table full (256 slots)` pool identity | **UNPROVEN in run 17** | Old diagnostic had no pool name; commit `e7669f0` adds `pool=mutex|cond|rwlock|sem used=<n> capacity=<n>` for run 18. |
| Network call logging implementation | **Host-tested; console UNVERIFIED** | `f61bf12`; host tests cover wrappers, errno, non-leakage, bounds. |
| Locale/theme/display-metrics shims | **UNIMPLEMENTED; no evidence they block current stage** | Run 17 still logged `UNIMPLEMENTED` for `getDisplayMetrics`, locale/theme, and `InitParams` getters, but continued into `nativeInitClientSettings`. |
| AVX2 dispatch safe | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; gate remains open. |

## What the user must do next
1. Install the run-18 package
   `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` from artifact
   `18224408264` (sha256
   `e82c88202844eb762dd37da6a04d7c17c8fa9c372418ab811102bdf7c19f0503`).
   Do not use the run-17 package (`ccfcd9f1...`).
2. Optionally check the CA source path on the console and report its
   permissions/contents, since run 17 reports `EACCES` for
   `/data/axiom/assets/ssl/cacert.pem`.  Do not disable TLS verification.
   The Zstd dictionary, if still absent, remains a separate warning.
3. Run P4 (run 18) and wait ~30 s if it looks stuck.
4. Send back `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`,
   and `/data/axiom/logs/last_step.txt` (name any retry files and which
   run produced them), and state whether the console closed normally,
   froze, or showed a CE error.  The pkg/eboot/elf are build artifacts, not
   files to send back.
5. In the new log, check:
   - All `net:` and `dns:` lines around the first `settingsUrl` and
     `InvalidUrl`: especially `net: getaddrinfo ...`, `dns: ...`,
     `net: socket ...`, `net: connect ...`, `net: sendmsg/recvmsg ...`,
     and any `result=-1`/`errno=...`.  These are intended to show whether
     the request fails in URL/method validation or in curl completion, and
     which syscall/errno is involved.
   - Any `pthread side table full pool=... used=... capacity=...` line
     (new `e7669f0` diagnostic) around the network worker.
   - Whether `P4 TLS CA bundle:` is now `installed` or still `NOT
     installed` (send the whole line); remember TLS verification must stay
     enabled.
   - Whether the Zstd dictionary warnings remain.
   - The startup result and any `RBXCRASH`/`SIGNAL:` line; if there is a
     crash, symbolize against run-18 `spike_p4.elf` sha256
     `91018454730363c916ab52e146e5fdec44ade830eb108fabc775a929808da383`.

## Open questions
- Which exact path produces `InvalidUrl`: normal curl completion raw 1/3,
  URL validation at `0x2090ae0`, or method/header validation at `0x2091370`?
  Run-18 `net:`/`dns:` logs are intended to settle this before any HTTP
  behavior change.
- Why does the console report `stat_rc=-1 errno=13` for
  `/data/axiom/assets/ssl/cacert.pem` while the file is expected to exist?
- Which side-table pool is full (`mutex`/`cond`/`rwlock`/`sem`), and what
  leaks or exhausts it?  Run-18 names the pool.
- Does the missing Zstd dictionary matter after flags/network proceeds, or
  is it only a client-settings cache optimization warning?
- What real Surface/`ANativeWindow`/`AHardwareBuffer` behavior will be
  needed after flags/network/startup progresses?  Keep fake window until
  graphics phase; requirements remain in `docs/PHASE4-JNI.md`.
- AVX2 dispatch remains unproven; gate open.

## Next stage plan
1. Read run-18 `P4.log`/`P4.heartbeat`/`last_step.txt`; inspect the new
   per-call `net:`/`dns:` sequence, preserved errno, and named pool
   diagnostic.
2. Act only on the logged cause of `InvalidUrl` (or the first new concrete
   blocker): add a failing-first host test, implement the narrow fix,
   commit, let CI build, and report the next package.  Do not fake payloads
   or bypass TLS.
3. If the CA `EACCES` remains, act only on the logged cause (path
   permissions/layout) with host tests; never disable certificate checks.
4. Keep locale/theme/display-metrics/`ANativeWindow` real behavior deferred
   until evidence or graphics phase; keep AVX2 gate open.
