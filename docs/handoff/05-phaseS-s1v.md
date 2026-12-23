# HANDOFF

## Stage
Phase S — **S1v Vulkan probe PASSED on console (2026-12-23): RADV Vulkan proven end-to-end on FW 13.52, graphics GO** | phase-0 main app PASSED (re-run clean exit 2026-12-23) | CI green: `build` + `s1v-vulkan` both success on the landed-workflow commit 0da7b0b (run 32) | OrbisNet + payload-sender item CLOSED (user 2026-12-23: orbisnet disabled; the payload sender is their own app-installation method — catch #9) | status: WAITING ON USER — (1) GoldHEN exact version string, (2) optional PC-side S4 inventory run. Nothing to run on the console until the S3 pkg ships.

## Summary
The S1v gating probe ran on the user's console and **PASSED all five steps on
the first try**: Vulkan instance + device, full capability dump, four-color
clear with byte-exact readback, a SPIR-V triangle presented ~8 s, and a clean
exit with the GREEN verdict frame. The console reports one physical device —
`PlayStation 4 Liverpool (RADV ORBIS) (RADV LIVERPOOL)`, Vulkan **1.3.359**,
driver 26.2.99, vendor 0x1002 — with 197 device extensions, `VK_KHR_swapchain`
and 1920x1080 FIFO presentation working through the headless-surface →
wsi_orbis → VideoOut path. **The graphics go/no-go question is answered: GO.**
Raw log banked at `docs/logs/S1v-run1-20261223.log`; SPIKES S1v and pivot catch
#1 updated; README status flipped. The user landed the staged CI workflow
themselves (0da7b0b, byte-identical to the staged copy) and both jobs are green;
the `Axiom-S1v` artifact from that run is exactly what they installed. The
remaining Phase S gates are S3 (TLS/C++ — go/no-go for the loader design) and
S4 (APK inventory, PC-side, no console). No Phase 1 work before S3 passes.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main` (not protected)
- Last commit: this handoff; before it: 4c5606e (user handoff edit), 0da7b0b
  (user landed `.github/workflows/build.yml` — byte-identical to the staged
  `docs/ci/build.yml.pending`), 592a2b2, 157c9fc, 12f7521, 2ffe9af, 4d7449b
  (inventory.sh), 9eec484 (S1v probe), ebdf437, f9821df, 44bef2b
- CI: workflow run 32 on 0da7b0b — job `build` success, job `s1v-vulkan`
  success; artifact `Axiom-S1v` (contains `IV0000-AXIS00002_00-VULKANS1V0000000.pkg`)
  is the pkg the console installed and ran. The 403 workflow-push saga is
  resolved and closed; `docs/ci/build.yml.pending` stays as the historical
  staging record (deleting it is optional).
- Pins unchanged: OpenOrbis SDK v0.5.4, orbis-compat 6922a7b6, kit 213b0c38,
  bundle orbis-mesa-1a59cc147b54 (docs/GRAPHICS.md §2).

## Files created or changed
- 2026-12-23 — `docs/SPIKES.md` (this commit) — S1v Result banked verbatim
  (device string, api/driver versions, heaps, format/mode, clear readback,
  frames presented, result block) and Decision = GO; pivot catch #1 flipped to
  RESOLVED; four observations added for later phases (device-local heap size,
  ETC2/ASTC absence, FIFO-only present, loader/device version gap).
- 2026-12-23 — `docs/logs/S1v-run1-20261223.log` (this commit) — the raw
  console log, banked unmodified as evidence (156 lines, result block intact).
- 2026-12-23 — `README.md` (this commit) — status line flipped to
  "S1v PASSED ... RADV proven on FW 13.52"; "nothing renders yet" paragraph
  corrected (a clear and a triangle do render now; the loader is next).
- 2026-12-23 — `HANDOFF.md` (this commit) — this rewrite.
- Earlier this session (2026-12-22/23, all pushed): 44bef2b GRAPHICS.md,
  f9821df PROJECT_SPEC, ebdf437 SPIKES/THIRD_PARTY, 9eec484 S1v probe,
  4d7449b inventory.sh, 2ffe9af/12f7521/592a2b2/157c9fc handoff + staged CI,
  0da7b0b/4c5606e user's manual landing.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| RADV runs on FW 13.52 (instance/device/clear/readback/triangle/present) | **VERIFIED (console 2026-12-23)** | S1v PASS, raw log `docs/logs/S1v-run1-20261223.log`; GREEN verdict frame; no crash dialog reported |
| S1v cross-builds in CI and produces the pkg | VERIFIED | Run 32, job `s1v-vulkan` success on 0da7b0b |
| S1v pkg installs and runs from `/data/pkg` (AXIS00002, CE-32957-6 rule) | VERIFIED (console) | Installed first try; 156-line log on the console |
| RADV exposes only ~1.3 GiB DEVICE_LOCAL (heap[1] 1322 MiB) vs 8 GiB console RAM | VERIFIED as measured; ceiling UNKNOWN | S1v log; whether more VRAM can be mapped via the winsys is an open question (see S1v observations) |
| Roblox's renderer pick (Vulkan vs GLES) and its checks | UNVERIFIED | `tools/inventory.sh` (S4) output is the first evidence |
| Roblox Android min spec: OS 8.0+, GLES 3.0+; no GLES2 requirement | VERIFIED | Help page 203625474 (GRAPHICS.md §0) |
| orbis-ports stack pins (compat 6922a7b6 / kit 213b0c38 / bundle orbis-mesa-1a59cc147b54) | VERIFIED | GRAPHICS.md §1.1/§2; console-validated by S1v |
| S1 Piglet probe: superseded; attempts 1–5 kept | VERIFIED (console) | SPIKES S1; attempt-4 run reproduced from uploaded S1.log |
| S3 (TLS/C++) still gating for Phase 1 | UNCHANGED, UNRUN | SPIKES S3 pending; S1v passing does not lift it |
| GoldHEN exact version string | UNVERIFIED | User item — read Settings > GoldHEN and report |
| OrbisNet plugin disabled; 192.168.43.1 payload sender identified | USER-CONFIRMED (2026-12-23) | User: "orbisnet is disabled"; the payload sender "is just how i install apps" (their own tooling). Catch #9 closed; the sprx's file state was not independently observed — banked as user report. Caution kept: don't run the sender during Axiom test sessions (it SIGILL-crashed GoldHENLoader twice, SPIKES S1) |

## What the user must do next
0. RESOLVED 2026-12-23 (user report): OrbisNet is disabled and the 192.168.43.1 payload sender is the user's own app-installation method ("the payload is just how i install apps"). The no-session-cookie gate is lifted. Remaining caution: don't run the payload sender during Axiom test sessions — those injections SIGILL-crashed GoldHENLoader threads twice (SPIKES S1, attempt 2) and pollute kernel-log evidence.
1. Optional, no console needed: run S4 — `bash tools/inventory.sh <dir-with-extracted-libs>` (Ubuntu: `sudo apt install binutils`; WSL fine). It writes `docs/S4-inventory-<ts>.txt` + a stdout summary. Paste back: the SUMMARY block, the ES3-ONLY list, the Vulkan-strings counts, the BMI2/AVX2/FMA3 numbers.
2. Report the GoldHEN version string from Settings > GoldHEN (exact text).
3. Nothing else on the console for now: the next console item is the **S3 pkg (AXIS00003)** — the TLS/C++ probe with an NDK-built guest `.so`. It gets authored and CI-built next; run it when it ships.

## Results received so far
- 2026-12-23 — user (chat): "orbisnet is disabled and the payload is just how i install apps" — closes catch #9: the `/data/OrbisNet/OrbisNet.sprx` plugin is disabled (user report; file state not independently observed) and the 192.168.43.1 payload sender is identified as the user's own app-installation tooling. The session-cookie gate is lifted; the don't-run-it-during-tests caution stays.
- 2026-12-23 — **S1v PASS (user console run)**: "everything installed successfully ... the vulkan probe showed grey and a rainbow triangle" — log matches: four gray clears (90 frames each, readback 4/4 byte-exact), triangle 480 frames (~8 s), GREEN verdict frame ~2 s, `=== AXIOM RESULT: S1v === PASS`, clean exit; no crash dialog reported. Raw log banked (`docs/logs/S1v-run1-20261223.log`).
- 2026-12-23 — phase-0 main app re-run (user): app.log PASS again (`2 CLEAN EXIT`); matches the banked result.
- 2026-12-23 — user landed the CI workflow by hand (0da7b0b, verbatim staging copy) after the session tool was refused ×3; both jobs green; the dispute over the refusal diagnosis stays recorded as UNCONFIRMED and is now moot.
- 2026-12-22 — S1 attempt 4 (user): CE-32957-6 fix console-confirmed; probe ran to `eglGetDisplay = EGL_NO_DISPLAY`; attempt-5 ladder will not be run (superseded).
- 2026-12-21 — S0 console profile (user): PS4 Slim/Belize, FW 13.52, GoldHEN "b19" (string UNVERIFIED), browser exploit semi-untethered, pkg-only via `/data/pkg`, FTP believed 2121.

## Decisions made
- Graphics GO recorded (2026-12-23): Vulkan via mesa-ps4 RADV is the proven path; Piglet stays dropped; no fallback work is triggered by S1v's result.
- Security item closed on the user's report (2026-12-23), not console-verified by us: OrbisNet disabled + payload sender identified as the user's own installer. Recorded with that caveat in SPIKES catch #9 and the Verified table.
- S1v raw console log committed at `docs/logs/` so SPIKES cites banked evidence; future console runs bank the same way.
- `docs/ci/build.yml.pending` kept as a historical staging record (its content landed verbatim as `.github/workflows/build.yml`); deletion optional, nothing references it.
- Next spike is S3 (TLS/C++), the last design-gating spike before Phase 1: guest x86_64 NDK `.so` (C++ exception, `thread_local`, `%fs:0x28` canary, pthread primitives, static constructors) + Orbis-side loader probe, TITLE_ID AXIS00003, own CI job. S1v's measured facts to respect: Orbis default thread stack 64 KiB vs RADV pipeline-compile needs ~72 KB (compile on main thread or raise the stack).
- A device-local VRAM ceiling probe (how much beyond 1322 MiB can be mapped/allocated) is queued as an S1v follow-up — needed before Roblox-sized memory budgets are planned, not before S3.

## Open questions and blockers
- Does Roblox pick its Vulkan renderer on this client, and what does it check? (S4 first, then observed behavior.)
- How much VRAM beyond the reported 1322 MiB DEVICE_LOCAL heap can RADV expose on this console? (S1v follow-up probe; matters at Phase 1+, not for S3.)

## Next stage plan
1. Author S3 (TLS/C++, gating): guest NDK `.so` + Orbis loader host (AXIS00003) + CI job that builds both; syntax/host checks like S1v; ship the pkg.
2. User runs S4 `inventory.sh` on their PC meanwhile (no console) and pastes the summary; bank it as SPIKES S4.
3. User runs the S3 pkg when it ships; bank the result; make the loader go/no-go decision (Phase 1 starts only on S3 PASS).
4. S1v follow-up (VRAM ceiling) scheduled after S3, before any memory-budget work.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK version: unknown (S4 pending)
