# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING ON USER** (P4 run 5)

## Summary
Run 4 (artifact from CI run `51447460067`) crashed instantly and did not update
the logs; the supplied `P4.log`/`P4.heartbeat` were still the stale run-3
files, and `axiom_log_init("P4")` truncates `P4.log` as the first statement of
`main`, so the fault happened before `main`. Run 4's `alignas(16384)`
alternate-stack buffer raised `.bss` alignment to 0x4000; OpenOrbis
`create-fself` omits the gap before `.bss` from the read-write `PT_LOAD`
`Memsz`, leaving the last 0x3728 bytes of `.bss` unmapped and faulting in the
`.init_array` constructor before logging started. Fix `70edd8d` drops the
alignas (keeps 16 KiB `ss_sp` alignment by hand); CI run `51527420408` is green.
Run 5 should restore logs and deliver run 4's watchdog sampler + altstack errno.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Commits: `70edd8d` (fix pre-main `.bss` under-mapping crash), previous
  `1a6dd4a` (README run-3 status); earlier `395912b`/`922f970` (run-3
  handoff), `8707bbd` (watchdog sampler), `d45b686` (loader APS2 fix + host
  test), `f74c766` (test tags). This handoff commit is docs-only.
- CI: **GREEN** - run `51527420408` on `70edd8d`; jobs `build` (OpenOrbis
  v0.5.4 P4 cross-build, host shim/fake-JNI/loader tests, packaging),
  `s1v-vulkan` and `s3-tls` all success; artifact `Axiom` (id `17743123664`),
  5 files uploaded.
- Toolchain: OpenOrbis SDK v0.5.4 (P4 cross-builds); Android NDK r28c for
  guest-side ABI facts.

## Files created or changed
- 2026-12-24 - `src/signal_guard.cpp` - removed `alignas(16384)` from the
  alternate-stack static (it made `.bss` 16 KiB-aligned and create-fself left
  the tail unmapped); allocate 64 KiB + 16 KiB and align `ss_sp` to 16 KiB by
  hand, keeping `.bss` alignment at 16.
- 2026-12-24 - `docs/PHASE4-JNI.md` - run-4 classification and the `.bss`
  mapping fix.
- 2026-12-24 - `docs/SPIKES.md` - S6 record of the create-fself `.bss` gap
  rule.
- 2026-12-24 - `docs/handoff/19-phase4-run4-crash-before-main.md` - previous
  handoff (run-4 pending), archived.
- 2026-12-24 - `README.md` - Phase 4 status updated for run 4 crash + fix.
- 2026-12-24 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Supplied `P4.log`/`P4.heartbeat` are stale run-3 files | **VERIFIED** | Old format (`HB ... guard=5/5`, no `stuck=`/`samples=`), run-3 constructor addresses, no run-4 markers; user reports run 4 crashed without updating logs |
| Run 4 did not reach `main` | **VERIFIED (inference)** | `main` opens `P4.log` with `"w"` as its first statement; unchanged contents mean `main` never ran |
| Run 4 crash cause: `.bss` tail outside RW `PT_LOAD` | **VERIFIED (source + local ELF)** | Run-4 ELF `.bss` align 0x4000 at `0x74000` (gap 0x3730); create-fself Memsz omits the gap -> maps to `0x64e5a0` (page-rounded `0x650000`) vs `.bss` end `0x651cc8`; `.init_array` ctor writes `axiom_stdin` at `0x6521e8` in the CI-order link (unmapped) |
| Fix restores full `.bss` mapping | **VERIFIED (local CI-order ELF)** | `.bss` align 16, gap 0, `Memsz` maps to `0x651690` vs end `0x651688` (+8 slack); undefined imports equal run 4; `make -C tests run` PASS |
| Run-5 artifact contains fix | **VERIFIED (CI)** | Run `51527420408` on `70edd8d` success; artifact `Axiom` id `17743123664` uploaded 5 files |
| APS2 relocations + all 2378 constructor slots | **VERIFIED (run-3 console)** | `DT_ANDROID_RELA: 593998` = header, no MISMATCH; `entries=2378 non-null=2378`; ctor 1 completed, ctor 2 entered |
| Run-3 stop was a hang in constructor 2 | **VERIFIED (run-3 console)** | 133 s heartbeat on `ctor 2/2378 fn=0x209343b40`, no SIGNAL/exit line |
| Exact hung RIP in constructor 2 | **UNKNOWN** | Run 5 `SAMPLE:` lines should answer it |
| Alternate signal stack installed | **NO (run-3 console)** | Run 3 logged `alternate stack=FAILED`; run 5 logs the errno (16 KiB alignment retained by hand) |
| JNI bring-up works | **UNVERIFIED** | `JNI_OnLoad` is not reached until constructors finish |
| AVX2 is behind CPUID dispatch | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md` |
| JNI table fully populated | **VERIFIED (host)** | `tests/fake_jni_host_test.cpp`: PASS |

## What the user must do next
1. Download the `Axiom` artifact from CI run `51527420408` (artifact id
   `17743123664`), extract it, and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` from `/data/pkg` as before.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged.
3. Run P4; if it looks stuck, let it sit at least ~30 s, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat` and
   `/data/axiom/logs/last_step.txt`.
4. Tell me whether the console closed normally, froze, or showed a CE error.

Expected now: `P4.log` is rewritten with the stack-limit lines, the signal
guard status (`alternate stack=ok` or `FAILED (sigaltstack errno=...)`) and the
five per-signal lines, then the constructor lines. If constructor 2 still
hangs, `SAMPLE:` lines every 5 s name `module=libroblox.so offset=0x...` with
RIP/RSP/RBP, and the heartbeat includes `stuck=` and `samples=`. If the log is
still untouched, the crash is still before `main`; report that.

## Results received so far
- 2026-12-23 - P1 run 4 (console): PASS (previous stage).
- 2026-12-23 - host tests: `make -C tests run` - shims PASS, fake JNI PASS,
  loader PASS (including the APS2 test C).
- 2026-12-23 - P4 run 2 (console): guard 5/5, alt stack FAILED; 2378 slots;
  reached `JNI_OnLoad`, then no further log.
- 2026-12-23 - P4 run 3 (console): `593998` relocations = header, no MISMATCH;
  `2378/2378` slots; ctor 1 done, ctor 2 (`libroblox.so+0x1b97b40`) hung 133 s,
  no SIGNAL/exit line.
- 2026-12-24 - P4 run 4 (artifact from CI `51447460067`): user reports instant
  crash and no log update; supplied `P4.log`/`P4.heartbeat` are unchanged
  run-3 logs, so there is no run-4 log output.
- 2026-12-24 - local fix check: rebuilt P4 ELF has `.bss` align 16, gap 0,
  `Memsz` covers `.bss` (+8 slack); imports unchanged; host tests PASS.
- 2026-12-24 - CI run `51527420408` on `70edd8d`: all jobs success; artifact
  `Axiom` uploaded.

## Decisions made
- Classify run 4 as a pre-main crash, not another hang; do not change the P4
  harness, loader or JNI code for it.
- Keep `.bss` section alignment at 16 in Axiom ELFs; align large buffers by
  hand because `create-fself` omits the `.data` to `.bss` gap.
- Keep `ss_sp` 16 KiB aligned by hand; do not claim that fixes `sigaltstack`
  until run 5 logs its errno.
- Do not guess the constructor-2 hung RIP; wait for the `SAMPLE:` output.
- Do not implement futex merely because it is missing without a sampled
  instruction showing the wait.
- AVX2 gate stays open.

## Open questions and blockers
- Where exactly constructor 2 hangs (run 5 `SAMPLE:` RIP/module offset).
- Why `sigaltstack` fails on Orbis (run 5 logs the errno).
- Whether the watchdog's `SIGUSR1` reaches the main thread and whether its
  sampler handler is installed (`samples=` and `SAMPLE:` lines answer it).
- Whether the futex path is needed for the libc++ guard/mutex.
- Whether the dyninit sections are used by the engine at runtime.
- AVX2 dispatch still unproven (gate open); S5 port-vs-rewrite still open;
  exact GoldHEN version string still pending from the user.

## Next stage plan
1. Read run 5's `P4.log` and heartbeat; confirm `main` started and whether the
   guard/sampler are installed.
2. Map the `SAMPLE:` RIP + module offset to the exact instruction; if it is a
   guard/mutex futex wait, implement the futex shim; if it is the allocator,
   instrument that path; if `samples=` stays 0, diagnose `SIGUSR1` delivery.
3. Once the constructors finish, continue with `JNI_OnLoad`; keep the AVX2 gate
   open.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359
proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046** (x86_64
split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
