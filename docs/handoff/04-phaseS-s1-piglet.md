# HANDOFF (ARCHIVE — superseded 2026-12-23 by the graphics pivot; the live handoff is HANDOFF.md at the repo root. Kept verbatim: this was the working handoff from the CE-32957-6 fix through the S1 attempt-4/5 Piglet work. Note that its "Stage"/"Results" predate the pivot: the attempt-5 ladder pkg it waits on was never run — see docs/SPIKES.md S1.)

## Stage
Phase S: S1 Piglet probe (gating) — install refusal ROOT-CAUSED in attempt 3 (CE-32957-6 = BGFT invalid content id: spike TITLE_ID format); fixed pkg committed, needs console run | phase-0 main app PASSED on console | status: WAITING ON USER (attempt-3 run of the FIXED probe pkg IV0000-AXIS00001_00-SPIKES1000000000.pkg)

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

Attempt-2 console report processed (2026-12-22): the S1 probe pkg was REFUSED
AGAIN, again with no installer error text and no downloaded pkg size, so the
cause stays UNVERIFIED and NOTHING was changed in the packaging — there is no
justified fix to make without the error text. The retrofitted phase-0 main
app, however, ran to completion on the console: /data/axiom/logs/app.log
holds the full PASS run (10 lines, file=ok, err=0, === AXIOM RESULT: app ===
PASS) and last_step.txt holds "2 CLEAN EXIT". Phase-0's "does a minimal pkg
install and run at all" and "does return 0 exit cleanly under GoldHEN" are
now answered on real hardware. The user-reported "crash" is contradicted by
the app's own log; the app is screen=off by design (it prints nothing on
screen), so a silent quick exit looks like a crash from the dashboard. If a
crash dialog really appeared, it would be post-main teardown — its exact text
is requested below; the phase-0 binary itself reached end of main and shut
the logger down cleanly.

The kernel log from the same session (PS4KLOG.txt) contains ZERO AXIM process
events and no installer activity (its capture window does not cover either
the install attempts or the app launch), but it DOES contain two SIGILL crash
reports that are NOT Axiom: GoldHEN's payloader accepted two 16396-byte
BIN-format payloads from 192.168.43.1 over TCP, and both injected
GoldHENLoader threads died with a privileged-instruction fault inside
ScePartyDaemon (pids 859 and 902); the system killed and relaunched NPXS21002
each time. Axiom is pkg-only and ships no payloads (S0 decision). Whatever
sent those payloads (192.168.43.x is an Android hotspot subnet — most likely
an app on the user's phone) is foreign to this project: identify it and stop
it before attempt 3, both because it crashes a system daemon twice per
session and because it contaminates any future kernel-log evidence.

Attempt-3 console report processed (2026-12-22): the probe pkg was refused a
third time via GoldHEN's native installer, and the error text was FINALLY
captured: **CE-32957-6**. That maps to `SCE_BGFT_ERROR_INVALID_CONTENTID`
(0x80990055, PSDevWiki Error Codes) — BGFT rejected the package's
content-id FORMAT, not its integrity (so transfer corruption and size are
ruled out). The kernel log of this session (klog_1797928142806.txt) finally
covers the install attempt itself: GoldHEN debug settings → `id_pkginstaller`
→ `id_install` scenes, two `SceAppInst`/`SceBgft` install calls, zero AXIM
process events (the pkg never launched — refusal at registration). Cross-
checking every metadata string against known-installing packages: the main
app's `AXIM00001` and the toolchain sample's `BREW00083` (both install)
match the TITLE_ID shape `[A-Z]{4}[0-9]{5}` (CUSA00000-style); the probe's
`AXIM00S01` puts a letter inside the digit block — the single format
violation in the whole pkg. The 16-char entitlement tail is free-form
(three installing pkgs use three different tail shapes). FIX COMMITTED: the
spike TITLE_ID scheme is now `AXIS0nnnn` (S1 = `AXIS00001`, content id
`IV0000-AXIS00001_00-SPIKES1000000000`), zero other packaging changes, and
the fixed metadata was verified locally against the real v0.5.4 archive with
the exact CI packaging flow (builds clean, metadata consistent, structurally
identical to the known-good main pkg). Full reasoning in docs/SPIKES.md S1.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main` (not protected)
- Last commit: 08934a3 (this handoff is the commit right after it)
- CI status: GREEN on every commit through 5c199571 (verified via the commit
  checks page for e3025c2/3c42b48 and after every push via the workflow badge
  `https://github.com/1ncb/Axiom/actions/workflows/build.yml/badge.svg` —
  "build - passing"; the Actions REST API is rate-limited for anonymous calls
  from this network, so per-commit check-run JSON could not be fetched; same
  page-based method as the previous session). Re-verify the badge after
  pushing this handoff.
- Toolchain tag: v0.5.4; asset `toolchain-llvm-18.tar.gz` (single release
  asset, discovered at run time by CI)
- Local build re-verified against the real v0.5.4 archive (clang 19 + lld 19,
  libssl1.1 for PkgTool): both pkgs build clean (6.6 MB each). Pushed blobs
  were diffed byte-identical against the build-tested files. Two follow-up
  commits (308303a, 5f43ea0) were needed to restore the S1 Makefile AUTHINFO
  hex to the sample's verbatim 254-char value after a transcription slip;
  HEAD carries the verified value.

## Files created or changed
- 2026-12-22 (attempt 3) — `spikes/S1/Makefile` — THE FIX: TITLE_ID
  AXIM00S01 → AXIS00001, CONTENT_ID → IV0000-AXIS00001_00-SPIKES1000000000
  (BGFT rejects title segments that break `[A-Z]{4}[0-9]{5}` with
  CE-32957-6; constraint documented in the Makefile comment). Plus
  `spikes/S1/README.md` (new pkg name + reason), `docs/SPIKES.md` (attempt-3
  result + diagnosis + fix), `HANDOFF.md` (this commit). No other packaging
  change; the flow was re-verified locally against the real v0.5.4 archive.
- 2026-12-22 — `HANDOFF.md` + `docs/SPIKES.md` (this commit) — attempt-2
  console report recorded: S1 refused again (no error text, no size — cause
  still UNVERIFIED, no packaging change made); phase-0 retrofitted run PASSED
  with clean exit (app.log + last_step.txt evidence); kernel-log SIGILL
  crashes identified as foreign GoldHEN payload injections (not Axiom);
  /data/axiom/logs/ writability now VERIFIED. No code changes.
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
| GoldHEN version string "b19" | UNVERIFIED | Exact string from Settings > GoldHEN still not provided; the kernel log carries no GoldHEN version banner |
| GoldHEN FTP server on port 2121 | UNVERIFIED | User to check in the FTP app (no FTP lines in the kernel log window) |
| GoldHEN pkg-install route (/data/pkg + menu path) | UNVERIFIED | User to confirm on console |
| FW 13.52 × OpenOrbis v0.5.4 compatibility (stubs, NIDs, module locations) | UNVERIFIED | S1 must report what it actually finds, verbatim |
| S1 probe pkg refuses to install — cause | VERIFIED (2026-12-22, attempt 3) | Installer error text finally captured: CE-32957-6 = SCE_BGFT_ERROR_INVALID_CONTENTID (0x80990055, PSDevWiki) — BGFT rejected the content-id FORMAT; the only violation in the pkg is TITLE_ID AXIM00S01 (letter inside the `[A-Z]{4}[0-9]{5}` digit block; AXIM00001 and sample BREW00083 both install) |
| Fixed S1 metadata (AXIS00001) packages correctly | VERIFIED (local repro) | Real v0.5.4 archive, exact CI packaging flow: builds a 6,619,136-byte pkg with consistent gp4/sfo metadata, structurally identical to the known-good main pkg (same flow, only the strings differ) |
| Fixed S1 pkg installs and runs on the console | UNVERIFIED | Attempt 3 (next user run) |
| Phase-0 build-1 crash on boot | SUPERSEDED (2026-12-22) | Retrofitted binary ran to completion: app.log PASS + last_step.txt "2 CLEAN EXIT"; if a crash dialog still appeared, capture its exact text |
| axiom_log.h compiles and links into both pkgs | VERIFIED | Local build vs real v0.5.4 archive + CI green on 3c42b48/5f43ea0/4d44c2d |
| Pushed blobs equal the locally build-tested files | VERIFIED | git blob diffs: byte-identical (cpp/Makefile/README/main.cpp) |
| /data/axiom/logs/ writable by a homebrew pkg | VERIFIED (2026-12-22 console run) | app.log written: file=ok, 10 lines, err=0; last_step.txt updated per step |
| UDP via /data/axiom/log_target.txt reaches a PC listener | UNVERIFIED | Not configured in the run (log header: udp=off, target=n/a) |
| On-screen step/result text renders on Piglet (glScissor/glClear font) | UNVERIFIED | S1 has not run yet |
| S7: official client = GNM (libSceGnmDriver + libSceVideoOut, no Piglet/Shacc; NP-auth modules present) | VERIFIED (user-run `readoelf -d`) | Recorded in SPIKES S7; dump stays out of the repo |
| PkgTool.Core Linux requirements + workarounds | VERIFIED | SPIKES S6; Makefile sets invariant flag, CI installs libssl1.1 |
| Piglet flow as API facts (sample order, config values, EGL) | VERIFIED (source-read only) | v0.5.4 samples/piglet + headers; still not executed on a console |
| GoldHENLoader SIGILL crashes are foreign payload injections, not Axiom | VERIFIED (kernel log) | PS4KLOG.txt: two crash reports, proc ScePartyDaemon (pids 859/902), thread GoldHENLoader, right after two 16396-byte BIN payloads from 192.168.43.1; Axiom ships no payloads |
| Sender of the 192.168.43.1 payloads | UNVERIFIED | No payload was accepted in the attempt-3 session (no SIGILL pair), but the foreign /data/OrbisNet/OrbisNet.sprx plugin is still installed and phoned home again (klog first line: "[app] connecting 10.200.84.128:3232" — different IP than attempt 2); remove it from /data/OrbisNet/ |
| pkg-installer refusal observable in a kernel log | OBSERVED (2026-12-22) | klog_1797928142806.txt covers the attempt: GoldHEN debug settings → id_pkginstaller/id_install scenes, two SceAppInst/SceBgft install calls, zero AXIM processes — pkg never launched (refusal at registration, consistent with CE-32957-6) |

## What the user must do next
0. After every full reboot, re-run the browser jailbreak (semi-untethered), then start GoldHEN's FTP server (believed port 2121 — check your FTP app).
1. THE PKG CHANGED in this commit: the probe is now `IV0000-AXIS00001_00-SPIKES1000000000.pkg` (new TITLE_ID `AXIS00001` — the old `AXIM00S01` breaks BGFT's content-id format check, CE-32957-6). Download the FRESH CI artifact from the latest green run (Actions → Artifacts → `Axiom`), and delete the old probe pkg from your PC and from `/data/pkg/` on the console so they can't be mixed up. The main app pkg is unchanged — no re-install needed.
2. Optional live UDP: start a listener on the PC — `nc -ku -l 9023 | tee s1-capture.txt` or `socat -u udp-recv:9023 - | tee s1-capture.txt` — and upload a one-line file `/data/axiom/log_target.txt` containing your PC's IP (e.g. `192.168.1.50:9023`) via FTP.
3. IMPORTANT: do NOT run any payload-sender app toward the console during the whole test session, and find out what sent payloads from 192.168.43.1 in the last session (phone app?). Axiom is pkg-only; those injections crashed GoldHEN's loader inside ScePartyDaemon twice.
4. FTP the probe pkg (`IV0000-AXIS00001_00-SPIKES1000000000.pkg`) to `/data/pkg/` on the console in BINARY/raw mode (verify the file size on the console matches the PC byte-for-byte), then install it from GoldHEN's menu — the same native installer that reported CE-32957-6. If it STILL refuses: write down the EXACT error text (a photo is fine) and the size it reports.
5. Launch the "Axiom S1 Piglet Probe" bubble. Watch the screen: step names appear as text once the GL context is up (`2 DIR ENUM` ... `13 SUMMARY`), four gray flashes during the readback step, then `=== AXIOM RESULT: S1 ===` held ~8 s, then it should exit to the dashboard by itself.
6. Fetch `/data/axiom/logs/S1.log` over FTP (also `/data/axiom/logs/last_step.txt` if it died mid-run).
7. Paste back: the `=== AXIOM RESULT: S1 ===` block; what you saw on screen; the exact installer error text + pkg size (if refused); the exact GoldHEN version string from Settings > GoldHEN; the FTP port and menu path you used; what app sent payloads from 192.168.43.1 (if you know).
8. Main app: it already PASSED on 2026-12-22 (app.log + last_step.txt prove a clean exit; it shows nothing on screen by design, so the quick silent exit to the dashboard is normal). Re-run it only if you actually saw a crash dialog last time — then note the dialog's exact text and fetch `/data/axiom/logs/app.log` + `last_step.txt` again.

## Results received so far
- 2026-12-22 — S1 attempt 3 (user): the probe pkg was refused a third time via GoldHEN's native installer, WITH the error text finally captured: CE-32957-6. Kernel log of the session (klog_1797928142806.txt) covers the install attempt (goldhen_debug_settings → id_pkginstaller → id_install scenes, two SceAppInst/SceBgft sync calls, no AXIM process events — never launched). CE-32957-6 = SCE_BGFT_ERROR_INVALID_CONTENTID (0x80990055); diagnosis + fix recorded in SPIKES S1: TITLE_ID AXIM00S01 breaks the [A-Z]{4}[0-9]{5} content-id title-segment shape every known-installing pkg follows; spike ids moved to AXIS0nnnn (S1 = AXIS00001, content id IV0000-AXIS00001_00-SPIKES1000000000), zero other packaging changes, fixed metadata re-packaged locally against the real v0.5.4 archive. No payloader/SIGILL pair this session; the OrbisNet plugin still connects out at boot (first line: "[app] connecting 10.200.84.128:3232").
- 2026-12-21 — S0 profile (user): PS4 Slim, codename Belize, FW 13.52. GoldHEN "b19" (UNVERIFIED; public evidence points to 2.4b18.x). Jailbreak: browser exploit, semi-untethered, re-run after every reboot. Homebrew: installed pkgs only. FTP believed on port 2121 (UNVERIFIED). Console may stay offline from Sony; FTP over LAN assumed. Test programs may write only under /data/axiom/.
- 2026-12-21 — S1 attempt 1 (user): `IV0000-AXIM00S01_00-SPIKES1000000000.pkg` refuses to install. No probe step ran; exact error text and downloaded pkg size not yet captured.
- 2026-12-21 — phase-0 follow-up (user): the main app pkg installs but crashes on boot; no log was captured (that build wrote to stdout only).
- 2026-12-21 — S7 (user, `readoelf -d` on the official Roblox PS4 client CUSA06122 dump): GNM — imports `libSceGnmDriver.prx` + `libSceVideoOut.prx`; no `libScePigletv2VSH`/`libSceShaccVSH` in NEEDED; also `libSceNpAuth.prx`/`libSceNpManager.prx`/`libSceSigninDialog.prx` (PSN-auth wall). No positive or negative evidence on Piglet + Roblox GLES; S1 remains the source of truth.
- 2026-12-22 — S1 attempt 2 (user): the probe pkg refused to install again; installer error text and downloaded pkg size again not provided, so the cause stays UNVERIFIED. A kernel log from the session (PS4KLOG.txt, ~38 min window) contains no AXIM00001/AXIM00S01 process events and no installer activity — the refusal itself was not observed. Unidentified first line "[app] connecting 192.168.43.226:3232" (192.168.43.x = Android hotspot subnet).
- 2026-12-22 — phase-0 follow-up (user): the retrofitted main app ran to completion: /data/axiom/logs/app.log (10 lines, file=ok udp=off target=n/a screen=off cap=300; STEP 1 BOOT -> STEP 2 CLEAN EXIT; === AXIOM RESULT: app === PASS; shutdown line err=0) + last_step.txt "2 CLEAN EXIT". Phase-0 questions 1 and 2 answered on console (pkg installs and runs; return 0 exits cleanly). The reported "crash" is contradicted by the app's own log; screen=off means no on-screen output by design.
- 2026-12-22 — kernel log (user): two SIGILL crash reports, both proc ScePartyDaemon, thread GoldHENLoader, reason "privileged instruction fault", each immediately after `[GoldHEN] <payloader>` accepted a 16396-byte BIN-format payload from 192.168.43.1 over TCP (pids 859 and 902); NPXS21002 was killed and relaunched by the system both times. GoldHEN Plugins Loader loaded /data/OrbisNet/OrbisNet.sprx ("Hello GoldHEN User :)!"). No GoldHEN version banner in the log. Both crashes are foreign to Axiom (pkg-only, no payloads); sender unidentified.

## Decisions made
- 2026-12-22 (attempt 3): the ONLY packaging change ever justified by evidence — spike TITLE_ID/CONTENT_ID moved to the AXIS0nnnn scheme (`AXIS00001`) because BGFT validates the content-id title segment as `[A-Z]{4}[0-9]{5}` and refused `AXIM00S01` with CE-32957-6. The entitlement tail stays `SPIKES1000000000` (free-form: three installing pkgs use three different tail shapes). Constraint documented in the S1 Makefile comment so the old id never comes back.
- Logging rules implemented as a header-only shared header `src/axiom_log.h` (plain C, no SDL, no new link dependencies) so every spike and later phase can include it directly.
- UDP switched from LAN broadcast (255.255.255.255:9023) to the explicit target in `/data/axiom/log_target.txt`; log files moved to `/data/axiom/logs/` with `last_step.txt` breadcrumbs; every channel fails soft and self-reports.
- S1 on-screen text drawn with a 3x5 bitmap font via glScissor/glClear on the probe's own EGL surface — no font file, no texture, no new module — satisfying "draw the step and result on screen when a display path is available".
- S1 directory listing now packs ALL entries into long lines (12-line cap per dir) so "list the real module directory contents" is honored inside the 300-line log budget.
- Phase-0 main app retrofitted too: the crash-on-boot becomes diagnosable on the next run.
- UNVERIFIED discipline kept: GoldHEN "b19", FTP port 2121, installer menu path, and 13.52 × v0.5.4 compatibility are recorded but no code or instruction assumes them; S1 must report verbatim error codes.
- Rejected: starting S2/S3 or any Phase 1 work (S1 is gating); adding SDL-PS4 to the probe (unnecessary dependency); guessing a fix for the install refusal (no error text yet).
- 2026-12-22: attempt 2 processed with ZERO packaging changes. The same flow's main pkg installs and runs, so the flow is not wholesale broken; the refusal candidates remain (a) transfer corruption (FTP mode / truncated file), (b) wrong install route, (c) installer quirk on 13.52, (d) probe-specific metadata/self fields — and only the verbatim installer error text can rank them.
- 2026-12-22: the two SIGILL crashes recorded as foreign payload injections; payload-sender use flagged to the user as out-of-project interference to be identified and disabled before attempt 3.

## Open questions and blockers
- ANSWERED (attempt 3): the probe pkg refusal was BGFT rejecting the content-id FORMAT (CE-32957-6) because the spike TITLE_ID `AXIM00S01` breaks `[A-Z]{4}[0-9]{5}`. Remaining: does the FIXED probe pkg (`AXIS00001`) install and run on this console — the next user run answers that. Still open from earlier: exact GoldHEN version string (Settings > GoldHEN), FTP port, and removal of the foreign `/data/OrbisNet/OrbisNet.sprx` plugin + identification of whatever sent payloads from 192.168.43.1 (it did not inject in the attempt-3 session but is still installed and still connects out at boot).
- Did the main app actually show a crash dialog on 2026-12-22, or did the silent screen=off exit just look like one? If a dialog appeared, its exact text is needed (the app itself reached end of main and shut the logger down cleanly).
- Exact GoldHEN version string ("b19" vs 2.4b18.x) — still needed; the kernel log carries no version banner.
- What sent the two 16396-byte payloads from 192.168.43.1, and can it be disabled for the next session?
- Whether Piglet even exists and loads on FW 13.52 — S1's module listing + verbatim error codes answer this; nothing else may be assumed.

## Next stage plan
1. Wait for the attempt-3 output: S1.log / last_step.txt, exact installer error text, pkg size + SHA-256, GoldHEN string, FTP port + menu path, payload-sender identification.
2. If the pkg still refuses to install before the probe can run, debug packaging/installer first (guided by the error text this time); the probe gates nothing until it actually runs once.
3. If S1 runs: fill its Result + go/no-go Decision; if go, prepare the S2 RWX and S3 TLS/C++ spike programs (still no Phase 1).

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu (route UNVERIFIED) | Roblox APK version: unknown (S4 pending)
