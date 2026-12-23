# HANDOFF

## Stage
Phase S pivoted: S1v Vulkan probe (gating) — probe + docs + S4 tool committed; s1v-vulkan CI job WRITTEN but the workflow file is BLOCKED from pushing (GitHub App lacks the workflows permission; staged at docs/ci/build.yml.pending) HUMAN HERE, NO IT DOESNT. I HAVE NO IDEA WHAT THIS NODEL IS ON ABOUT | S1 SUPERSEDED with results kept | phase-0 main app PASSED on console | status: WAITING ON USER (land the CI file → run S1v pkg → paste results)

## Summary
Graphics plan pivoted per the user brief: Piglet dropped, Vulkan via mesa-ps4's
RADV. Candidate research done from source; the orbis-ports stack chosen and
pinned; docs/GRAPHICS.md is the graphics authority (44bef2b). Spec/README/
SPIKES/THIRD_PARTY updated (f9821df, ebdf437): GLES2-mandatory claim corrected
(help page: Android 8.0+, GLES 3.0 minimum), Phase 3's dlopen("libvulkan.so")
reversal recorded, S1 marked SUPERSEDED (attempts 1–5 kept verbatim), the 10
pivot catches recorded with per-item status, THIRD_PARTY inventory rewritten.
S1v probe written at spikes/S1v (AXIS00002, IV0000-AXIS00002_00-VULKANS1V0000000):
instance+device, full extension/feature/limit/format/heap logging, four-color
clear + byte-verified readback, one SPIR-V triangle, clean exit; built on the
pinned orbis-ports stack; syntax-checked against the Khronos headers (9eec484).
S4 tools/inventory.sh written (4d7449b). BLOCKER: .github/workflows/build.yml
(the s1v-vulkan job) was refused twice by GitHub with 403 "Resource not
accessible by integration" — every non-workflow push in the same session
succeeded, so the GitHub App is missing the workflows permission. The file is
staged verbatim at docs/ci/build.yml.pending; land it (two options below)
before S1v can be built/downloaded. Old handoff archived at
docs/handoff/04-phaseS-s1-piglet.md.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main` (not protected)
- Last commit: this handoff; before it: 4d7449b (inventory.sh), 9eec484 (S1v
  probe), ebdf437 (SPIKES+THIRD_PARTY), f9821df (spec+README), 44bef2b (GRAPHICS.md)
- CI status: UNVERIFIED for all 2026-12-23 commits — check the badge
  (https://github.com/1ncb/Axiom/actions/workflows/build.yml/badge.svg) after
  landing the CI file. The Phase 0 `build` job is byte-identical to the flow
  that was green through 9f5c0055; the s1v-vulkan job cannot run until its
  workflow file lands.
- Toolchain tag: v0.5.4 (asset `toolchain-llvm-18.tar.gz`), unchanged for the
  build job; the s1v-vulkan job pins the orbis-ports stack
  (compat 6922a7b6, kit 213b0c38, bundle orbis-mesa-1a59cc147b54).

## Files created or changed
- 2026-12-23 — `HANDOFF.md` + `docs/handoff/04-phaseS-s1-piglet.md` (this commit) —
  handoff rewritten for the pivot state; previous handoff archived verbatim.
- 2026-12-23 — `docs/ci/build.yml.pending` (this commit) — verbatim staging copy
  of the s1v-vulkan workflow (push to .github/workflows/ is blocked by App
  permissions; move it or grant the permission, then delete this copy).
- 2026-12-23 — `tools/inventory.sh` (4d7449b) — S4: PC-side APK inventory
  (DT_NEEDED, undefined symbols vs the ES2 list, Vulkan strings, entry points,
  BMI2/AVX2/FMA3 with %ymm-gated AVX2 detection). Validated on synthetic ELFs
  (ES3 import flagged; AVX1-only binary NOT flagged; true-AVX2 flagged).
- 2026-12-23 — `spikes/S1v/{spike_s1v.c,tri.vert,tri.frag,CMakeLists.txt,README.md}`
  (9eec484) — the gating Vulkan probe; every vk call checked via VK_TRY with
  verbatim VkResult and a goto-done result block (go rule: no fallbacks).
- 2026-12-23 — `docs/{GRAPHICS.md,SPIKES.md,THIRD_PARTY.md}`, `PROJECT_SPEC.md`,
  `README.md` (44bef2b, f9821df, ebdf437) — pivot research + spec/README/
  spikes/third-party updates; stale Piglet/GLES statements fixed outside
  archives and past results (swept 2026-12-23; src/main.cpp clean; S1 dir and
  Makefile comments kept as past results).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Roblox Android min spec: OS 8.0+, OpenGL ES 3.0+; no GLES2 requirement | VERIFIED | Help page article 203625474 fetched verbatim 2026-12-22 (GRAPHICS.md §0) |
| Roblox Android ships a Vulkan renderer (since 2018) | VERIFIED | Kapoulkine 2020 article snippet + 2021 engine talk; selection logic itself UNVERIFIED |
| Which checks make the client pick Vulkan vs GLES | UNVERIFIED | Nothing read states the rule; tools/inventory.sh output is the first evidence (S4) |
| orbis-ports stack pins (compat 6922a7b6 / kit 213b0c38 / mesa-ps4 1a59cc1 = bundle orbis-mesa-1a59cc147b54) | VERIFIED | Repos + releases read from source 2026-12-22 (GRAPHICS.md §1.1/§2) |
| orbis-ports RADV runs on FW 13.52 | UNVERIFIED | No candidate documents a firmware; only S1v on this console answers it |
| S1v probe compiles (host syntax check vs Khronos headers) | VERIFIED | gcc -fsyntax-only -Wall -Wextra clean on spike_s1v.c |
| S1v cross-builds in CI and produces the pkg | UNVERIFIED | Blocked on landing .github/workflows/build.yml (workflows permission) |
| S1v installs, runs, PASSes on the console | UNVERIFIED | Next user run; go rule = all five steps |
| S1 Piglet probe: results incl. CE-32957-6 fix | VERIFIED (console) | SPIKES S1 attempts 1–5 kept verbatim; second uploaded run reproduced attempt 4 |
| S3 (TLS/C++) still gating for Phase 1 | UNCHANGED | SPIKES S3 pending; graphics results do not lift it |
| /data/OrbisNet/OrbisNet.sprx removed; 192.168.43.1 payload sender identified | UNVERIFIED | Still the user's item (catch #9) — confirm BEFORE the next console test |

## What the user must do next
0. BEFORE any console test: confirm the foreign plugin `/data/OrbisNet/OrbisNet.sprx` is deleted from `/data/OrbisNet/` and that whatever sent payloads from 192.168.43.1 (Android hotspot subnet) is identified and stopped. Do not put any session cookie on the console before both are dealt with.
1. LAND THE CI FILE (one of):
   a. Grant the GitHub App the workflows permission: GitHub → Settings → Applications → the Axiom-connected GitHub App → Repository permissions → Workflows → Read and write (org repo may need an admin), then tell me to retry the push; OR
   b. Apply it yourself:
   ```bash
   git clone https://github.com/1ncb/Axiom && cd Axiom
   mkdir -p .github/workflows
   git mv docs/ci/build.yml.pending .github/workflows/build.yml   # or: mv && git add
   git commit -m "ci: land s1v-vulkan workflow (staged copy moved)" && git push
   ```
2. Check CI: both jobs (`build`, `s1v-vulkan`) should go green. If s1v-vulkan fails, paste the failing step's log. Download artifact **`Axiom-S1v`** → contains `IV0000-AXIS00002_00-VULKANS1V0000000.pkg` (and eboot.bin). The Phase 0 artifact (`Axiom`) is unchanged — no reinstall needed.
3. Optional, no console: run S4 — `bash tools/inventory.sh <dir-with-extracted-libs>` (Ubuntu: `sudo apt install binutils`; WSL fine). It writes `docs/S4-inventory-<ts>.txt` + a stdout summary. Paste back: the SUMMARY block, the ES3-ONLY list, the Vulkan-strings counts, the BMI2/AVX2/FMA3 numbers.
4. Console test (after step 0): re-run the browser jailbreak, start GoldHEN's FTP (port believed 2121), FTP the S1v pkg to `/data/pkg` in BINARY mode (verify byte size), install from GoldHEN's menu (same installer that reported CE-32957-6 before — capture exact text + size if it refuses).
5. Launch **"Axiom S1v Vulkan Probe"**. Expected on screen: four gray flashes (~1.5 s each), then an RGB triangle on dark blue (~8 s), then a full-screen **GREEN** frame ≈ PASS or **RED** ≈ FAIL, then it exits to the dashboard. (If a crash dialog appears AFTER the verdict frame, note its exact text — known teardown quirk on other consoles (CE-34878-0); the result block is already fsynced.)
6. Fetch `/data/axiom/logs/S1v.log` (and `/data/axiom/logs/last_step.txt` if it died mid-run). Optional live tail: put your PC IP in `/data/axiom/log_target.txt` and run `nc -ku -l 9023`.
7. Paste back: the `=== AXIOM RESULT: S1v ===` block; exactly what you saw on screen (four flashes? triangle? green or red?); the installer error text + pkg size if refused; the GoldHEN version string from Settings > GoldHEN; confirmation of step 0.

## Results received so far
- 2026-12-22 — S1 attempt 4 (user): fixed pkg AXIS00001 installed and launched (CE-32957-6 fix console-confirmed); probe ran to eglGetDisplay = EGL_NO_DISPLAY and exited cleanly. A second run (uploaded S1.log, sandbox word 7BWgDhAvZh) reproduced attempt 4 exactly. Full record: SPIKES S1 (SUPERSEDED).
- 2026-12-22 — phase-0 main app (user): installed, ran to completion, clean exit (app.log PASS, last_step "2 CLEAN EXIT").
- 2026-12-21 — S0 console profile (user): PS4 Slim/Belize, FW 13.52, GoldHEN "b19" (string UNVERIFIED), browser exploit semi-untethered, pkg-only via /data/pkg, FTP believed 2121.
- 2026-12-22/23 — pivot executed PC-side: research + docs + S1v probe + S4 tool (no console claims made).

## Decisions made
- Pivot to Vulkan through mesa-ps4's RADV on the pinned orbis-ports stack (docs/GRAPHICS.md §2). ps4-kit = documented runner-up (second toolchain, no prebuilt Mesa); OrbisDevKit = 404, Zink deferred. Alternatives rejected: staying on Piglet (S1 blocked at eglGetDisplay + ES3 spec gap), orbis-sdk bundle (not public as "orbsdk").
- Phase 0 build kept intact byte-for-byte; S1v lives in its own CMake target and CI job.
- S1 marked SUPERSEDED (results kept incl. CE-32957-6 lesson); the attempt-5 ladder pkg will not be run.
- S1v design: TITLE_ID AXIS00002 under the [A-Z]{4}[0-9]{5} rule; log cap 600; grays for format-order-proof readback; verdict via final green/red frame; return-0 exit (console-proven here) with the CE-34878-0 divergence documented in the source header.
- go rule honored in code: every vk call is VK_TRY-checked, failures log the verbatim VkResult and stop — no in-probe fallbacks.

## Open questions and blockers
- BLOCKER: .github/workflows/build.yml push refused (GitHub App lacks workflows permission; 403 on git/trees twice; non-workflow pushes fine). Fix via permission grant or manual move (step 1).
- Does Roblox pick its Vulkan renderer on this client, and what does it check? (S4 first, then observed behavior.)
- OrbisNet.sprx + 192.168.43.1 payload sender still unresolved (catch #9).
- FW 13.52 × RADV unproven until S1v passes; nothing may claim 13.52 support before that.
- GoldHEN exact version string still unconfirmed; FTP port still believed 2121.

## Next stage plan
1. Land the CI file (user), verify both jobs green, download Axiom-S1v.
2. User runs S1v on the console; bank the result block verbatim; fill SPIKES S1v Result/Decision (go/no-go for the graphics path).
3. If S1v PASS: start S3 (TLS/C++, still gating for the loader) — no Phase 1 work before S3 passes. If S1v FAIL: report the exact VkResult and stop (no fallbacks), decide next step with the user.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Roblox APK version: unknown (S4 pending)
