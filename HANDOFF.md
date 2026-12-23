# HANDOFF

## Stage
Phase 1: Loader | status: **IN PROGRESS** | P1 run 1 on console: `libroblox.so` loads
and relocates, verdict **INCONCLUSIVE** (509 unresolved shims; `.init_array` all NULL)
| S3b PASSED | S4 complete + AVX2 follow-up (not proven) | S1v PASSED

## Summary
The P1 harness ran on the console. It loaded the real 121,905,560-byte `libroblox.so`
(APK **2.750.2046**) from `/data/axiom/lib/`, decoded all 593,998 Android packed
relocations plus 560 PLT relocations, and exited cleanly (`lines=3446 dropped=0
err=0`). Verdict **INCONCLUSIVE**: 509 unique imports have no shim yet and bound to the
trap stub (`trap_calls=0` because no constructor ran). The `.init_array` in this
library is 2,378 entries of **zero**; Roblox's real initialization lives in its
`ls_rbx_dyninit*` sections and runs from its own runtime, not from ELF constructors.
The run also exposed a real loader bug: unresolved **weak** symbols
(`__start_ls_rbx_dyninit1/4`, sections that do not exist in this build) were bound to
the trap stub instead of 0; that is fixed (`8acd587`, CI green).

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Latest **code** commit: `8acd587` (weak-symbol fix + P1 initializer counts). CI run
  **51371311598** on it is green (all three jobs),
  https://github.com/1ncb/Axiom/actions/runs/51371311598
- Toolchain: OpenOrbis SDK v0.5.4 (`toolchain-llvm-18.tar.gz`); Android NDK **r28c**
  for the S3 guest. Graphics pins unchanged (docs/GRAPHICS.md §2).
- P1 pkg that was run: `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg`, sha256
  `7bf03c77122b2ceea26823465fb71cd9c3e9d2b5cfc85af0914408bcd8e4e4e0`
  (artifact `Axiom`, run 51367585800).

## Files created or changed
- 2026-12-23 — `docs/logs/P1-run1-20261223.log` — raw console log of the first P1 run.
- 2026-12-23 — `src/loader.h`, `src/loader.cpp` — resolver gets the `weak` flag;
  unresolved weak relocations bind to 0.
- 2026-12-23 — `spikes/S3/spike_s3.cpp`, `spikes/P1/spike_p1.cpp` — resolver updates;
  P1 logs the non-null initializer count and notes the `ls_rbx_dyninit*` mechanism.
- 2026-12-23 — `HANDOFF.md` (this rewrite; previous archived as
  `docs/handoff/13-phase1-p1-harness.md`).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| libroblox.so loads and all relocations apply on console | **VERIFIED (console)** | P1 log: APS2 593,998 + JMPREL 560, unsupported=0, clean exit |
| Android packed RELA decoding | **VERIFIED (console + host)** | same counts as readelf on the local file |
| Loader binds unresolved weak symbols to 0 | **FIXED, CI-green** | `8acd587`; console confirmation comes with the next P1 run |
| Roblox constructors run | **NOT REACHED** | `.init_array` is 2,378 NULL entries; Roblox init is runtime-driven via `ls_rbx_dyninit*` |
| 509 unresolved imports have shims | **NO** | P1 log indexed list; needs Phase 2 shims (libc/libm/libandroid/EGL/GLES/media...) |
| AVX2 is behind cpuid dispatch | **NOT PROVEN** | `docs/S4-avx2-dispatch-20261223.md` |
| RADV runs on FW 13.52 | **VERIFIED (console)** | S1v PASS |

## What the user must do next
Nothing right now. The next console item is the next P1 build after the Phase 2 shim
expansion; it will be listed here with its artifact and sha256. (`last_step.txt` was not
needed for run 1: the probe exited by itself.)

## Results received so far
- 2026-12-23 — **P1 run 1 (console): INCONCLUSIVE** — libroblox loaded and relocated;
  509 unresolved imports; 2,378 NULL init entries; clean exit. Log
  `docs/logs/P1-run1-20261223.log`.
- 2026-12-23 — Phase 1 loader PASS through the S3 probe: `docs/logs/S3-run3-20261223.log`.
- 2026-12-23 — S3b PASS: `docs/logs/S3-run2-20261223.log` (S3 run 1 failed and was fixed).
- 2026-12-23 — S4: Vulkan renderer confirmed, 0 ES3-only GL, AVX2 risk.
- 2026-12-23 — S1v PASS: SPIR-V triangle, GREEN verdict.

## Decisions made
- The P1 run counts as a successful **loader** test even though the verdict is
  INCONCLUSIVE: it proves libroblox maps, relocates and resolves on the console. The
  unresolved shims are Phase 2 work, not a loader defect.
- `.init_array` is not how this library initializes; follow the `ls_rbx_dyninit*`
  mechanism instead of treating the NULL array as a failure.
- Unresolved weak imports must bind to 0 (ELF rule), never to the trap stub.
- AVX2 risk stays open.

## Open questions and blockers
- How does Roblox drive `ls_rbx_dyninit1..6` (and who is expected to provide the
  missing `__start/__stop_ls_rbx_dyninit1/4`)? Needs runtime/JNI bring-up.
- Which of the 509 unresolved imports are called during real initialization (the trap
  log will say once a constructor runs)?
- AVX2 dispatch still unproven.
- Exact GoldHEN version string (user item).

## Next stage plan
1. Phase 2 shim expansion, starting with the libc/libm imports that have identical
   ABI (fread/fgets/qsort/getenv/time/localtime/strtol/...), then Android framework
   (AAssetManager, ANativeWindow, AMediaCodec, EGL/GLES via the graphics plan).
2. Reach Roblox's runtime init (dyninit/JNI) and log which traps are actually called.
3. Keep the AVX2 question open until a console SIGILL probe exists.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046** (x86_64 split; `libroblox.so` sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
