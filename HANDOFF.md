# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING ON USER** (P4 console run)

## Summary
Steps 0-4 of the Phase 4 brief are implemented. Step 0: the AVX2 gate's runtime
half (`src/cpu_features.cpp`, `src/signal_guard.cpp`) reports the real CPU and
logs a SIGILL with guest library + offset; the gate stays open because dispatch
is still unproven. Step 1: prior art read at pinned commits and written up in
`docs/PRIOR-ART.md` (ProsperoBlox / roblox-ps5, both GPL-3.0; FalsoJNI MIT).
Steps 2-4: `src/android/fake_jni.cpp` populates the whole JNI table, implements
`RegisterNatives`, and logs every unknown class/method/field with its signature;
`spikes/P4/spike_p4.cpp` runs constructors -> `JNI_OnLoad` -> settings ->
`initializeNativeCode` -> lifecycle/surface -> InitParams -> NativeGL boot, with
a logged step before every call. Host tests pass. The cross-build and the
console run have not happened yet.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Latest commits: `a4a46f1` (P4 content id fix), `35add1d` (sigaction slot),
  `9cb2f05` (docs: Phase 4 prior art), `f0bb2aa` (P4 probe), `6b5cd1e` (fake
  JNI), `5f5681b` (AVX2 guard/CPU audit); this handoff commit follows.
- CI: **GREEN** - run `51429519447` on `a4a46f1` (jobs: build, s1v-vulkan,
  s3-tls all success), https://github.com/1ncb/Axiom/actions/runs/51429519447
- Toolchain: OpenOrbis SDK v0.5.4; Android NDK r28c for guest-side ABI facts.

## Files created or changed
- 2026-12-23 - `src/cpu_features.{h,cpp}` - real CPUID/OSXSAVE/kernel-view audit;
  no CPU feature is ever spoofed.
- 2026-12-23 - `src/signal_guard.{h,cpp}` - SIGILL/SIGSEGV/SIGBUS/SIGFPE/SIGABRT
  handler on an alternate stack; async-signal-safe module+offset logging.
- 2026-12-23 - `src/android/jni.h` - AOSP JNI header (Apache-2.0, notice kept).
- 2026-12-23 - `src/android/fake_jni.{h,cpp}` - full fake `JavaVM`/`JNIEnv`,
  object model, RegisterNatives, assets/strings/arrays/buffers, logging defaults.
- 2026-12-23 - `tests/fake_jni_host_test.cpp`, `tests/Makefile` - host test for
  table completeness, strings, methods, RegisterNatives, arrays, fields, exceptions.
- 2026-12-23 - `spikes/P4/{spike_p4.cpp,Makefile}` - TITLE_ID `AXIS00005`,
  content id `IV0000-AXIS00005_00-JNIBRINGUP000000`; `Makefile` builds P4.
- 2026-12-23 - `docs/PRIOR-ART.md` - pins, licenses, reusable files, startup order,
  PS5 assumptions not to carry, version comparison.
- 2026-12-23 - `docs/PHASE4-JNI.md` - AVX2 gate, fake JNI policy, startup order,
  dyninit note, console file layout.
- 2026-12-23 - `docs/SPIKES.md` - S4 AVX2 runtime follow-up; S5 note.
- 2026-12-23 - `THIRD_PARTY.md` - ProsperoBlox, roblox-ps5, FalsoJNI, AOSP jni.h.
- 2026-12-23 - `HANDOFF.md` (this rewrite; previous archived as
  `docs/handoff/15-phase2-complete.md`).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| JNI table fully populated (every entry non-null) | **VERIFIED (host)** | `tests/fake_jni_host_test.cpp` checks `table_complete()`; PASS |
| Fake JNI basics (strings, methods, RegisterNatives, arrays, fields, exceptions) | **VERIFIED (host)** | `make -C tests run`: `fake_jni_host_test: PASS (unimplemented=0)` |
| Existing shim/loader host tests still pass | **VERIFIED (host)** | `make -C tests run`: `RESULT: PASS`, 505/505 P1 imports |
| CPU audit reports the real CPU, never a spoof | **VERIFIED (code)** / console UNVERIFIED | CPUID + `/proc/cpuinfo`; shims only spoof Android build properties |
| AVX2 is behind CPUID dispatch | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`: 0 guarded AVX2 functions; runtime guard will name any SIGILL |
| P4 cross-builds with OpenOrbis v0.5.4 | **VERIFIED** | CI run `51429519447` build job success (P4 elf, fself and pkg); host syntax check also passed |
| P4 runs and reaches `initializeNativeCode` on console | **UNVERIFIED** | Needs the user's P4 run |
| Startup call order is correct for 2.750.2046 | **ASSUMED (prior art)** | Derived from ProsperoBlox `gameactivity_host.c`; the P4 log decides |
| `ls_rbx_dyninit*` reached | **NOT REACHED** | Weak symbols bind to 0 (P1 run 4); P4 logs what actually runs |

## What the user must do next
1. Wait for CI, then download the `Axiom` artifact from this push's run.
2. Extract `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg`, FTP it to `/data/pkg`
   on the console, and install it from GoldHEN's menu (S0 route).
3. Make sure `/data/axiom/lib/` holds the APK's x86_64 libraries (including
   `libroblox.so`) and `/data/axiom/assets/` holds the extracted assets.
4. Optional: put the PC's IP in `/data/axiom/log_target.txt` (`a.b.c.d` or
   `a.b.c.d:9023`) to receive the log over UDP.
5. Run P4 **without** `/data/axiom/jni_strict` first (strict traps on the first
   unknown answer, which is useful only on a second run).
6. Send back `/data/axiom/logs/P4.log` and `/data/axiom/logs/last_step.txt`.
   If it crashes, P4.log already contains `SIGNAL:` lines with the library and
   offset plus the last steps - send the whole file.

Expected: a P4.log with `CPU:` lines, `JNI: REGISTER NATIVE ...` lines, a
`STEP:` line before every call, and one `=== AXIOM RESULT: P4 ===` block.
No cookies or tokens are involved in this probe.

## Results received so far
- 2026-12-23 - P1 run 4 (console): PASS, 0 strong unresolved symbols (previous
  stage; `docs/logs/P1-run4-20261223.log`).
- 2026-12-23 - host tests: shim registry PASS; fake JNI PASS.
- P4 console run: none yet.

## Decisions made
- Axiom writes its own fake JNI for now (host-tested) instead of porting
  FalsoJNI. FalsoJNI (MIT) stays the fallback; S5 remains open.
- The startup order is taken from ProsperoBlox only as a logged hypothesis,
  never presented as verified for 2.750.2046.
- Unknown JNI answers log and return a default; `/data/axiom/jni_strict` makes
  the first one trap. Nothing is silently ignored.
- The signal guard is our own Orbis implementation; no PS5 system code.
- DeviceParams defaults are PS4-honest (8 GiB total, API level "33"), not
  PS5's 16 GiB settings. `osVersion` is the API level string, per prior art.

## Open questions and blockers
- AVX2 dispatch still unproven; the runtime guard now gives evidence on console.
- S5 port-vs-rewrite still open (own JNI now, FalsoJNI fallback).
- Exact GoldHEN version string (user item).
- Which natives the engine actually registers, and whether
  `initializeNativeCode` returns a non-zero handle.
- How `ls_rbx_dyninit*` is meant to run (sections absent in this build).

## Next stage plan
1. CI: fix any cross-build error, confirm green.
2. User runs P4; read P4.log.
3. Implement the first missing JNI class/method the log names, then re-run.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered (re-run after
every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu |
Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox
APK: **2.750.2046** (x86_64 split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
