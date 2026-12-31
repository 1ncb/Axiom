# HANDOFF

## Stage
Phase 4: run-21 non-blocking socket fix complete | status: **WAITING FOR CONSOLE RUN 22** (CI artifact ready)

## Summary
Run 21 (`~/P4.log`, 690 lines, sha256
`404a573c3c578ba1a4e642e099b0b6cd82024f90a554215ffb09beed8c529885`;
`~/P4.heartbeat`, 3 lines, sha256
`3f3bd062d5864beedf309bc686c00b17c329ca7b68003db569ee5667bea4a8b2`)
confirmed that the run-20 `F_SETFL` flag stripping was necessary but not
sufficient.  Console-observed facts:
- DNS still worked: `clientsettingscdn.roblox.com` resolved to
  `23.42.255.60` (lines 639/641 and 659/661).
- Both flag-fetch attempts created `net: socket domain=2 type=524289 proto=6
  result=33 errno=0` (`524289 = SOCK_NONBLOCK|SOCK_STREAM`, lines 644 and
  652), then failed `fcntl fd=33 cmd=4 arg=0x802 result=-1 errno=13`
  (`EACCES`, lines 651 and 660).  The log prints the guest `0x802`; the host
  call already received the stripped `fcntl_setfl_arg_to_host()` value, so
  this was a real PS4 kernel refusal, not the old access-mode bug.
- `F_GETFL` (`cmd=3`) returned `2` (no non-block bit) immediately after
  `socket(SOCK_NONBLOCK)` (lines 650 and 658), proving the kernel ignored the
  creation-time non-block flag.
- No `net: connect` line followed; Roblox reported
  `fetch flag exception: HttpError: InvalidUrl` (lines 665-668), then
  `P4 nativeInitClientSettings -> 1` (line 670).
- Keepalive options `4/5/6` still failed with `errno=92` (`ENOPROTOOPT`),
  kept as real failures (lines 647-649 and 655-657).
- The 1 ms poll loop emitted 83 `poll nfds=3 fd0=31 timeout=1 ...` lines
  (lines 556-642; 82 of them `result=0`), flooding the log.
- `gameActivity_onFlagsFailed` arrived on thread `36523272512`
  (lines 671/673/675) after `nativeInitClientSettings` returned; the
  `flags_failed()` guard was checked before that callback set the flag, so
  the harness still called `nativeSetAppPreviousExitReasons` (line 672),
  `nativePostClientSettingsLoadedInitialization3` (line 680), and hit
  `RBXCRASH: FatalRuntimeError (Can't initialize the TaskScheduler before
  flags have been loaded)` (line 689).
- CA assets are still not installed because
  `/data/axiom/assets/ssl` is uid 0 mode `0700` (line 6,
  `stat_rc=-1 errno=13`, `mode=0x000041c0`); the user must fix asset modes
  before run 22, otherwise TLS will continue to fail loudly.

Prior-art behavior read at the pinned commits (`ProsperoBlox` GPL-3.0,
`ps4-kit`/`orbis-compat` MIT): PS4 sockets reject `F_SETFL`, may reject
`FIONBIO`, and must be driven with per-fd shadow non-blocking state plus
`MSG_DONTWAIT` on every I/O.  Axiom reimplemented this independently (no
third-party code copied; recorded in `docs/PRIOR-ART.md`) in commit
`4c3a2c3`:
- `src/shims/net_shims.cpp`: per-fd socket table (4096 slots, mutex/cond),
  `nb_set_nonblock_fd()` tries host `F_SETFL` (stripped), then FreeBSD-shaped
  `FIONBIO=0x8004667e` (`AXIOM_ORBIS`), then records shadow state and logs
  `method=fcntl|fionbio|shadow` + fallback errno.  `F_GETFL` overlays the
  authoritative shadow bit.  `socket()`/`socketpair()`/`accept()`/`accept4()`
  register/apply state; `close()` forgets it.  `send`/`recv` are explicit shim
  symbols; send/recv/sendto/recvfrom/sendmsg/recvmsg/sendmmsg/recvmmsg and
  read/write on shadow sockets inject guest `MSG_DONTWAIT` (mapped to Orbis
  kernel `0x80`).  Non-blocking STREAM `connect` runs a background thread on a
  duplicated fd, returns guest `EINPROGRESS` (with `EALREADY`/`EISCONN` on
  repeats), stores the result for `getsockopt(SO_ERROR)`, and wakes `poll`.
  Bounded `hflags=0x...` is appended to I/O logs (existing prefixes kept).
- `src/shims/libc_shims.cpp`: `axiom_fcntl` `F_SETFL` uses the helper and logs
  `method`, `fcntl_errno`, `fallback_errno`; `F_GETFL` reports shadow state;
  `axiom_ioctl(FIONBIO)` uses the same helper; `read`/`write` route shadow
  sockets through `recv`/`send` with `MSG_DONTWAIT`; `axiom_poll` waits for
  background connect results to publish before reporting readiness and
  suppresses repeated identical no-event timeout polls after the first call,
  emitting `poll-timeout-summary ... suppressed=N total=M` every 32
  suppressed calls and when the poll signature changes.  Error/state-changing
  polls still log every call.
- `tests/Makefile`, `tests/shims_host_test.cpp`: host `-Wl,--wrap=fcntl` and
  `--wrap=ioctl` model console `EACCES` denials; tests cover
  `F_SETFL -> FIONBIO -> shadow`, `F_GETFL`, `ioctl(FIONBIO)`,
  `socket(SOCK_NONBLOCK)`, `socketpair(SOCK_NONBLOCK)`, `accept4`, fd reuse,
  `MSG_DONTWAIT` injection on send/recv with no payload leakage, background
  connect success/ECONNREFUSED via `poll` + `SO_ERROR`, and poll log
  throttling.
- `docs/PRIOR-ART.md`, `docs/STUB-AUDIT.md`: record the run-21 evidence,
  pins/licenses, `FIONBIO=0x8004667e` and `MSG_DONTWAIT=0x80` evidence, and
  that no source was copied.

## Repo state
- GitHub account/repo: `1ncb/Axiom`, branch `main`.
- Code commit pushed: `4c3a2c3d5eb1d9177450dead0448540a47b728f3`
  (`Fix PS4 non-blocking sockets with shadow state and async connect`).
- CI run `52931892968` on `4c3a2c3` is **GREEN**: `build`, `s3-tls`,
  `s1v-vulkan` all succeeded.
  Link: https://github.com/1ncb/Axiom/actions/runs/52931892968
- Toolchain: OpenOrbis PS4 Toolchain v0.5.4 (local
  `/data/data/com.termux/files/home/ps4tc/OpenOrbis/PS4Toolchain`).
- Local host tests: `make -C tests run` all PASS on Termux aarch64 (`shims`
  PASS with `coverage: 505/505`; `fake_jni_host_test` PASS unimplemented=0;
  `loader_host_test`, `asset_layout_host_test`, `signal_guard_host_test`,
  `log_host_test` PASS).  Local Orbis compile/link of `spike_p4.elf`
  succeeded; Termux cannot run the Linux `create-fself`/`PkgTool.Core`, CI
  does.
- Untracked local files intentionally not committed: `P4.heartbeat`,
  `ci-artifacts/`, `tools/__pycache__/`.  Never commit raw logs, artifacts,
  guest binaries, cookies, tokens, or diagnostics with secrets.

## Final CI/artifact for run 22
- Code CI run `52931892968` on `4c3a2c3` is green (see above).
- Downloaded artifact `Axiom` id **`18316316686`**, 24,956,006 bytes, at
  `/data/data/com.termux/files/usr/tmp/opencode/run22-ci-4c3a2c3`.
- Run-22 P4 package (install this exact one):
  `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
  **`0e23e548166db297db0cecbeaa2ad8dcb0a97aa00b65b34812b0495f35f6f04b`**.
- Run-22 `build/eboot.bin`: 1,004,432 bytes, sha256
  `ca37ec8ed9454b5b37e210ede927418b4d77882639cc4886ebb818924cc69b09`.
- Run-22 `spikes/P4/build/obj/spike_p4.elf` (exact symbolization ELF, at
  `.../run22-ci-4c3a2c3/Axiom/spikes/P4/build/obj/spike_p4.elf`), 1,362,088
  bytes, sha256
  **`9856f9a544ca21636cf3bc5d5254ddc3dda8a8c3d03ccd5da3a39817716a9e20`**.
- Other packages in the artifact:
  `IV0000-AXIM00001_00-AXIOMPS400000000.pkg` sha256
  `0e05a2d6e81fae85c35db2c25aadaba3f7a93d353254c64f88cf22641e23b47e`;
  `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
  `14433528a46388814c56bf7e9d085512253a495a9a932732b5f71e060c9d5747`;
  `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
  `40cd46ed6c3e371eda872197cf88c7bc0f4845e792c453ff4eb33b315ab7bb40`.
- Other artifacts from this run: `Axiom-S3` id `18315094109` (6,392,099
  bytes), `Axiom-S1v` id `18315457611` (59,531,691 bytes) (not needed for
  run 22).
- Do not reuse the run-20 package (`5ea7ba4d...`).

## Files created or changed (commit `4c3a2c3`)
- `src/shims/internal.h`: shared non-blocking/async-connect declarations and
  poll pending/wait helpers.
- `src/shims/net_shims.cpp`: per-fd non-blocking table, `F_SETFL` ->
  `FIONBIO` -> shadow helper, async STREAM connect/poll/SO_ERROR state,
  `MSG_DONTWAIT` injection, explicit `send`/`recv` symbols, bounded
  `hflags` logging.
- `src/shims/libc_shims.cpp`: `fcntl`/`ioctl(FIONBIO)` integration, shadow
  read/write, poll result wait and no-event timeout log throttling.
- `tests/Makefile`: `-Wl,--wrap=fcntl -Wl,--wrap=ioctl` for host tests.
- `tests/shims_host_test.cpp`: console-refusal wrappers and regression tests
  for the new non-blocking, async-connect, and poll-log behavior.
- `docs/PRIOR-ART.md`, `docs/STUB-AUDIT.md`: run-21 evidence and new
  behavior documented.
- `docs/handoff/35-phase4-run20-status.md`: archived previous handoff.
- `HANDOFF.md`: this run-21 findings / run-22 handoff.

## Verified vs unverified
| Item | Status (VERIFIED / UNVERIFIED / ASSUMED) | Evidence or how to verify |
| --- | --- | --- |
| Run-21 log/heartbeat files | **VERIFIED** | `~/P4.log` 690 lines sha256 `404a573c...`; `~/P4.heartbeat` 3 lines sha256 `3f3bd062...`. Repo-root `P4.log`/`P4.heartbeat` are older and were not used. |
| Run-21 guest binary | **ASSUMED unchanged from run-19** | Run-21 log reports the same APK split / guest bring-up (`APK 2.750.2046 x86_64 split`); no new guest hash line in the log. Run-19 verified guest ELF sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`. |
| Run-21 DNS | **VERIFIED (console)** | Lines 639/641 and 659/661: `clientsettingscdn.roblox.com` -> `23.42.255.60`, `result=0`. |
| Run-21 socket/F_SETFL failure | **VERIFIED (console)** | Lines 644-660: `socket(SOCK_NONBLOCK|SOCK_STREAM)` succeeds (fd 33) but `F_GETFL` returns 2 and `F_SETFL 0x802` returns `-1 errno=13` on both attempts; no `net: connect`. |
| Run-21 InvalidUrl / flags failure | **VERIFIED (console)** | Lines 665-670: `HttpError: InvalidUrl`, `P4 nativeInitClientSettings -> 1`; lines 671-689 show flag-failure callback, post-settings calls, and TaskScheduler fatal. |
| Run-21 CA source mode | **VERIFIED (console)** | Line 6: `/data/axiom/assets/ssl mode=0x000041c0 uid=0 gid=0`; uid=1 cannot stat/open the CA source. Still requires user fix or `tools/stage_assets.sh` upload. |
| Non-blocking socket helper/fallback | **Host-tested; console UNVERIFIED** | `4c3a2c3`; host tests with wrapped `fcntl`/`ioctl` prove `method=fionbio` then `method=shadow`, `F_GETFL`, `MSG_DONTWAIT` injection, and async connect/EINPROGRESS/SO_ERROR. Run 22 log must show `fcntl ... cmd=4 ... result=0 errno=0 method=...` and either `method=fionbio` (kernel accepted FreeBSD `FIONBIO`) or `method=shadow` (kernel refused both; `hflags` should carry `0x80` on send/recv). |
| Async connect / SO_ERROR | **Host-tested; console UNVERIFIED** | `4c3a2c3`; run 22 should show `net: connect ... result=-1 errno=115 method=background`, `net: connect-bg ...`, then `net: getsockopt ... opt=4 ... so_error=...` plus a `poll` no longer flooded. |
| Poll timeout throttling | **Host-tested; console UNVERIFIED** | `4c3a2c3`; run 22 1 ms poll loop should show the first line, `poll-timeout-summary ... suppressed=32 total=...` periodically, and error/state-changing lines; not 80+ identical lines. |
| Keepalive ABI mapping | **VERIFIED mapping; console still rejects** | Lines 647-649/655-657: mapped TCP options 4/5/6 still return guest `ENOPROTOOPT=92`; Axiom preserves real failure. |
| TLS verification policy | **VERIFIED (code policy)** | No certificate bypass; CA install still fails loudly while source is mode 0700. |
| Flag-failure guard race | **OBSERVED in run 21; UNFIXED** | The main thread checked `flags_failed()` before the callback on thread `36523272512` set it, so TaskScheduler still fataled.  The non-blocking fix should prevent this particular flag failure; the race remains if flags fail for another reason and must be revisited only if run 22 still shows it. |
| HttpError: InvalidUrl disappears | **UNVERIFIED pending run 22** | Host tests prove the shim no longer fails F_SETFL; only the console run can prove flags/TLS/HTTP progress. |

## What the user must do next
1. **Fix console CA source permissions before run 22** (still required from
   run 21): `/data/axiom/assets/ssl` is uid 0 mode 0700, unreadable by P4
   uid 1.  Either as a root-capable console shell/FTP:
   `chmod 755 /data/axiom/assets/ssl && chmod 644 /data/axiom/assets/ssl/cacert.pem`
   or stage on Termux:
   `tools/stage_assets.sh ~/axiom_apk/base/assets /data/data/com.termux/files/usr/tmp/opencode/axiom-assets-stage /data/data/com.termux/files/usr/tmp/opencode/axiom-assets.tar`
   then upload/extract so the directory is `0755` and `cacert.pem` is
   `0644`.  Verify modes before launching.
2. Install the run-22 package from artifact `Axiom` id **`18316316686`**:
   `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes,
   sha256 `0e23e548166db297db0cecbeaa2ad8dcb0a97aa00b65b34812b0495f35f6f04b`).
   Do not reuse the run-20 package (`5ea7ba4d...`).
3. Run P4 (run 22) and wait ~30 s if it looks stuck.
4. Send back, from `/data/axiom/logs/`:
   - `P4.log`
   - `P4.heartbeat`
   - `last_step.txt` (if present / if a crash occurs during constructors)
   Name retry files and which run produced them; state whether the console
   closed normally, froze, or showed a CE error.  The pkg/eboot/elf are build
   artifacts, not files to send back.
5. In the run-22 log check:
   - `P4 TLS CA bundle:` should say `installed` after the asset-mode fix; if
     not, the chmod hint identifies the exact source path.
   - The socket/`fcntl` sequence: `fcntl fd=... cmd=4 arg=0x802` should now
     return `result=0 errno=0 method=fionbio` or `method=shadow` (with
     `fcntl_errno=13`); `F_GETFL` should include `0x800`/`2048` nonblock.
   - `net: connect` should appear with `method=background` and guest
     `EINPROGRESS=115` for nonblocking STREAM sockets; then
     `net: connect-bg ... result=0` and `getsockopt ... opt=4 ... so_error=0`
     (or a real guest errno if the network fails).
   - With `method=shadow`, send/recv logs should show `hflags=0x80` on
     nonblocking sockets; with `method=fionbio`, the kernel flag is used.
   - Poll output should be bounded: first timeout line plus periodic
     `poll-timeout-summary nfds=... suppressed=32 total=...`, not hundreds of
     identical 1 ms result=0 lines.
   - If flags still fail, report the `gameActivity_onFlagsFailed` and
     post-settings/TaskScheduler lines; keepalive `opt=4/5/6 errno=92` is
     still an expected real failure, and `HttpError` should no longer be
     `InvalidUrl` if connect/TLS proceed.
