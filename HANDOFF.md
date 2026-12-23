# HANDOFF

## Stage
Phase 1: Loader | status: **IN PROGRESS** | P1 Roblox harness (`AXIS00004`) is CI-green
and waiting for the console run | `src/loader` is console-validated (S3 run 3) | S3b
PASSED | S4 complete + AVX2 follow-up (not proven) | S1v PASSED

## Summary
Roblox APK **2.750.2046** (x86_64 split) is the Phase 1 target. Inspecting the user's
`libroblox.so` locally showed the loader had one real gap: the library ships **Android
packed RELA** (`DT_ANDROID_RELA`, 2,172,773 bytes) and no plain `DT_RELA`. The loader now
decodes APS2 groups; against the real library it produces exactly 593,998 relocations
(593,911 `RELATIVE`, 65 `GLOB_DAT`, 22 `64`) plus 560 `JUMP_SLOT` - matching readelf
exactly. `libroblox.so` has **no TPOFF64/TLSDESC**, no `PT_TLS` and no `DT_RELR`, so
initial-exec TLS is not needed for it. The new P1 harness (`spikes/P1`, TITLE_ID
`AXIS00004`) loads `libroblox.so` from `/data/axiom/lib/`, recursively loads any
`DT_NEEDED` file found there, logs modules/NEEDED/relocations/unresolved
symbols/constructors, runs all initializers in dependency order and exits cleanly.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Latest **code** commit: `9ca2720` (P1 harness + Android packed RELA). CI run
  **51367585800** on it is green (all three jobs: `build`, `s1v-vulkan`, `s3-tls`),
  https://github.com/1ncb/Axiom/actions/runs/51367585800
- Artifact **`Axiom`** from that run contains three pkgs; the P1 one is
  `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg`, sha256
  `7bf03c77122b2ceea26823465fb71cd9c3e9d2b5cfc85af0914408bcd8e4e4e0`,
  6,619,136 bytes.
- Toolchain: OpenOrbis SDK v0.5.4 (`toolchain-llvm-18.tar.gz`); Android NDK **r28c**
  for the S3 guest. Graphics pins unchanged (docs/GRAPHICS.md §2).

## Files created or changed
- 2026-12-23 — `src/loader.cpp`, `src/loader.h` — Android packed RELA (APS2) decoding,
  per-type relocation counters, optional per-relocation tracing, initializer observer,
  public `protect_relro()`.
- 2026-12-23 — `spikes/P1/spike_p1.cpp` — the Roblox harness (bionic shim layer copied
  from S3 for now; loads `/data/axiom/lib`, logs every module/NEEDED/relocation
  summary/unresolved name/constructor, runs initializers, exits cleanly).
- 2026-12-23 — `spikes/P1/Makefile`, `spikes/P1/README.md` — `AXIS00004` build and the
  staging/run instructions.
- 2026-12-23 — `Makefile` — root build now also builds P1 (`spike-P1`) and defines
  `AXIOM_ORBIS=1` for the app's loader.
- 2026-12-23 — `HANDOFF.md` (this rewrite; previous archived as
  `docs/handoff/12-phase1-loader-console.md`).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Phase 1 loader end to end (S3 guest) | **PASSED (console)** | `docs/logs/S3-run3-20261223.log` |
| Android packed RELA decoding | **VERIFIED host-side** | real `libroblox.so`: 593,998 decoded, per-type counts match readelf exactly |
| libroblox needs TPOFF64/TLSDESC/RELR | **NO (verified)** | local ELF inspection: only RELATIVE/GLOB_DAT/JUMP_SLOT/64 (+ packed RELA) |
| P1 pkg builds in CI | **VERIFIED** | run 51367585800, `build` job; artifact `Axiom` |
| P1 loads `libroblox.so` on the console | **UNVERIFIED** | needs the console run |
| All libroblox constructors finish | **UNVERIFIED** | needs the console run; `last_step.txt` will show the first crash |
| AVX2 is behind cpuid dispatch | **NOT PROVEN** | `docs/S4-avx2-dispatch-20261223.md` |
| RADV runs on FW 13.52 | **VERIFIED (console)** | S1v PASS |

## What the user must do next
1. Make sure `/data/axiom/lib/` and `/data/axiom/assets/` are populated (already
   uploaded).
2. Download artifact **`Axiom`** from
   https://github.com/1ncb/Axiom/actions/runs/51367585800 and take
   `IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` (sha256 `7bf03c77...`, 6,619,136 bytes).
3. FTP it to `/data/pkg/`, install it from GoldHEN's menu and launch
   **"Axiom P1 Roblox Loader"**.
4. Fetch `/data/axiom/logs/P1.log` plus `/data/axiom/logs/last_step.txt` and paste
   them back. The result block says `PASS`, `INCONCLUSIVE` (loaded but some imports
   trapped) or `FAIL`; a crash shows the last constructor in `last_step.txt`.
   Optional: create `/data/axiom/trace_relocs` first for a per-relocation trace.

## Results received so far
- 2026-12-23 — **Phase 1 loader PASS (user console run)**: S3 probe through
  `src/loader.cpp`; `docs/logs/S3-run3-20261223.log`.
- 2026-12-23 — **S3b PASS (user console run)**: `docs/logs/S3-run2-20261223.log`.
- 2026-12-23 — S3 run 1 FAIL (canary zero, TLS destructors 0/0/0); diagnosed and fixed.
- 2026-12-23 — S4: Vulkan renderer confirmed, 0 ES3-only GL, AVX2 risk.
- 2026-12-23 — **S1v PASS (user console run)**: SPIR-V triangle, GREEN verdict.
- 2026-12-23 — user (chat): Roblox APK **2.750.2046** x86_64 split extracted;
  libraries at `/data/axiom/lib/`, assets at `/data/axiom/assets/` on the PS4.

## Decisions made
- Android packed RELA is implemented and validated against the real guest, since
  `libroblox.so` depends on it; TPOFF64/TLSDESC stay explicit failures (not needed by
  this guest).
- The P1 harness reads the APK libraries from `/data/axiom/lib/` at runtime; nothing
  from the APK is committed.
- The bionic shim layer is still duplicated between S3 and P1; Phase 2 consolidates it
  into `src/`.
- AVX2 risk stays open: do not claim Jaguar safety from static analysis.

## Open questions and blockers
- P1 console result: does libroblox load, which symbols stay unresolved, and how far
  do the 2,378 constructors get?
- Roblox runtime behavior after constructors (JNI, graphics) is later phases.
- AVX2 dispatch still unproven.
- Exact GoldHEN version string (user item).

## Next stage plan
1. User runs `AXIS00004`; record the result and the unresolved-symbol list.
2. Extend the shim layer from what the log shows (Phase 2 work), fix any loader gap the
   real guest exposes, and re-run until constructors finish with zero trap calls.
3. Keep the AVX2 question open until a console SIGILL probe exists.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046** (x86_64 split; `libroblox.so` sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
