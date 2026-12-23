# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING ON USER** (P4 run 2)

## Summary
The first P4 console run is analysed (previous handoff archived as
`docs/handoff/16-phase4-first-console-run.md`). It loaded `libroblox.so` and then
logged 2378 constructor entries, every one `fn=0`, before stopping right after
`STEP: step 3: JNI_OnLoad` - no SIGNAL line, no JNI line, no result block. The
user reports the console **closed normally** (no crash dialog).

Checked against the user's own `libroblox.so` (sha256 matches the recorded
target): `.init_array` is 2378 zero entries **in the file**, and **none** of the
593998 packed relocations targets that address range. So no constructor ran, and
none could - the old log made 2378 null skips look like 2378 attempts. The
`ls_rbx_dyninit*` sections are zero in the file too. This is not a loader bug;
the reporting was fixed and a host regression test now covers it.

For the silent stop, the shims now log `exit`/`_exit`/`_Exit`/`abort`/
`pthread_exit`, guest `sigaction`/`signal` installs, the signal guard reports
each handler's install result and ownership, an optional recoverable signal
self-test exists, JNI_OnLoad logs entry and return, and a heartbeat file
(`P4.heartbeat`) tells a hang apart from an exit. The cause is still UNKNOWN
until run 2.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Commits: `729284f` (log JavaVM GetEnv/Attach), `5517afd` (handoff: run 1
  analysed), `2a75d82` (loader init-array accounting + host test), `1cb34f1`
  (guard status, exit/abort/sigaction logging), `34bd634` (P4 heartbeat,
  JNI_OnLoad entry/return).
- CI: **GREEN** - run `51434985233` on `5517afd` and run `51435334898` on
  `729284f` (jobs build, s1v-vulkan, s3-tls all success). This handoff commit
  follows them.
- Toolchain: OpenOrbis SDK v0.5.4 (P4 cross-builds); Android NDK r28c for
  guest-side ABI facts.

## Files created or changed
- 2026-12-23 - `src/loader.h`, `src/loader.cpp` - `InitStats {entries, called,
  skipped}`; null `.init_array` slots are skipped and counted, never reported to
  the observer as if they ran; the loader logs `DT_INIT_ARRAY` vaddr, entry
  count, post-relocation non-null count, `DT_INIT` presence and load bias.
- 2026-12-23 - `src/signal_guard.h`, `src/signal_guard.cpp` - `GuardStatus`
  (per-signal `sigaction` return code + read-back ownership), `signal_guard_owns`,
  and `signal_guard_selftest` (one recoverable raise-generated SIGSEGV that the
  handler logs and returns from).
- 2026-12-23 - `src/shims/libc_shims.cpp` - `exit`/`_exit`/`_Exit`/`abort` are
  logging wrappers; guest `sigaction`/`signal` installs are logged, with a
  warning when the guest replaces one of Axiom's guarded handlers.
- 2026-12-23 - `src/shims/pthread_shims.cpp` - `pthread_exit` logs before it ends
  the thread.
- 2026-12-23 - `spikes/P4/spike_p4.cpp` - logs guard status per signal, the
  optional self-test, constructor entries as `module+offset` plus a
  called/skipped summary, JNI_OnLoad entry/return, and a 1 Hz heartbeat thread
  (`/data/axiom/logs/P4.heartbeat`) that also re-checks guard ownership.
- 2026-12-23 - `tests/loader_host_test.cpp`, `tests/Makefile` - synthetic ELF
  host test for `.init_array` accounting (fails on the pre-fix loader).
- 2026-12-23 - `docs/PHASE4-JNI.md` - recorded the verified `.init_array`
  findings and the run-2 instrumentation.
- 2026-12-23 - `docs/handoff/16-phase4-first-console-run.md` - archived handoff.
- 2026-12-23 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| `.init_array` of 2.750.2046 is 2378 null entries | **VERIFIED (PC, real APK)** | `libroblox.so` sha256 `6067...343d`; `DT_INIT_ARRAY=0x7367940`, `DT_INIT_ARRAYSZ=19024`; `readelf -x .init_array` all zero |
| No relocation covers `.init_array` | **VERIFIED (PC)** | APS2 stream decoded: 593998 relocations, 0 with offset in `[0x7367940,0x736c390)` |
| `ls_rbx_dyninit2/3/5/6` are empty in the file | **VERIFIED (PC)** | `readelf -x` each section: all zero |
| No constructor ran in P4 run 1 | **VERIFIED (console log)** | 2378 lines `fn=0`; combined with the PC facts, none could run |
| `.init_array` null slots are now skipped and counted | **VERIFIED (host)** | `make -C tests run`: `loader_host_test: PASS` (entries/called/skipped); the same assertions FAIL on the HEAD loader |
| P4 run 1 stopped inside JNI_OnLoad | **VERIFIED (console log)** | last line is step 3; `last_step.txt` is the same; no `returned from JNI_OnLoad` |
| Why it stopped | **UNKNOWN** | Run 2: exit/abort shim lines, guard ownership, heartbeat file, JNI entry/return |
| Console closed normally (no CE dialog) | **USER REPORT** | user, this session |
| JNI table fully populated | **VERIFIED (host)** | `tests/fake_jni_host_test.cpp`: PASS |
| P4 cross-builds with OpenOrbis v0.5.4 | **VERIFIED locally (objects)** / CI after push | P4 objects compiled with `AXIOM_ORBIS=1`; full pkg in CI |
| AVX2 is behind CPUID dispatch | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; guard now reports ownership on console |
| Startup call order is correct for 2.750.2046 | **ASSUMED (prior art)** | Derived from ProsperoBlox; not yet exercised past JNI_OnLoad |

## What the user must do next
1. Download the `Axiom` artifact from the CI run of this push and install the P4
   pkg (`IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`) from `/data/pkg` as before.
2. Optional but useful: create an empty file `/data/axiom/signal_selftest` so P4
   raises one recoverable SIGSEGV and proves the guard delivers. If it does not
   exist, the run is unchanged.
3. Keep `/data/axiom/lib/` and `/data/axiom/assets/` as they are; no new files
   are needed.
4. Run P4, then send back **both** `/data/axiom/logs/P4.log` and
   `/data/axiom/logs/P4.heartbeat`, plus `last_step.txt`.
5. Tell me again whether the console closed normally, froze, or showed a CE
   error code - the heartbeat file will show the same thing from the inside.

Expected in the new log: a `P4 signal guard ...` line per signal, a
`P4 initializers libroblox.so: entries=2378 called=0 skipped=2378` line,
`entering JNI_OnLoad fn=... libroblox.so+0x204e853`, and then either
`returned from JNI_OnLoad`, an `exit(...)`/`abort()` shim line, a `SIGNAL:` block,
or only heartbeat lines (hang).

## Results received so far
- 2026-12-23 - P1 run 4 (console): PASS (previous stage).
- 2026-12-23 - host tests: shim registry PASS; fake JNI PASS; loader init-array
  test PASS (new).
- 2026-12-23 - P4 run 1 (console): CPU AVX yes / AVX2 no; `libroblox.so`
  loaded with 593998 Android relocations and 0 unsupported; 2378 constructor
  entries all `fn=0`; stopped after step 3; no SIGNAL/JNI/result lines; console
  closed normally (user report). Log at `/data/data/com.termux/files/home/P4.log`
  on the dev machine, not committed.

## Decisions made
- Do not treat `fn=0` as "a constructor ran": the observer now reports only real
  entries and the summary separates called from skipped.
- Do not add AVX2 emulation or lift the AVX2 gate from this run.
- Keep the startup order as a logged hypothesis; JNI_OnLoad has not returned yet.
- The signal self-test is opt-in (`/data/axiom/signal_selftest`) so a normal run
  cannot die at step 0 if the guard is broken.

## Open questions and blockers
- Why JNI_OnLoad never returned: clean exit, abort, replaced handler, or hang.
  Run 2's shim/guard/heartbeat lines decide it.
- Whether the engine's real initialization is runtime-driven (`ls_rbx_dyninit*`
  are zero in the file; the engine may fill them at runtime).
- AVX2 dispatch still unproven (gate open).
- S5 port-vs-rewrite still open (own JNI now, FalsoJNI fallback).
- Exact GoldHEN version string (user item).

## Next stage plan
1. Read run 2's `P4.log` + `P4.heartbeat`; classify the stop from the evidence.
2. If a guest `exit`/`abort` is logged, follow its caller in `libroblox.so`.
3. If a handler was replaced, add a guard re-install after JNI_OnLoad's first
   phase, or log the guest handler and continue.
4. Only then continue with the JNI answers the engine asks for.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359
proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046** (x86_64
split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
