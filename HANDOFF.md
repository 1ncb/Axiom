# HANDOFF

## Stage
Phase S: S1 Piglet probe (gating) — attempt 1 failed (pkg refused to install); logging retrofit done | status: WAITING ON USER

## Summary
Phase 0 is COMPLETE (AC met) and archived at docs/handoff/02-phase0.md; the
previous handoff (probe written, CI green, waiting for console results) is
archived at docs/handoff/03-phaseS.md. This session processed the user's
first console report: the S1 probe pkg REFUSES TO INSTALL, and the main app
pkg installs but CRASHES ON BOOT (no logs — that build only wrote to stdout).
Recorded in docs/SPIKES.md: S0 console profile (PS4 Slim/Belize, FW 13.52,
GoldHEN "b19" UNVERIFIED, browser exploit semi-untethered, pkg-only delivery
via /data/pkg), the S1 attempt-1 failure, and S7 (official Roblox PS4 client
survey: GNM, no Piglet — no reference either way, S1 stays the source of
truth). Per the new logging rules, wrote src/axiom_log.h (file
/data/axiom/logs/<name>.log fsynced per line, UDP to /data/axiom/log_target.txt,
/data/axiom/logs/last_step.txt crash breadcrumb, on-screen hook, one compact
=== AXIOM RESULT === block, 300-line cap, writes only under /data/axiom/) and
retrofitted BOTH the S1 probe and the phase-0 main app with it. README now
carries the S0 profile and the new data layout. Install-and-run steps for
this exact console setup are below; S1 is still gating, no Phase 1 work.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main` (not protected)
- Last commit: 4d44c2d + 350c7da (this handoff is the commit right after it)
- CI status: GREEN on every commit this session. Verified via the commit
  checks page (e3025c2, 3c42b48) and after every push via the workflow badge
  `https://github.com/1ncb/Axiom/actions/workflows/build.yml/badge.svg`
  ("build - passing") — the Actions REST API is rate-limited for anonymous
  calls from this network, so per-commit check-run JSON could not be fetched;
  same page-based method as the previous session.
- Toolchain tag: v0.5.4; asset `toolchain-llvm-18.tar.gz` (single release
  asset, discovered at run time by CI)
- Local build re-verified against the real v0.5.4 archive (clang 19 + lld 19,
  libssl1.1 for PkgTool): both pkgs build clean (6.6 MB each). Pushed blobs
  were diffed byte-identical against the build-tested files. Two follow-up
  commits (308303a, 5f43ea0) were needed to restore the S1 Makefile AUTHINFO
  hex to the sample's verbatim 254-char value after a transcription slip;
  HEAD carries the verified value.

## Files created or changed
- `docs/SPIKES.md` (e3025c2) — S0 Result/Decision filled (UNVERIFIED flags on GoldHEN string, FTP port, installer menu path, 13.52 × v0.5.4); S1 attempt-1 result (install refused, cause UNVERIFIED, attempt-2 checks listed); new S7 section (official-client survey); archive notes for the logging retrofit.
- `src/axiom_log.h` (3c42b48, new) — shared header-only console logging per the rules: FTP path printed at start, /data/axiom/logs/<name>.log with fflush+fsync per line, UDP to the address in /data/axiom/log_target.txt (optional), last_step.txt breadcrumb per step, screen callback hook, === AXIOM RESULT === block, 300-line soft cap, /data/axiom-only writes, all channels fail soft.
- `spikes/S1/spike_s1.cpp` + `spikes/S1/Makefile` + `spikes/S1/README.md` (d59da83, AUTHINFO restored in 5f43ea0) — probe retrofitted to axiom_log.h (log moved to /data/axiom/logs/S1.log; UDP via log_target.txt replaces LAN broadcast; step names + result drawn on-screen through the probe's own EGL surface with a 3x5 scissor-rect bitmap font; verdict PASS/FAIL/INCONCLUSIVE with key values); Makefile adds -I../../src; README updated (channels, run steps, paste-back list).
- `src/main.cpp` (4d44c2d) — phase-0 binary routed through axiom_log.h so the next crash leaves a last_step.txt breadcrumb and a result block.
- `README.md` (350c7da) — Console requirements replaced with the S0 profile; Runtime data layout adds /data/axiom/logs/ + log_target.txt; status line says Phase S; license line corrected (GPL-3.0 was already chosen in fd6b14b).
- `docs/handoff/03-phaseS.md` (new) — archive of the previous handoff, per protocol.
- `HANDOFF.md` (this commit).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| S0 profile: PS4 Slim (Belize), FW 13.52, browser exploit semi-untethered, homebrew as installed pkgs | VERIFIED (user report) | Recorded in SPIKES S0 / README / this file |
| GoldHEN version string "b19" | UNVERIFIED | Exact string from Settings > GoldHEN requested below |
| GoldHEN FTP server on port 2121 | UNVERIFIED | User to check in the FTP app |
| GoldHEN pkg-install route (/data/pkg + menu path) | UNVERIFIED | User to confirm on console |
| FW 13.52 × OpenOrbis v0.5.4 compatibility (stubs, NIDs, module locations) | UNVERIFIED | S1 must report what it actually finds, verbatim |
| S1 probe pkg refuses to install — cause | UNVERIFIED | Exact installer error text + pkg file size not yet provided; no fix will be guessed |
| Main app pkg crashes on boot — location | UNVERIFIED | No log existed; retrofitted binary's app.log + last_step.txt will answer |
| axiom_log.h compiles and links into both pkgs | VERIFIED | Local build vs real v0.5.4 archive + CI green on 3c42b48/5f43ea0/4d44c2d |
| Pushed blobs equal the locally build-tested files | VERIFIED | git blob diffs: byte-identical (cpp/Makefile/README/main.cpp) |
| /data/axiom/logs/ writable by a homebrew pkg | UNVERIFIED | Next console run (self-reported by axiom_log channel status line) |
| UDP via /data/axiom/log_target.txt reaches a PC listener | UNVERIFIED | Next console run (optional channel) |
| On-screen step/result text renders on Piglet (glScissor/glClear font) | UNVERIFIED | Next console run |
| S7: official client = GNM (libSceGnmDriver + libSceVideoOut, no Piglet/Shacc; NP-auth modules present) | VERIFIED (user-run `readoelf -d`) | Recorded in SPIKES S7; dump stays out of the repo |
| PkgTool.Core Linux requirements + workarounds | VERIFIED | SPIKES S6; Makefile sets invariant flag, CI installs libssl1.1 |
| Piglet flow as API facts (sample order, config values, EGL) | VERIFIED (source-read only) | v0.5.4 samples/piglet + headers; still not executed on a console |

## What the user must do next
0. After every full reboot, re-run the browser jailbreak (semi-untethered), then start GoldHEN's FTP server (believed port 2121 — check your FTP app).
1. Download the CI artifact: GitHub → Actions → latest green run → Artifacts → `Axiom` (zip). Unzip on the PC; it should contain both pkgs (main app `IV0000-AXIM00001_00-...` and probe `IV0000-AXIM00S01_00-SPIKES1000000000`). Note the probe pkg's file size.
2. Optional live UDP: start a listener on the PC — `nc -ku -l 9023 | tee s1-capture.txt` or `socat -u udp-recv:9023 - | tee s1-capture.txt` — and upload a one-line file `/data/axiom/log_target.txt` containing your PC's IP (e.g. `192.168.1.50:9023`) via FTP.
3. FTP the probe pkg to `/data/pkg/` on the console, then install it from GoldHEN's menu. If the installer refuses again: note the EXACT error text and the pkg file size from step 1.
4. Launch the "Axiom S1 Piglet Probe" bubble. Watch the screen: step names appear as text once the GL context is up (`2 DIR ENUM` ... `13 SUMMARY`), four gray flashes during the readback step, then `=== AXIOM RESULT: S1 ===` held ~8 s, then it should exit to the dashboard by itself.
5. Fetch `/data/axiom/logs/S1.log` over FTP (also `/data/axiom/logs/last_step.txt` if it died mid-run).
6. Paste back: the `=== AXIOM RESULT: S1 ===` block; what you saw on screen; the exact installer error text + pkg size (if refused); the exact GoldHEN version string from Settings > GoldHEN.
7. Main app (optional but useful): install the other pkg the same way, launch it, and fetch `/data/axiom/logs/app.log` + `last_step.txt` even if it crashes — the breadcrumb shows the furthest step reached.

## Results received so far
- 2026-12-21 — S0 profile (user): PS4 Slim, codename Belize, FW 13.52. GoldHEN "b19" (UNVERIFIED; public evidence points to 2.4b18.x). Jailbreak: browser exploit, semi-untethered, re-run after every reboot. Homebrew: installed pkgs only. FTP believed on port 2121 (UNVERIFIED). Console may stay offline from Sony; FTP over LAN assumed. Test programs may write only under /data/axiom/.
- 2026-12-21 — S1 attempt 1 (user): `IV0000-AXIM00S01_00-SPIKES1000000000.pkg` refuses to install. No probe step ran; exact error text and downloaded pkg size not yet captured.
- 2026-12-21 — phase-0 follow-up (user): the main app pkg installs but crashes on boot; no log was captured (that build wrote to stdout only).
- 2026-12-21 — S7 (user, `readoelf -d` on the official Roblox PS4 client CUSA06122 dump): GNM — imports `libSceGnmDriver.prx` + `libSceVideoOut.prx`; no `libScePigletv2VSH`/`libSceShaccVSH` in NEEDED; also `libSceNpAuth.prx`/`libSceNpManager.prx`/`libSceSigninDialog.prx` (PSN-auth wall). No positive or negative evidence on Piglet + Roblox GLES; S1 remains the source of truth.

## Decisions made
- Logging rules implemented as a header-only shared header `src/axiom_log.h` (plain C, no SDL, no new link dependencies) so every spike and later phase can include it directly.
- UDP switched from LAN broadcast (255.255.255.255:9023) to the explicit target in `/data/axiom/log_target.txt`; log files moved to `/data/axiom/logs/` with `last_step.txt` breadcrumbs; every channel fails soft and self-reports.
- S1 on-screen text drawn with a 3x5 bitmap font via glScissor/glClear on the probe's own EGL surface — no font file, no texture, no new module — satisfying "draw the step and result on screen when a display path is available".
- S1 directory listing now packs ALL entries into long lines (12-line cap per dir) so "list the real module directory contents" is honored inside the 300-line log budget.
- Phase-0 main app retrofitted too: the crash-on-boot becomes diagnosable on the next run.
- UNVERIFIED discipline kept: GoldHEN "b19", FTP port 2121, installer menu path, and 13.52 × v0.5.4 compatibility are recorded but no code or instruction assumes them; S1 must report verbatim error codes.
- Rejected: starting S2/S3 or any Phase 1 work (S1 is gating); adding SDL-PS4 to the probe (unnecessary dependency); guessing a fix for the install refusal (no error text yet).

## Open questions and blockers
- Why does the probe pkg refuse to install while the main app pkg (same packaging flow, same tool) installs? Need the exact installer error text, the pkg file size as downloaded, and confirmation of the /data/pkg route + menu path. (Candidates — corrupted download, wrong install route, 13.52-specific installer behavior — all UNVERIFIED.)
- Where does the main app crash on boot? The retrofitted binary's app.log + last_step.txt will answer.
- Exact GoldHEN version string ("b19" vs 2.4b18.x) — needed before trusting any GoldHEN-version-specific behavior.
- Whether Piglet even exists and loads on FW 13.52 — S1's module listing + verbatim error codes answer this; nothing else may be assumed.

## Next stage plan
1. Wait for the user's attempt-2 output (S1.log / last_step.txt, installer error text, pkg size, GoldHEN string) and record it in SPIKES.md S1.
2. If the pkg still refuses to install before the probe can run, debug packaging/installer first (guided by the user's error text); the probe gates nothing until it actually runs once.
3. If S1 runs: fill its Result + go/no-go Decision; if go, prepare the S2 RWX and S3 TLS/C++ spike programs (still no Phase 1).

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu (route UNVERIFIED) | Roblox APK version: unknown (S4 pending)
