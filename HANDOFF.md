# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING ON USER** (P4 run 7)

## Summary
Run 6 (`54abc94`, CI run `51568207877`) took the constructor-2 allocator-init
failure callback path; sampler frames are `0x2c8c88b` (after the callback call
at `0x2c8c889`) -> `0x2c8256c` -> `0x2c82432` and the once-init guard stayed 1.
The allocator init at `libroblox.so+0x2c8c7e0` calls
`mmap(NULL, len, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS, fd=0, off=0)`.
Bionic ignores fd/offset for anonymous mappings, but FreeBSD-derived Orbis
requires `fd == -1` and `off == 0` for `MAP_ANON` (FreeBSD 9 `sys_mmap` returns
`EINVAL` otherwise); OpenOrbis `mmap.lo` does not normalize them.
`d321c7c` normalizes anonymous mmap arguments to `fd=-1, off=0`, logs the first
normalization plus host mmap failures (guest and translated args + errno), and
adds a host regression test that fails on the old shim and passes now.
CI run `51579864598` is green; run 7 package is ready.

## Repo state
- GitHub account and repo: `1ncb/Axiom`, branch `main`, code commit
  `d321c7c` (`shims: normalize anonymous mmap args for Orbis`); this handoff
  update is docs-only.
- CI: **GREEN** - run `51579864598` on `d321c7c`; jobs `build`, `s1v-vulkan`,
  `s3-tls` all success; artifact `Axiom` (id `17765099587`), 5 files uploaded.
- Toolchain: OpenOrbis v0.5.4, CI selected `toolchain-llvm-18.tar.gz`.
- Host tests local: `make -C tests run` PASS (shims, fake JNI, loader) after
  the fix; the new mmap test fails with the old shim.
- P4 cross-compile/link succeeds locally; `create-fself` is an x86_64 Linux
  binary and cannot run on the aarch64 Termux host, so packaging is from CI.

## Files created or changed
- 2026-12-24 - `src/shims/libc_shims.cpp` - normalize guest anonymous `mmap`
  to host `fd=-1`/`off=0`; log first normalization and bounded host `mmap`
  failures with guest+host args/errno; correct the earlier unverified mmap
  comments.
- 2026-12-24 - `tests/Makefile` - link `shims_host_test` with `--wrap=mmap`.
- 2026-12-24 - `tests/shims_host_test.cpp` - add
  `test_mmap_anon_guest_contract`: wraps host `mmap` with the Orbis/FreeBSD
  rule and runs the exact guest allocator mapping/mprotect/munmap flow.
- 2026-12-24 - `docs/PHASE4-JNI.md` - run-6 classification, artifact
  provenance, static disassembly/ABI proof, fix and test details.
- 2026-12-24 - `docs/handoff/21-phase4-run5-pending.md` - archived previous
  handoff (state before run 5 results).
- 2026-12-24 - `README.md` - status updated for run 6 diagnosis and fix.
- 2026-12-24 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Supplied run-6 logs are from `54abc94` artifact | **VERIFIED** | `~/P4.log` (199 lines) / `~/P4.heartbeat` (21 lines) have run-6 markers (Orbis rbp sampler, `alternate stack=ok`, `allocator prewarm skipped`); `ci-artifacts/Axiom/eboot.bin` sha256 `4ef353f9...855dda` matches CI artifact `17761002335` from run `51568207877` on `54abc94` |
| Run 6 reached allocator-init failure callback and re-entered once-init | **VERIFIED** | Sample RIP `libroblox.so+0x2c826bf` with `rax=1`; frame `0x2c8c88b` is the return after the failure callback call `0x2c8c889` in init `0x2c8c7e0`; frame chain includes `0x2c8256c -> 0x2c82432` |
| Guest allocator calls anonymous mmap with `fd=0, off=0` | **VERIFIED (disassembly)** | `0x2c8c827..0x2c8c839`: `edi=0`, `esi=len`, `edx=0`, `ecx=0x22`, `r8d=0`, `r9d=0`, call `mmap@plt`; flags are Bionic `MAP_PRIVATE|MAP_ANONYMOUS` |
| Orbis requires `fd=-1, off=0` for `MAP_ANON` | **VERIFIED (source/header/toolchain)** | OpenOrbis `bits/mman.h` has FreeBSD `MAP_ANON=0x1000`; FreeBSD 9 `sys/vm/vm_mmap.c:sys_mmap` returns `EINVAL` for `(flags & MAP_ANON) && (fd != -1 || pos != 0)`; OpenOrbis `libc.a` `mmap.lo` only jumps to `mmap` |
| Run 6 host `mmap` actually returned `EINVAL` | **UNVERIFIED until run 7 log** | Run-6 artifact predates mmap/mprotect error logging; run 7 should log `mmap: anon fd=0 ... -> fd=-1 ...` and either progress past ctor 2 or a specific `mmap fail`/`mprotect fail` errno |
| Host regression test fails before fix / passes after | **VERIFIED** | Old shim: `FAIL p != MAP_FAILED`, `g_anon_mmap_rejections == 0`; fixed shim: all three test binaries PASS, including mprotect/write/munmap checks |
| CI build and packaging green | **VERIFIED** | Run `51579864598` on `d321c7c` all jobs success; artifact `Axiom` id `17765099587`; P4 pkg sha256 `240d701f...c9e5` |
| Constructors past 2 / `JNI_OnLoad` / engine runtime | **UNVERIFIED** | Run 7 logs are required |
| AVX2 is behind CPUID dispatch | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md` |

## What the user must do next
1. Download the `Axiom` artifact from CI run `51579864598`
   (https://github.com/1ncb/Axiom/actions/runs/51579864598, artifact id
   `17765099587`), extract it, and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes, sha256
   `240d701fbec2a889453ca166d82073ac1279a05575eb162d3f3885521487c9e5`)
   from `/data/pkg` as before.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged.
3. Run P4; if it looks stuck, let it sit at least ~30 s, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`, and
   `/data/axiom/logs/last_step.txt`. Include any `P4_2`/`P4_3` files if you
   retried, and say which run produced which file.
4. Tell me whether the console closed normally, froze, or showed a CE error.

Expected in run 7: `mmap: anon fd=0 off=0x0 -> fd=-1 off=0 (Orbis rejects
MAP_ANON otherwise)` appears once in `P4.log`, then constructor 2 should pass
and more constructors should run. If it still stops, a bounded `mmap fail` or
`mprotect fail` line will name the failing call, translated args, and errno.
If constructor 2 completes, the next stop (if any) will be somewhere in the
remaining 2376 constructors, `JNI_OnLoad`, or the native call sequence.

## Results received so far
- 2026-12-23 - P1 run 4 (console): PASS (previous stage).
- 2026-12-23 - host tests: `make -C tests run` - shims PASS, fake JNI PASS,
  loader PASS (including APS2 test C).
- 2026-12-23 - P4 run 2 (console): guard 5/5, alt stack FAILED; 2378 slots;
  reached `JNI_OnLoad`, then no further log.
- 2026-12-23 - P4 run 3 (console): `593998` relocations = header, no MISMATCH;
  `2378/2378` slots; ctor 1 done, ctor 2 (`libroblox.so+0x1b97b40`) hung 133 s,
  no SIGNAL/exit line.
- 2026-12-24 - P4 run 4 (artifact from CI `51447460067`): instant crash, logs
  untouched; fixed `.bss` alignment issue in `70edd8d`.
- 2026-12-24 - P4 run 5 (artifact CI `51535497263` on `044ff1a`): fixed signal
  ABI revealed valid stack context; sampler delivered once and reset because
  the old headers used Linux flag/signal numbers; fixed in `cbcf8aa`/`044ff1a`.
- 2026-12-24 - P4 run 6 (artifact CI `51568207877` on `54abc94`): supplied
  `P4.log`/heartbeat show ctor 2 allocator-init failure callback re-entry; the
  earlier `c81323e` mprotect explanation was unsupported, and anonymous `mmap`
  fd/offset ABI is the identified defect.
- 2026-12-24 - local fix check: new host test fails on old shim and passes after
  fix; `make -C tests run` PASS; P4 ELF cross-links with `.bss` alignment 16.
- 2026-12-24 - CI run `51579864598` on `d321c7c`: all jobs success; artifact
  `Axiom` (id `17765099587`) uploaded.

## Decisions made
- Normalize guest anonymous `mmap` to host `fd=-1, off=0`, matching the
  FreeBSD/Orbis ABI while preserving Bionic semantics; do not force the once
  guard, skip the constructor, or fake syscall success.
- Ship targeted `mmap`/`mprotect` failure logs and the one-time normalization
  log so run 7 proves the console failure point even if another error remains.
- Keep the host mmap test linked with `--wrap=mmap` to emulate Orbis's
  anonymous-mapping contract on the Linux/Android development host.
- Correct misleading comments/claims from `c81323e` that blamed a 4 KB-aligned
  `mprotect` failure on run 6; run 6's artifact already had that shim fix and
  the Orbis host page is 16 KB.
- Do not add futex or other speculative changes before run 7; AVX2 gate stays
  open.

## Open questions and blockers
- Does run 7 confirm anonymous mmap normalization and progress past
  constructor 2?
- If it still stops, which call fails (new log gives errno and translated
  args)?
- After constructors, where does `JNI_OnLoad` / the native startup sequence
  stop?
- Exact GoldHEN version string still pending from the user.
- AVX2 dispatch remains unproven; gate open.

## Next stage plan
1. Read run 7 `P4.log`/`P4.heartbeat`/`last_step.txt`; confirm they are from
   the `51579864598` artifact (`240d701f...c9e5` pkg) and check for the
   `mmap: anon ...` line and constructor progress.
2. If ctor 2 passes, map the next sampled/RIP or log stop to the next concrete
   blocker; if a `mmap fail`/`mprotect fail` line appears, act on its errno and
   args.
3. Continue Phase 4 through all constructors and `JNI_OnLoad`; keep the AVX2
   gate open until console evidence or emulation justifies lifting it.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan
1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046**
(x86_64 split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
