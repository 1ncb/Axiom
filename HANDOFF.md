# HANDOFF

## Stage
Phase 4: run-19 network/TLS/flag-failure fixes complete | status: **WAITING FOR CONSOLE RUN 20** (CI artifact ready)

## Summary
Run 19 (`~/P4.log`, 668 lines) exposed the concrete reason `net: connect`
never ran: after both socket setups, libcurl called
`fcntl(fd, F_SETFL=4, 0x802)` (`O_RDWR|O_NONBLOCK`).  Axiom passed the
access-mode bit through to the PS4/FreeBSD kernel, which rejected it with
`EACCES` (`errno=13`), and libcurl aborted before `connect`.  The log also
confirmed:
- CA source failure was a permissions problem:
  `/data/axiom/assets/ssl mode=0x000041c0 uid=0 gid=0` (0700 root-owned,
  untraversable by uid=1), not a missing certificate body.
- Mapped TCP keepalive options `256/512/1024` were still rejected by the PS4
  kernel with `ENOPROTOOPT` (`errno=92`); this must stay a real logged failure.
- `pthread side table full pool=rwlock used=256 capacity=256` (line 469).
- After `gameActivity_onFlagsFailed()`, the harness still called
  `nativeSetAppPreviousExitReasons` and
  `nativePostClientSettingsLoadedInitialization3`, producing the
  TaskScheduler fatal.

Three focused fixes are ready for run 20:
- `4589166` strips access-mode and non-settable open flags from `F_SETFL`
  before translating (`fcntl_setfl_arg_to_host`); host tests cover exact
  `0x802`.
- `00d9bd0` normalizes CA destination dirs/bundle to `0755`/`0644` regardless
  of umask, prefixes an actionable `chmod` fix hint to the CA EACCES
  diagnostic, and adds `tools/stage_assets.sh` for staging uid=1-readable
  asset trees from Termux's `0700` source tree.
- `3f65566` tracks `flags_failed()` in fake JNI and makes the harness log a
  clear FAIL result and exit cleanly before post-settings initialization /
  TaskScheduler when flags failed; enlarges the rwlock side table from 256 to
  1024 slots.

The previous handoff was archived as
`docs/handoff/34-phase4-run19-status.md` (run-18 state and run-19 package
instructions).  Run 20 must use the new package below.

## Repo state
- GitHub account/repo: `1ncb/Axiom`, branch `main`.
- Code commits pushed: `4589166` (F_SETFL), `00d9bd0` (asset/CA
  permissions), `3f65566` (flag failure guard + rwlock capacity).
  Handoff/docs commit follows on top.
- Latest code CI run `52922892161` on
  `3f65566c29508a89a9eec65e435bf7321619545b` is **GREEN**:
  `build`, `s3-tls`, `s1v-vulkan` all succeeded.
  Link: https://github.com/1ncb/Axiom/actions/runs/52922892161
- Toolchain: OpenOrbis PS4 Toolchain v0.5.4 (local
  `/data/data/com.termux/files/home/ps4tc/OpenOrbis/PS4Toolchain`).
- Local host tests: `make -C tests run` all PASS on Termux aarch64 (`shims`
  PASS (`coverage: 505/505`), `fake_jni_host_test` PASS unimplemented=0,
  `loader_host_test`, `asset_layout_host_test`, `log_host_test` PASS);
  Orbis compile/link of `spike_p4.elf` succeeded locally (Termux cannot run
  Linux x86_64 PkgTool/create-fself; CI does).
- Untracked local files intentionally not committed: `P4.heartbeat`,
  `ci-artifacts/`, `tools/__pycache__/`.  Never commit raw logs, artifacts,
  guest binaries, cookies, tokens, or diagnostics with secrets.

## Final CI/artifact for run 20
- Code CI run `52922892161` on `3f65566` is green (see above).
- Downloaded artifact `Axiom` id **`18311707807`**, 24,945,041 bytes, at
  `/data/data/com.termux/files/usr/tmp/opencode/run20-ci-3f65566`.
- Run-20 P4 package (install this exact one):
  `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
  **`5ea7ba4dda32f0d2a750b72f2c77a7f03538c3f4acadbb0f4e90604b0117acd7`**.
- Run-20 `build/eboot.bin`: 987,920 bytes, sha256
  `bc10947eed213220a91e056b231d6211b9efad0851045ba179e7b9caee452630`.
- Run-20 `spikes/P4/build/obj/spike_p4.elf` (exact symbolization ELF, at
  `.../run20-ci-3f65566/spikes/P4/build/obj/spike_p4.elf`), 1,342,728 bytes,
  sha256 **`d26c0573b8442b4eca6300455b89480bcc4cc712a6ec00f67affc8785620bbc1`**.
- Other packages in the artifact:
  `IV0000-AXIM00001_00-AXIOMPS400000000.pkg` sha256
  `bf91feb0cddffe98e71375171ff31682c0a3253cabf881d0d84b15725dbe7e35`;
  `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
  `d82f81faa48e6db6ac90a351c8996aa83e493f1aafcffca46c0e034d3876f6c4`;
  `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
  `187cac4693184a7a8b4b35a663cfbf00a67ae1256c473db9e8e1f4f3a2fdc1fa`.
- Other artifacts from this run: `Axiom-S3` id `18312402069` (6,392,098
  bytes), `Axiom-S1v` id `18312231890` (59,531,687 bytes) (not needed for
  run 20).
- Do not reuse run-19 package `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`
  sha256 `3d65fc3ce3fd7163a680acac7d55f7e4473e005f37427b5c3d627434697bbe45`.

## Files created or changed
- `src/shims/bionic_abi.cpp`, `src/shims/internal.h`: added
  `fcntl_setfl_arg_to_host()` stripping access mode and non-settable open
  flags, keeping only settable status flags before translating `F_SETFL`.
- `src/shims/libc_shims.cpp`: `axiom_fcntl` uses the helper for `F_SETFL`.
- `src/asset_layout.h`: create/chmod destination dirs `0755`, `fchmod` copied
  CA bundle `0644`, and put an actionable `chmod 755 ...; chmod 644 ...`
  hint before the parent-mode list so it survives the 512-byte diagnostic
  truncation.
- `tools/stage_assets.sh`: copies extracted assets to a staging dir,
  normalizes dirs `0755` and files `0644`, verifies CA modes, and can emit a
  tar archive; rejects staging inside source.
- `README.md`: documents uid=1 asset readability (`0755` dirs, `0644` files)
  and the staging script.
- `src/android/fake_jni.h`, `src/android/fake_jni.cpp`: atomic
  `flags_failed()` state set by `gameActivity_onFlagsFailed()`.
- `spikes/P4/spike_p4.cpp`: after `nativeInitClientSettings`, if flags
  failed, logs clear FAIL result, skips
  `nativeSetAppPreviousExitReasons`/`nativePostClientSettingsLoadedInitialization3`
  and shuts down cleanly.
- `src/shims/pthread_shims.cpp`: rwlock side-table capacity 256 -> 1024
  (matching mutex pool) with existing bounded overflow diagnostic.
- `tests/shims_host_test.cpp`: tests exact run-19 `F_SETFL 0x802`, helper
  stripping, integration behavior, and rwlock 1024/sem 256 pool capacities.
- `tests/asset_layout_host_test.cpp`: tests under `umask(0077)` that
  `files`, `files/exe`, `files/exe/ssl` are `0755`, destination
  `cacert.pem` is `0644`, and diagnostic contains chmod hint.
- `tests/fake_jni_host_test.cpp`: tests `flags_failed()` false after
  `onFlagsLoaded` and true after `onFlagsFailed`.
- `docs/PRIOR-ART.md`, `docs/STUB-AUDIT.md`, `docs/PHASE4-JNI.md`: record
  run-19 console findings, fcntl stripping, keepalive real failure, CA
  mode/staging, and rwlock capacity.
- `docs/handoff/34-phase4-run19-status.md`: archived previous handoff.
- `HANDOFF.md`: this run-19 findings/run-20 handoff.

## Verified vs unverified
| Item | Status (VERIFIED / UNVERIFIED / ASSUMED) | Evidence or how to verify |
| --- | --- | --- |
| Run-19 source files | **VERIFIED** | `~/P4.log` 668 lines sha256 `d0f67cfbc4a9c7d507f21cfee3196af7069736209aebc1d85cb2e073ed7c6215`; `~/P4.heartbeat` 8 lines sha256 `70c201d288a6fdc1fe330533abd11c5a86a8807a6937147d0773486862af78e5`. Repo-root `P4.log`/`P4.heartbeat` are stale and were not used. |
| Run-19 guest ELF | **VERIFIED** | `libroblox.so` sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`, matches expected run-19 guest. |
| Run-19 CA source mode | **VERIFIED (console)** | Line 6: source `stat_rc=-1 errno=13`, uid=1/euid=1/gid=1/egid=1, `open_rc=-1 open_errno=13`, parents include `/data/axiom/assets mode=0x000041ff uid=0 gid=0` and `/data/axiom/assets/ssl mode=0x000041c0 uid=0 gid=0`. |
| Run-19 socket setup | **VERIFIED (console)** | Lines 624-639: fd 31 created twice; `TCP_NODELAY`/`SO_KEEPALIVE` succeeded; keepalive 4/5/6 failed `errno=92`; `fcntl cmd=3 result=2`; `fcntl cmd=4 arg=0x802 result=-1 errno=13`. |
| Run-19 `connect` ran | **FALSE / NOT OBSERVED** | No `net: connect` line in run 19.  Both attempts aborted right after failing `F_SETFL`. |
| F_SETFL stripping fix | **Host-tested; console UNVERIFIED** | `4589166`; host tests cover `0x802` and helper stripping.  Run-20 log must show `fcntl fd=... cmd=4 ... result=0 errno=0` and then `net: connect`. |
| Keepalive ABI mapping | **VERIFIED locally (headers/host test); console mapping still rejects** | Mapped values 256/512/1024 were used in run 19 but PS4 returned `ENOPROTOOPT` (`errno=92`).  Axiom preserves the real failure; do not fake success. |
| CA destination permissions | **Host-tested; console UNVERIFIED** | `00d9bd0`; host test under `umask 077` verifies `0755` dirs/`0644` file and chmod hint.  Run 20 log should show `installed` only after source access is fixed. |
| Console CA source access | **FAILED in run 19; requires user fix** | Source is uid 0 mode 0700; runtime runs uid 1 and cannot chmod it.  User must fix modes or stage/re-upload with `tools/stage_assets.sh`. |
| Run-19 rwlock pool full | **VERIFIED (console)** | Line 469: `pthread side table full pool=rwlock used=256 capacity=256`.  Capacity now 1024 (`3f65566`); which guest code allocates so many rwlocks remains unproven. |
| Run-19 flag failure handling | **VERIFIED (console)** | Lines 648-668: `P4 nativeInitClientSettings -> 1`, `gameActivity_onFlagsFailed`, then harness still ran both post-settings calls and hit TaskScheduler `FatalRuntimeError`. |
| Flag-failure guard | **Host-tested; console UNVERIFIED** | `3f65566`; fake-JNI host test checks `flags_failed()` transitions.  If flags fail in run 20, log should show abort/FAIL without TaskScheduler fatal. |
| `InvalidUrl` root cause | **Inference from console + static; console UNVERIFIED pending run 20** | Run 19 proves both socket attempts failed `F_SETFL` before connect; static analysis showed curl maps setup failures to `InvalidUrl`.  Whether HTTP/TLS succeeds once nonblocking works is run-20 evidence. |
| TLS verification remains enabled | **VERIFIED (code policy)** | No certificate-check bypass added; `install_ca_bundle` fails loudly if source cannot be read. |
| Zstd dictionary warnings | **UNVERIFIED / unchanged** | Still absent in runs 18-19; wait for run-20 log. |
| Locale/theme/display-metrics/InitParams shims | **UNIMPLEMENTED; no evidence they block this stage** | Startup continued into `nativeInitClientSettings`; keep deferred. |
| AVX2 dispatch gate | **UNVERIFIED — gate open** | `docs/S4-avx2-dispatch-20261223.md`. |

## What the user must do next
1. **Fix console source asset permissions before run 20.**  The existing
   `/data/axiom/assets/ssl` is uid 0 mode 0700 while P4 runs as uid 1, so
   runtime cannot read or chmod it.  Either:
   - as a root-capable console shell/FTP session, run:
     `chmod 755 /data/axiom/assets/ssl && chmod 644 /data/axiom/assets/ssl/cacert.pem`
     (parent `/data/axiom/assets` is already mode 0777 in run 19); or
   - on Termux stage the assets first:
     `tools/stage_assets.sh ~/axiom_apk/base/assets /data/data/com.termux/files/usr/tmp/opencode/axiom-assets-stage /data/data/com.termux/files/usr/tmp/opencode/axiom-assets.tar`
     then upload/extract so `/data/axiom/assets/ssl` is `0755` and
     `cacert.pem` is `0644`.
   Verify the intended modes (`0755` directory, `0644` file) before launching.
2. Install the run-20 package from artifact `Axiom` id **`18311707807`**:
   `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes,
   sha256 `5ea7ba4dda32f0d2a750b72f2c77a7f03538c3f4acadbb0f4e90604b0117acd7`).
   Do not reuse the run-19 package (`3d65fc3c...`).
3. Run P4 (run 20) and wait ~30 s if it looks stuck.
4. Send back, from `/data/axiom/logs/`:
   - `P4.log`
   - `P4.heartbeat`
   - `last_step.txt` (carries the last step/constructor index/offset if a
     crash happens during constructors)
   Name any retry files and which run produced them; state whether the
   console closed normally, froze, or showed a CE error.  The pkg/eboot/elf
   are build artifacts, not files to send back.
5. In the run-20 log check:
   - `P4 TLS CA bundle:` line: should be `installed` after the source
     permission fix; if not, the new `fix=chmod 755 ...; chmod 644 ...` hint
     identifies the exact source path.
   - The socket/`fcntl` sequence: `F_SETFL` (`cmd=4`) must now return `0`;
     look for `net: connect` and subsequent TLS/send/recv/curl behavior.
     Keepalive `opt=4/5/6 errno=92` may still appear as a real failure; that
     is expected and must not be faked.
   - Whether `HttpError: InvalidUrl` disappears once connection setup
     proceeds.
   - If flags still fail: the harness should log the
     `gameActivity_onFlagsFailed observed ... skipping ... FAIL` result and
     stop cleanly without the TaskScheduler fatal.
   - Whether `pthread side table full pool=rwlock ... capacity=1024` appears
     (old 256-capacity line should be gone).
   - Crash symbolization must use run-20 `spike_p4.elf` sha256
     `d26c0573b8442b4eca6300455b89480bcc4cc712a6ec00f67affc8785620bbc1`.

## Results received so far
- **2026-12-30 — run 19** (`~/P4.log` 668 lines sha256 `d0f67cfb...6215`;
  `~/P4.heartbeat` 8 lines sha256 `70c201d2...78e5`; guest ELF sha256
  `60678784...343d`):
  - Line 6: CA NOT installed; source `stat_rc=-1 errno=13`, uid/euid/gid/egid=1,
    `open_rc=-1 open_errno=13`; `/data/axiom/assets/ssl mode=0x000041c0
    uid=0 gid=0` (0700 root-owned).
  - Lines 62-83: quiet constructor logging works: one start line, one summary
    `entries=2378 called=2378 skipped=0`, no per-constructor flood.
  - Line 469: `pthread side table full pool=rwlock used=256 capacity=256`.
  - Lines 619-639: two DNS resolutions / two socket attempts (fd 31);
    `TCP_NODELAY` and `SO_KEEPALIVE` succeeded; keepalive 4/5/6 returned
    `errno=92`; `fcntl cmd=3 result=2`; `fcntl cmd=4 arg=0x802 result=-1
    errno=13`; no `net: connect`.
  - Lines 642-668: `HttpError: InvalidUrl`, `nativeInitClientSettings -> 1`,
    `gameActivity_onFlagsFailed`, then post-settings calls and
    `RBXCRASH: FatalRuntimeError (Can't initialize the TaskScheduler before
    flags have been loaded)`.
- **2026-12-30 — run 18** and earlier runs are summarized in
  `docs/handoff/33-phase4-run18-status.md` and
  `docs/handoff/34-phase4-run19-status.md`.

## Decisions made
- Strip access mode and non-settable open flags from `F_SETFL` before
  translating; do not change global open-flag translation, because only
  `F_SETFL` has the "status flags only" kernel contract.
- Preserve real keepalive `ENOPROTOOPT` failure after ABI mapping; do not fake
  success or return success without setting socket options.
- Fix destination CA modes explicitly and provide deterministic staging for
  source assets; keep source permission diagnostics and chmod hint because
  runtime uid 1 cannot repair uid 0 source ownership/modes.
- Never disable TLS certificate verification; CA missing/unreadable must fail
  loudly.
- Stop the harness immediately after `nativeInitClientSettings` if
  `gameActivity_onFlagsFailed()` fired; log a clear FAIL result and shut down
  cleanly instead of entering post-settings/TaskScheduler.
- Increase rwlock side-table capacity to 1024 (same as mutex pool) after run
  19 exhausted 256; keep bounded overflow behavior and diagnostic.
- Keep locale/theme/display-metrics/`ANativeWindow` real behavior deferred
  until evidence; keep AVX2 gate open.

## Open questions and blockers
- Will stripping access mode from `F_SETFL` let `net: connect` and TLS
  proceed in run 20, and does `HttpError: InvalidUrl` disappear?
- Which guest code allocates more than 256 long-lived rwlocks?  Capacity is
  raised to 1024, but exact owner/leak remains unproven.
- Does the user's console source permission fix make `P4 TLS CA bundle:
  installed` appear and allow the curl CAINFO path to work?
- Does the `F_SETFL` fix allow the HTTP request to reach a server, and what
  does the next TLS/HTTP layer log if it still fails?
- Zstd dictionary and remaining deferred Android/JNI/GLES shims are still
  unverified/out of scope until run-20 evidence shows what blocks next.
