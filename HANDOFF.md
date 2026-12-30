# HANDOFF

## Stage
Phase 4: run-18 network/TLS/constructor triage complete | status: **WAITING FOR CONSOLE RUN 19** (CI artifact ready)

## Summary
Run 18 reached the network connection setup and all 2,378 constructors, but
never logged `net: connect`: both attempts stopped after successful
`TCP_NODELAY`/`SO_KEEPALIVE` and failed keepalive `setsockopt` calls
(`ENOPROTOOPT`), then logged `HttpError: InvalidUrl` and the TaskScheduler
fatal.  The CA source path still returned `EACCES` (`errno=13`).

Three commits are ready for run 19:
- `1a621a2` maps guest TCP keepalive 4/5/6 to PS4/FreeBSD 256/512/1024 and
  logs every `fcntl`/`ioctl`/`poll` call (bounded, errno preserved).
- `3a05fad` extends the CA source failure diagnostic with uid/euid/gid/egid,
  an independent `open()` result, and each parent directory's stat/mode/uid/gid.
- `8cbe05f` stops one-line-per-constructor logging (start/count/failures only)
  while keeping the current constructor in `last_step.txt`, heartbeat and
  signal breadcrumb ring; adds `AGENTS.md` and morning working habits.

The previous handoff was archived as
`docs/handoff/33-phase4-run18-status.md` (run-17/18 state and run-18 package
instructions).  Run 19 must use the new package below.

## Repo state
- GitHub account/repo: `1ncb/Axiom`, branch `main`.
- Code commits pushed: `1a621a2` (task 1), `3a05fad` (task 2), `8cbe05f`
  (task 3).  Handoff/docs commit follows on top.
- Latest code CI run `52790806985` on
  `8cbe05fe9fbe3b56eddbc751db542a8ecba08ff5` is **GREEN**:
  `build`, `s3-tls`, `s1v-vulkan` all succeeded.
  Link: https://github.com/1ncb/Axiom/actions/runs/52790806985
- Toolchain: OpenOrbis PS4 Toolchain v0.5.4 (local `/data/data/com.termux/files/home/ps4tc/OpenOrbis/PS4Toolchain`).
- Local host tests: `make -C tests run` all PASS on Termux aarch64
  (`shims` PASS/505 coverage, `fake_jni_host_test` PASS unimplemented=0,
  `loader_host_test`, `asset_layout_host_test`, `signal_guard_host_test`,
  `log_host_test` PASS); Orbis compile/link of `spike_p4.elf` succeeded
  locally (Termux cannot run Linux x86_64 PkgTool/create-fself; CI does).
- Untracked local files intentionally not committed: `P4.heartbeat`,
  `ci-artifacts/`, `tools/__pycache__/`.  Never commit raw logs, artifacts,
  guest binaries, cookies, tokens, or diagnostics with secrets.

## Final CI/artifact for run 19
- Code CI run `52790806985` on `8cbe05f` is green (see above).
- Downloaded artifact `Axiom` id **`18257548294`**, 24,944,429 bytes, at
  `/data/data/com.termux/files/usr/tmp/opencode/run19-ci-8cbe05f`.
- Run-19 P4 package (install this exact one):
  `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
  **`3d65fc3ce3fd7163a680acac7d55f7e4473e005f37427b5c3d627434697bbe45`**.
- Run-19 `build/eboot.bin`: 987,920 bytes, sha256
  `14bc1949e60817973932595acc81712105b6eff4ed1b5a939fa6a7d0003a29b9`.
- Run-19 `spikes/P4/build/obj/spike_p4.elf` (exact symbolization ELF, at
  `.../run19-ci-8cbe05f/spikes/P4/build/obj/spike_p4.elf`): sha256
  **`be26a7e1334289dbf51a42fb9f9a6e33ae21bdc21150c2770696480ae251e6ec`**.
- Other packages in the artifact:
  `IV0000-AXIM00001_00-AXIOMPS400000000.pkg` sha256
  `776a35489e24355af49fe218481245a08d0dca68e67a2e34f7ffc6815128973e`;
  `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
  `7bbaf0d3c506f70e5a4c554f9ad3584769395c09be98e941bab8d037330b9ac0`;
  `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
  `794775878b68a438be6a5a5dc7d563d0866cfb0bb0bdcc0ffd76b6a1ae865af7`.
- Do not reuse run-18 package `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`
  sha256 `e82c88202844eb762dd37da6a04d7c17c8fa9c372418ab811102bdf7c19f0503`.
- Other artifacts from this run: `Axiom-S3` id `18258405590`,
  `Axiom-S1v` id `18256229141` (not needed for run 19).

## Files created or changed
- `src/shims/bionic_abi.cpp`: map guest/OpenOrbis TCP_KEEPIDLE/INTVL/CNT
  (4/5/6) to FreeBSD-shaped PS4 kernel values 256/512/1024; translate back
  to host values in `socket_optname_to_host`; unknown options still fail.
- `src/shims/libc_shims.cpp`: bounded per-call log lines for `fcntl`,
  `ioctl` and `poll` success/failure with preserved guest errno; read the
  variadic fcntl argument only for commands that take one.
- `src/asset_layout.h`: CA source failure context includes uid/euid/gid/egid,
  independent `open()` rc/errno, and each parent directory's
  stat/mode/uid/gid; still fails loudly and never changes TLS policy.
- `spikes/P4/spike_p4.cpp`: CA error buffer 1024; constructor observer now
  updates `last_step.txt`/heartbeat/signal ring quietly per constructor;
  logs only initializer start, entries/called/skipped summary, and failure
  lines for null slots/loader failure.
- `src/axiom_log.h`: added `axiom_log_breadcrumb()` (updates `last_step.txt`
  under the log mutex without emitting a log line/UDP/screen callback);
  `axiom_log_step()` uses the same file writer.
- `tests/shims_host_test.cpp`: host tests for keepalive mapping and real TCP
  `setsockopt` success; per-call fcntl/ioctl/poll logging and errno.
- `tests/asset_layout_host_test.cpp`: host tests for uid/gid/open/parent-mode
  diagnostics, including a chmod-000 parent EACCES case when non-root.
- `tests/log_host_test.cpp`: verifies quiet breadcrumb emits no log line and
  no screen callback.
- `AGENTS.md`: mandatory session habits (grep logs/docs, targeted
  disassembly, console vs static vs inference, ABI evidence, safe bounded
  logging, quiet high-frequency loops, tests, secret/artifact rules).
- `docs/PRIOR-ART.md`: records OpenOrbis Linux-shaped TCP keepalive header
  values vs FreeBSD 9.3 kernel values and the Axiom mapping.
- `docs/handoff/33-phase4-run18-status.md`: archived run-17/18 handoff.
- `HANDOFF.md`: this run-18 findings/run-19 handoff.

## Verified vs unverified
| Item | Status (VERIFIED / UNVERIFIED / ASSUMED) | Evidence or how to verify |
| --- | --- | --- |
| Run-18 source files | **VERIFIED** | `/data/data/com.termux/files/home/P4.log` 3,053 lines sha256 `0bcfbe833b6a96b40ee190f68cb6558e2f2c12e5b15e26e92bd238eaadc2c7ff`; `~/P4.heartbeat` 19 lines sha256 `e423cd121d3d5517e299f8d32e1c8b200afd3d7edb5ee331bc0a5a4c59dfd091`. Repo-root `P4.log`/`P4.heartbeat` are stale and were not used. |
| Run-18 guest ELF | **VERIFIED** | `libroblox.so` sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`, matches expected run-18 guest. |
| Run-18 DNS works | **VERIFIED (console)** | Line 2961: `dns: clientsettingscdn.roblox.com stage=sce-resolver address=23.42.255.60 result=0 errno=0`; line 2883-2895 settings URL logged. |
| Run-18 socket setup | **VERIFIED (console)** | fd 33 lines 2967-2982 and fd 31 lines 3028-3033: `socket(domain=2,type=524289,proto=6)` succeeded; `setsockopt level=6 opt=1` (TCP_NODELAY) and `level=1 opt=9` (SO_KEEPALIVE) succeeded; `level=6 opt=4/5/6` failed with `result=-1 errno=92` (ENOPROTOOPT). |
| Run-18 `connect` ran | **FALSE / NOT OBSERVED** | No `net: connect` line in run 18.  Static disassembly of libcurl `Curl_socket` (`0x20aa5f4`) shows keepalive failures are ignored, then nonblock helper `0x20ab3b8` calls fcntl `F_GETFL=3`/`F_SETFL=4` and checks its return; failure jumps to error return before caller `singleipconnect` reaches `connect@plt` at `0x20aa58e`.  fcntl was not per-call logged before `1a621a2`, so the exact failure is inferred, not console-proven. |
| Run-18 startup failure | **VERIFIED (console)** | Line 2987/3034 `HttpError: InvalidUrl`; line 3036 `P4 nativeInitClientSettings -> 1`; line 3053 `RBXCRASH: FatalRuntimeError (Can't initialize the TaskScheduler before flags have been loaded)`.  Root cause of `InvalidUrl` remains unproven. |
| Run-18 constructors | **VERIFIED (console)** | Line 2595 `P4 initializers libroblox.so: entries=2378 called=2378 skipped=0`; per-constructor lines were 2,474 log lines (lines 61-2594) and saturated the log cap. |
| Run-18 rwlock pool full | **VERIFIED (console)** | Line 2918: `pthread side table full pool=rwlock used=256 capacity=256`.  Which guest code leaks/exhausts rwlocks is unproven. |
| CA source still inaccessible in run 18 | **VERIFIED (console), cause UNPROVEN** | Line 6: `P4 TLS CA bundle: NOT installed (source /data/axiom/assets/ssl/cacert.pem missing or not a regular file (stat_rc=-1 errno=13 st_mode=0x00000000 st_size=0 isreg=0)); source=... dest=...`.  Expected local source `/data/data/com.termux/files/home/axiom_apk/base/assets/ssl/cacert.pem` is 248,842 bytes, mode 0644, sha256 `869545a59e7cf5f7f8edb9e1dfd28ff4472d2e237948ef65507c7659be69fcc2`. |
| Keepalive ABI mapping | **VERIFIED locally (headers/host test); console UNVERIFIED until run 19** | OpenOrbis `include/netinet/tcp.h` has Linux 4/5/6; FreeBSD `stable/9` `sys/netinet/tcp.h` (PS4 kernel ABI lineage) defines `TCP_KEEPIDLE=256`, `TCP_KEEPINTVL=512`, `TCP_KEEPCNT=1024`; pinned orbis-compat tree has no `netinet/tcp.h`.  Host test checks mapping and real `setsockopt` success on TCP. |
| Per-call fcntl/ioctl/poll logging | **Host-tested; console UNVERIFIED** | `1a621a2`; host tests assert exact `fcntl fn=...`, `ioctl fd=... req=...`, `poll nfds=... fd0=...` lines and preserved errno.  Run-19 log should show what happens between setsockopt and connect. |
| CA diagnostic extension | **Host-tested; console UNVERIFIED** | `3a05fad`; host test checks uid/euid/gid/egid, open_rc/open_errno, parent euid/modes, and EACCES parent.  Run-19 line 6 must show these fields. |
| Quiet constructor logging | **Host-tested; console UNVERIFIED** | `8cbe05f`; `tests/log_host_test.cpp` verifies breadcrumb does not emit; `spike_p4` builds/links.  Run-19 log should have only `P4 initializers start libroblox.so` + summary (plus failures), while `last_step.txt` holds current `ctor libroblox.so N/2378 ...`. |
| TLS verification remains enabled | **VERIFIED (code policy)** | No certificate-check bypass added; `install_ca_bundle` fails loudly if source cannot be read.  The destination copy is still required for `CURLOPT_CAINFO`. |
| Zstd dictionary warnings | **UNVERIFIED / unchanged** | Still absent in run 18; wait for run-19 log. |
| Locale/theme/display-metrics/InitParams shims | **UNIMPLEMENTED; no evidence they block this stage** | Run 18 continued into `nativeInitClientSettings`; keep deferred. |
| AVX2 dispatch gate | **UNVERIFIED — gate open** | `docs/S4-avx2-dispatch-20261223.md`. |

## What the user must do next
1. Install the run-19 package from artifact `Axiom` id **`18257548294`**:
   `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes,
   sha256 `3d65fc3ce3fd7163a680acac7d55f7e4473e005f37427b5c3d627434697bbe45`).
   Do not reuse the run-18 package (`e82c8820...`).
2. Ensure `/data/axiom/assets/ssl/cacert.pem` is still present on the
   console as before; run 19 will now report uid/euid/gid/egid, `open()`,
   and every parent directory's mode/stat to explain the EACCES.  Never
   disable TLS verification.
3. Run P4 (run 19) and wait ~30 s if it looks stuck.
4. Send back, from `/data/axiom/logs/`:
   - `P4.log`
   - `P4.heartbeat`
   - `last_step.txt` (now carries the last constructor index/offset if a
     crash happens during constructors)
   Name any retry files and which run produced them; state whether the
   console closed normally, froze, or showed a CE error.  The pkg/eboot/elf
   are build artifacts, not files to send back.
5. In the run-19 log check:
   - The sequence around `net: socket`/`setsockopt`: keepalive options 4/5/6
     should now succeed (or show a concrete errno); look for
     `net: connect ...` and the new `fcntl`/`ioctl`/`poll` lines between
     setsockopt and connect, especially `fcntl fd=... cmd=3/4 ... result=-1`.
   - Whether `net: connect` now occurs, its `addr=`, result and errno, and
     what follows (`sendto`/`sendmsg`/`recvmsg`/poll/TLS) before
     `InvalidUrl`.
   - The full `P4 TLS CA bundle:` line with `uid=`, `euid=`, `gid=`,
     `egid=`, `open_rc=`, `open_errno=`, and `parents=[... mode=... uid=...
     gid=... rc=... errno=...]` to identify the EACCES source.
   - `P4 initializers start libroblox.so` + summary only (no per-constructor
     `STEP:` flood), and whether `pthread side table full pool=rwlock ...`
     still appears.
   - Startup result/crash lines; for crash symbolization use run-19
     `spike_p4.elf` sha256
     `be26a7e1334289dbf51a42fb9f9a6e33ae21bdc21150c2770696480ae251e6ec`.

## Results received so far
- **2026-12-30 — run 18** (`~/P4.log` 3,053 lines sha256 `0bcfbe83...c7ff`;
  `~/P4.heartbeat` 19 lines sha256 `e423cd12...d091`; guest ELF sha256
  `60678784...343d`):
  - CA line 6: NOT installed, source `stat_rc=-1 errno=13`, mode 0, size 0.
  - Lines 61-2594: 2,474 per-constructor logs; line 2595 summary
    `entries=2378 called=2378 skipped=0`; heartbeat shows constructor
    progress (HB 2..15) and then `entering JNI_OnLoad` (HB 16-17) and
    `step 6: GameActivity.initializeNativeCode` (HB 18-19).
  - Line 2918: `pthread side table full pool=rwlock used=256 capacity=256`.
  - Line 2961: DNS resolves `clientsettingscdn.roblox.com` to `23.42.255.60`.
  - Lines 2967-2982: fd 33 socket + TCP_NODELAY + SO_KEEPALIVE success;
    TCP_KEEPIDLE/INTVL/CNT fail ENOPROTOOPT (errno=92); no connect line.
  - Line 2987: `fetch flag exception: HttpError: InvalidUrl`; lines
    3027-3033 second attempt fd 31 with same pattern; line 3034-3036
    `InvalidUrl`, `nativeInitClientSettings -> 1`; line 3053 TaskScheduler
    fatal.
- **2026-12-30 — static analysis of run-18 guest**
  (`libroblox.so` sha256 `60678784...343d`):
  - `Curl_socket` at `0x20aa5f4`: TCP_NODELAY setsockopt (`0x20aa7fc`)
    unchecked; SO_KEEPALIVE (`0x20aa835`) checked and failure skips
    keepalive tuning; TCP_KEEPIDLE (`0x20aa871`), KEEPINTVL (`0x20aa899`),
    KEEPCNT (`0x20aa8c6`) unchecked; then fcntl nonblock helper `0x20ab3b8`
    called at `0x20aa9e0`, failure returns error `r12d=1` at `0x20aaa5b`
    before caller `singleipconnect` (`0x20aa36e`) reaches `connect@plt`
    (`0x20aa58e`).
  - Separate OpenSSL BIO socket path around `0x2856850` checks SO_KEEPALIVE
    (`0x28568af`) and TCP_NODELAY (`0x2856980`) before `connect@plt`
    (`0x2856a08`); both succeeded in run 18.
- Older run 17 and run 16 logs are summarized in
  `docs/handoff/33-phase4-run18-status.md` and
  `docs/handoff/32-phase4-run17-status.md`.

## Decisions made
- Map guest/Linux TCP keepalive option numbers 4/5/6 to PS4/FreeBSD kernel
  values 256/512/1024 rather than passing raw 4/5/6 or faking success.
  Evidence: OpenOrbis v0.5.4 `include/netinet/tcp.h` is Linux-shaped;
  FreeBSD `stable/9` `sys/netinet/tcp.h` matches PS4 kernel lineage;
  pinned orbis-compat tree has no `netinet/tcp.h`.  Rejected: disabling
  keepalive setsockopt calls or returning success without setting them.
- Never disable certificate verification.  CA EACCES is diagnosed with
  parent modes/ids and an independent `open()`; if the source is missing,
  the run still reports NOT installed loudly.
- Suppress one-log-line-per-constructor output; keep per-constructor
  breadcrumbs in `last_step.txt` (plus heartbeat/signal ring) so a crash
  still resolves an exact constructor index/offset without flooding/capping
  the log.
- Logging remains bounded safe metadata only; no payloads, cookies, tokens,
  raw headers, or diagnostics with secrets are emitted or committed.
- Do not alter HTTP/curl behavior until run-19 console evidence shows the
  exact failing call/errno around `InvalidUrl`.
- Keep locale/theme/display-metrics/`ANativeWindow` real behavior deferred
  until evidence; keep AVX2 gate open.

## Open questions and blockers
- Why was `/data/axiom/assets/ssl/cacert.pem` `EACCES` on console while
  the expected APK file exists locally with mode 0644?  Run-19 diagnostics
  (uid/gid, open, each parent mode/stat) should identify the cause.
- Where exactly does libcurl/OpenSSL abort between setsockopt and connect in
  run 18?  Run-19 per-call fcntl/ioctl/poll logs should reveal the failing
  call; static evidence points at the nonblock fcntl helper but is not yet
  console-observed.
- Which guest code leaks/exhausts the 256 rwlock side-table pool?
  `pool=rwlock` is now known from run 18; fix evidence still needed.
- Does the `InvalidUrl` failure persist once connect/TLS proceeds, and what
  raw curl/HTTP code produces it (curl 1/3 vs URL/method validation)?
- Does the missing Zstd dictionary affect behavior after flags/network
  proceeds, or is it only a client-settings cache warning?
- What real Surface/`ANativeWindow`/`AHardwareBuffer` behavior will be
  needed after flags/network progress?  Keep fake window until graphics
  phase; requirements remain in `docs/PHASE4-JNI.md`.
- AVX2 dispatch remains unproven; gate open.

## Next stage plan
1. Read run-19 `P4.log`, `P4.heartbeat`, `last_step.txt`; grep the new
   `fcntl`/`ioctl`/`poll` lines around `setsockopt`/`connect`, the full CA
   diagnostic line, and initializer start/summary lines.
2. Act only on the logged cause: if fcntl/ioctl fails, add failing-first
   host tests and fix the narrow translation; if CA EACCES persists, use
   the reported parent mode/uid/open errno to fix layout/permissions
   (never disable TLS); if keepalive succeeds and connect proceeds, follow
   the next observed network/HTTP failure.
3. Keep constructors quiet; verify `last_step.txt` updates per constructor
   without log flood.  Check whether rwlock exhaustion still occurs and act
   on logged evidence.  Commit each fix separately, run `make -C tests run`,
   push, verify CI green, archive handoff and report the next artifact/pkg.

## Console profile
- Hardware/firmware: jailbroken PS4 Slim (Belize), firmware 13.52 (user report).
- Exploit/loader: GoldHEN (user-reported version string "b19", UNVERIFIED
  exact string), semi-untethered browser exploit; homebrew installed as a
  `.pkg` from `/data/pkg` (FTP workflow); no payload/BinLoader.
- Test program: P4 harness `AXIS00005` (`IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`),
  writes only under `/data/axiom/`.
- Guest: Roblox Android APK **2.750.2046** x86_64 split; extracted
  `libroblox.so` sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`.
- CPU: AMD Jaguar (SSE4.2/AVX1/BMI1/F16C/MOVBE/POPCNT/LZCNT; no
  AVX2/BMI2/FMA3); ~5 GB usable app memory; offline-capable test console.
