# HANDOFF

## Stage
Phase 4: run-22 TLS observability + CA permission/exit fixes complete | status: **WAITING FOR CONSOLE RUN 23** (CI artifact ready)

## Summary
Run 22 (`/storage/emulated/0/Axiom Logs File/P4.log`, 802 lines, sha256
`4b3edbe8df72f1f938fc7de7e32d87d167d2d17bcb8979b6670ca319ee4170f6`;
`/storage/emulated/0/Axiom Logs File/P4.heartbeat`, sha256
`41e97d92a3878105391622221bce4acd0fae80a774216d6239cb5724cf9c7622`)
got past startup, DNS, sockets, non-blocking setup, and TCP connect, then
failed inside TLS with `HttpError: SslConnectFail`.  It also crashed after
the probe result with a SIGSEGV at `0xb0`.

The old handoff is archived at `docs/handoff/36-phase4-run21-status.md`.

### Console-observed facts from run 22
- CA bundle installed: line 6, `P4 TLS CA bundle: installed
  /data/axiom/assets/ssl/cacert.pem ->
  /data/axiom/files/exe/ssl/cacert.pem`.  (The manual chmod from run 21 is no
  longer required for this run; Axiom still repairs modes when possible.)
- DNS succeeded: line 532, `dns: clientsettingscdn.roblox.com
  stage=sce-resolver address=143.204.4.63 result=0 errno=0`; line 535,
  `net: getaddrinfo ... service=443 result=0 errno=0`.
- Non-blocking setup now works through the shadow path: lines 540/565 create
  sockets 33/34 with `type=524289`; lines 552/554 and 571/572 show
  `fcntl fd=33 cmd=3 arg=0x0 result=2 errno=0 method=socket-state` and
  `fcntl fd=33 cmd=4 arg=0x802 result=0 errno=0 method=shadow
  fcntl_errno=13 fallback_errno=13` (same for fd 34).
- TCP connect succeeded synchronously on both sockets: lines 556/573,
  `net: connect fd=33|34 addr=v4=143.204.4.63:443 result=0 errno=0
  method=sync`; `getsockopt ... so_error=0` at lines 559/576.
- Both connections sent 1539-byte TLS ClientHello records: lines 561/578,
  `net: sendto fd=33|34 len=1539 flags=16384 addr=none result=1539 errno=0
  hflags=0x20080`.
- Each connection later received exactly 5 bytes followed by 2 bytes:
  lines 596-597 `recvfrom fd=33 len=5 ... result=5` then `len=2 ...
  result=2`, and lines 740-741 the same for fd 34.  This is the shape of a
  TLS record header (5 bytes) plus 2 payload bytes, consistent with a TLS
  alert; the payload bytes were not logged by the run-22 build.
- Both fetches then reported `HttpError: SslConnectFail`: lines 603 and
  743-744; `P4 nativeInitClientSettings -> 1` at line 745; step 8 aborted at
  line 746 and the probe printed `AXIOM RESULT: P4 / FAIL` with
  `flags_failed=yes` (lines 748-756).
- Post-result SIGSEGV: lines 757-764, `SIGNAL: caught SIGSEGV tag=P4`,
  `fault address=0xb0`, `rip=0x209847bb3 (libroblox.so+0x2053bb3)`,
  `rax=0x0 rdi=0x0`.  The process was already seeing a depth-limited stack
  window (`frames skipped: no stack window`), and the crash occurred after
  `P4 main: stopped after step 8`.
- Keepalive options `level=6 opt=4/5/6` still failed with guest `errno=92`
  (`ENOPROTOOPT`) at lines 546-550 and 568-570, preserved as real failures.
- The 1 ms recv/poll loop still emitted many `recvfrom fd=34 len=5 ...
  result=-1 errno=11` lines, with periodic `poll-timeout-summary` lines
  (e.g. lines 675, 708, 738); this is log noise, not the TLS failure.

### Task 1: TLS / entropy observability (commit `0447f7c`)
- `src/shims/net_shims.cpp`: added a per-fd, per-direction bounded TLS record
  parser hooked into socket send/recv paths (`send`, `sendto`, `recv`,
  `recvfrom`, `sendmsg`, `recvmsg`, `sendmmsg`, `recvmmsg`) and `write`/
  `read`/`writev` in `src/shims/libc_shims.cpp`.
  - Logs each TLS record header in both directions: `tls: fd=... dir=c2s|s2c
    type=N(name) version=0x0303 len=...` up to 128 records per direction,
    then one `headers suppressed` line.
  - Decodes alert payload bytes as
    `tls: fd=... dir=... alert level=N(name) description=N(name)
    raw=0xLLLL 0xDDDD` even when the 5-byte header and 2-byte body arrive in
    separate reads.
  - Hex-dumps only the first ClientHello payload, capped at 2048 bytes and
    32 bytes per line (`tls: fd=... hello+NNNN ...`), plus `hello begin` and
    `hello summary version=... random=... sni=... record_len=... parsed=...`.
  - Never dumps application data, subsequent handshake payloads, or records
    after the first ClientHello.  Non-TLS streams are disabled on the first
    bad byte; non-`SOCK_STREAM` sockets are ignored so datagrams cannot be
    misread as TLS.
- `src/shims/libc_shims.cpp`: `axiom_getentropy` logs one bounded line naming
  the source (`/dev/urandom` or deterministic fallback) and status without
  any secret bytes; `arc4random_buf` now fills buffers larger than the
  256-byte getentropy limit in legal chunks.
- `tests/shims_host_test.cpp`: covers ClientHello header/hex/summary, exact
  sent bytes, `writev` second handshake without re-dump, split 5+2 alert
  decoding, stream-only filtering (UDP ignored), no application-data dump,
  and >256-byte arc4random_buf entropy.

### Task 2: permissions and post-result SIGSEGV (commit `187350c`)
- `src/asset_layout.h` now attempts to repair uploaded CA source/parent
  permissions (`ensure_ca_source_modes`) and existing destination directory
  modes before failing; if source access still fails with `EACCES`/`errno=13`
  the error includes one standalone `chmod` command via
  `format_ca_fix_command`.
- `spikes/P4/spike_p4.cpp` logs a single clear
  `P4 CA PERMISSION FIX (one-time console command): ...` line when permission
  denial remains, and logs startup time
  (`P4 time: epoch=... utc=... monotonic=...`) so TLS time inputs are visible
  in run 23.
- Static conclusion for the SIGSEGV: the guest binary used for analysis is
  `libroblox.so` sha256
  `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`.
  At `libroblox.so+0x2053bb3`, the instruction is `call qword ptr [rax+0xb0]`
  with `rax=0` at the fault; `+0x2053b18` is the nearby function-pointer/
  vtable slot setup.  The fault occurs after the probe result when host exit
  runs guest `__cxa_atexit` destructors against partially initialized guest
  state after `nativeInitClientSettings -> 1`.
- `finish_probe()` in `spikes/P4/spike_p4.cpp` flushes/closes the log and
  calls `_exit(0)` on all probe exit paths so guest destructors do not run
  after the result is recorded.
- `tests/asset_layout_host_test.cpp` covers helper formatting, source mode
  repair, destination directory mode repair, and unrepairable errors.

### Static / policy facts
- TLS certificate verification remains enabled; no verification bypass or
  fake success was added.  CA install still fails loudly on real errors.
- New TLS logs are bounded (`detail::logf` 512-byte cap, 32-byte hex lines,
  128 headers/direction, 2048-byte ClientHello cap) and never log cookies,
  tokens, raw/application payloads, or control characters.
- Host tests for the new code pass; the new TLS/alert/permission/exit
  behavior is still console-UNVERIFIED until run 23.

## Repo state
- GitHub account/repo: `1ncb/Axiom`, branch `main`.
- Current code commits:
  - `0447f7cf21c2a8a6fc5c6529fd481c46d38805ab` — `shims: log TLS records
    and alerts with bounded ClientHello dump`
  - `187350cae4a7f08bae05be0b31f61ba8122ed016` — `P4: self-heal CA
    permissions and skip guest atexit on probe exit`
- Previous code commit before this work: `63a4d42` (handoff run 21).
- Local toolchain: OpenOrbis PS4 Toolchain v0.5.4 at
  `/data/data/com.termux/files/home/ps4tc/OpenOrbis/PS4Toolchain`.
- Local host tests: `make -C tests clean && make -C tests run` all PASS on
  Termux aarch64 (`shims_host_test` PASS with `coverage: 505/505`,
  `fake_jni_host_test` PASS unimplemented=0, `loader_host_test`,
  `asset_layout_host_test`, `signal_guard_host_test`, `log_host_test` PASS).
- Local Orbis compile/link of `spikes/P4/build/obj/spike_p4.elf` succeeded
  with the toolchain; Termux cannot run Linux `create-fself`/`PkgTool.Core`,
  so CI performs packaging.
- Untracked local files intentionally not committed: `P4.heartbeat`,
  `ci-artifacts/`, `tools/__pycache__/`.  Never commit raw logs, artifacts,
  guest binaries, cookies, tokens, or diagnostics with secrets.

## Final CI/artifact for run 23
- Code CI run **`53111771417`** on commit `187350c` is **GREEN**
  (`build`, `s3-tls`, `s1v-vulkan` all succeeded).
  Link: https://github.com/1ncb/Axiom/actions/runs/53111771417
- Downloaded artifact `Axiom` id **`18390256979`**, 24,964,400 bytes, at
  `/data/data/com.termux/files/usr/tmp/opencode/run23-ci-187350c`.
- Run-23 P4 package (install this exact one):
  `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, 6,619,136 bytes, sha256
  **`05466db1be90cd9fd75f064cd35c580069b078beadc25fc49544e10fd22a1811`**.
  (This supersedes run-22 package `0e23e548...`; do not reuse it.)
- Run-23 `build/eboot.bin`: 1,020,848 bytes, sha256
  `8700c55367bd49f6b056d0f93b302a8b5e9255963377bab5b4c397a8f03ec080`.
- Run-23 `spikes/P4/build/obj/spike_p4.elf` (exact symbolization ELF, at
  `/data/data/com.termux/files/usr/tmp/opencode/run23-ci-187350c/spikes/P4/build/obj/spike_p4.elf`),
  1,380,208 bytes, sha256
  **`29f0c5fc3983c2624d0a12e3ed66b315770a2a292d2a7d981b32d9b11ffbfd95`**.
- Other packages in the artifact:
  `IV0000-AXIM00001_00-AXIOMPS400000000.pkg` sha256
  `3da345dfe3ce40c7ada92457ac297f0496e315db5d3e7bd833cb8ddd8298e176`;
  `IV0000-AXIS00001_00-SPIKES1000000000.pkg` sha256
  `3af2c525173116ea783c6fcefe8142039c54c587ccbe7ec8bcab67ed9f8ec7f7`;
  `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` sha256
  `02d02f8ef4227a7721e472a333f02d7be8f053ac186ece45e9414d8f3ede24c2`.
- Other artifacts from this run: `Axiom-S3` id **`18390133006`**
  (6,392,095 bytes); `Axiom-S1v` id **`18389753215`** (59,531,679 bytes).
- The final handoff commit is docs-only and triggers CI again; its run link
  is reported in the final response.  Package/ELF hashes above are from the
  code commit `187350c` that produced these binaries.

## Verified vs unverified
| Item | Status (VERIFIED / UNVERIFIED / ASSUMED) | Evidence or how to verify |
| --- | --- | --- |
| Run-22 log/heartbeat | **VERIFIED** | 802-line `P4.log` sha256 `4b3edbe8...`; heartbeat sha256 `41e97d92...`. Repo-root copies are stale. |
| Guest `libroblox.so` hash | **VERIFIED (local extraction, used for static analysis)** | sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`; console log reports the same APK/x86_64 guest bring-up. |
| CA bundle install | **VERIFIED (console run 22)** | Line 6 `installed ...`. |
| DNS / socket / F_SETFL / connect | **VERIFIED (console run 22)** | Lines 532/535 DNS; 540-578 sockets, shadow fcntl, sync connect and 1539-byte send. |
| TLS failure point | **VERIFIED (console): after ClientHello, at TLS response** | Both fds send 1539 bytes and receive 5+2 bytes, then `SslConnectFail` (lines 561, 578, 596-597, 603, 740-744).  Exact alert bytes are **UNVERIFIED** until run 23. |
| TLS record/alert/ClientHello logging | **Host-tested; console UNVERIFIED** | `0447f7c`; host tests cover split 5+2 alert, writev/sendmsg parsing, stream-only filter, no app-data dump.  Run 23 must show `tls:` lines. |
| Entropy source / arc4random cap fix | **Host-tested; console UNVERIFIED as alert cause** | `0447f7c`; getentropy source/fallback log once; host test fills 300 bytes.  Do not claim this caused the alert until run 23 shows entropy lines + alert. |
| CA permission self-heal + instruction | **Host-tested; console UNVERIFIED** | `187350c`; `asset_layout_host_test` PASS; run 22 has no `P4 CA PERMISSION FIX` because install succeeded. |
| Post-result SIGSEGV bypass | **Static diagnosis + host-compiled; console UNVERIFIED** | Run 22 lines 757-764: `fault address=0xb0`, `libroblox.so+0x2053bb3`, `rax=0`; `finish_probe()` now `_exit(0)`s.  Run 23 must show no post-result SIGSEGV. |
| Linux ClientHello comparison | **NOT DONE / unavailable** | No Linux capture has been supplied; do not invent one. |
| TLS certificate verification | **VERIFIED (code policy)** | No bypass added; `install_ca_bundle` still fails loudly on real read errors. |

## What the user must do next
1. Install the run-23 package from artifact `Axiom` id **`18390256979`**:
   `build/IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes,
   sha256 `05466db1be90cd9fd75f064cd35c580069b078beadc25fc49544e10fd22a1811`).
   Do not reuse the run-22 package.
2. Run P4 (run 23); no manual CA chmod should be needed if Axiom can repair
   the modes itself, but if it cannot, the log will print one exact
   `P4 CA PERMISSION FIX` command.
3. Send back from `/data/axiom/logs/`:
   - `P4.log`
   - `P4.heartbeat`
   - `last_step.txt` (if present)
   Name retry files and which run produced them; state whether the console
   closed normally, froze, or showed a CE error.  The `.pkg`, `eboot.bin`,
   and `spike_p4.elf` are build artifacts and not files to send back.
4. In the run-23 log check:
   - `P4 time:` startup line and `entropy: getentropy source=...` line;
   - `tls: fd=33 dir=c2s type=22(handshake) version=... len=1539` followed by
     bounded `hello+...` lines, `hello summary ... sni=... random=...`;
   - `tls: fd=... dir=s2c type=21(alert) ... len=2` and
     `tls: fd=... dir=s2c alert level=... description=... raw=...` (the exact
     alert bytes identify the cause, e.g. `unrecognized_name`, `bad_record_mac`,
     `protocol_version`, `handshake_failure`, or `unknown_ca`);
   - whether the client sends any record after the alert and whether both
     fds behave identically;
   - that the post-result SIGSEGV no longer occurs after the P4 result.
5. Do not ask for or assume a Linux ClientHello comparison unless a capture
   is actually supplied.  If the next failure is a specific decoded alert or
   ClientHello anomaly, the next fix must be narrow and proven by a host
   regression plus a new console run.
