# HANDOFF

## Stage
Phase S: S1 Piglet probe (gating) — probe written and CI-built | status: WAITING ON USER

## Summary
Phase 0 is COMPLETE (AC met) and archived at docs/handoff/02-phase0.md. Since
that handoff: the user landed `.github/workflows/build.yml` (a0f43a3, CI green
from run 1) and chose GPL-3.0 (LICENSE, fd6b14b; recorded in THIRD_PARTY.md,
f8df445). Verified on GitHub: the committed Makefile blob kept its 28 tab-led
lines, and CI produces the signed pkg artifact. This session wrote the gating
S1 Piglet probe (spikes/S1: source, Makefile, README), dry-run built it
locally against the real v0.5.4 archive (eboot.bin 620 KB, signed pkg 6.6 MB),
and wired `make all` to build it so CI ships both pkgs in the artifact.
S1 and S0 now need console runs from the user. No further phases start before
the S1 go/no-go decision (and S3 later) is recorded.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main` (not protected)
- Last commit: 6ad0b91 (this handoff update is the commit right after it)
- CI status: GREEN on every commit this session — runs 4/5/6 success for 9917327/51de0b4/ebe689d (https://github.com/1ncb/Axiom/actions/runs/50759977365, 50761100530, 50761608691); check-runs for bdb0bf4 (probe wiring, first CI build of the probe pkg) and 6ad0b91 (HEAD before this handoff) both completed/success. The Actions runs-list endpoint served a stale cache during the session; check-runs per commit were used as the source of truth.
- Toolchain tag: v0.5.4; asset `toolchain-llvm-18.tar.gz` (single release asset, discovered at run time by CI)

## Files created or changed
- `THIRD_PARTY.md` (f8df445) — Axiom license recorded as GPL-3.0 (user's fd6b14b); GPL-derived Makefile note updated; Cordial reuse now license-compatible.
- `.gitignore` (9917327) — added `spikes/*/sce_sys/`, `spikes/*/sce_module/` (root-anchored patterns did not cover spike dirs).
- `spikes/S1/README.md` (9917327) — what the probe tests, build options, run steps, exactly what to paste back.
- `spikes/S1/Makefile` (51de0b4) — derived from samples/piglet + hello_world packaging; libs `-lc -lkernel -lc++ -lSceSysmodule -lSceSystemService -lScePigletv2VSH -lScePrecompiledShaders`; piglet sample's PAID 0x3800000000000035 + AUTHINFO verbatim; TITLE_ID AXIM00S01, CONTENT_ID IV0000-AXIM00S01_00-SPIKES1000000000 (36 chars).
- `spikes/S1/spike_s1.cpp` (ebe689d) — the probe (see SPIKES S1 "Prepared"); blob verified byte-identical to the locally build-tested file.
- `Makefile` (bdb0bf4) — `all: app spike-S1`; spike-S1 target runs `make -C spikes/S1` and copies the probe pkg into build/ so the CI artifact ships both pkgs.
- `docs/SPIKES.md` (6ad0b91) — S1 marked "prepared, not run" with full pattern notes; archive entries for samples/piglet discovery, header/stub symbol verification, liborbis no-patching finding, and the local probe build.
- `HANDOFF.md` + `docs/handoff/02-phase0.md` (this commit) — status reset for the S1 wait.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| CI green on HEAD and produces artifacts | VERIFIED | Actions runs 1–6 success; check-runs success on bdb0bf4 and 6ad0b91 |
| Committed Makefile blobs keep real tabs | VERIFIED | raw blob of root Makefile (fd6b14b) = 28 tab-led lines/5995 bytes; spikes/S1/Makefile (51de0b4) = 28 tab-led lines/6059 bytes |
| Pushed spike_s1.cpp equals the build-tested file | VERIFIED | raw blob diffed byte-identical against the local file that compiled clean |
| S1 probe compiles+links+packages on Linux | VERIFIED | Local dry run 2026-12-21 vs real v0.5.4 archive: eboot.bin 620 KB, signed pkg 6.6 MB (SPIKES archive note) |
| CI builds the probe pkg via `make all` | VERIFIED | check-runs success on bdb0bf4 (upload step has if-no-files-found: error); expect 2 pkgs in the artifact |
| Piglet flow (sandbox prefix, sceKernelLoadStartModule, scePigletSetConfigurationVSH, EGL, OrbisPglWindow) | VERIFIED (as API facts) | Read from v0.5.4 archive: samples/piglet source, include/orbis/Pigletv2VSH.h, EGL/eglplatform.h, lib/*.so stub symbols; NOT yet executed on a console |
| liborbis does NOT patch Piglet after loading | VERIFIED (source read) | orbisdev/liborbis liborbisGl/source/orbisGl.c (master d0b11bd) — spec's "patching" claim not confirmed; see SPIKES |
| UDP broadcast logging reaches a PC listener | UNVERIFIED | Probe reports udp_sent/udp_err in its summary; user run will show |
| /data/axiom/spike_s1.log writable by a homebrew pkg | UNVERIFIED | Probe reports file status in its summary |
| Sandbox module prefix `/<sandboxword>/common/lib/` resolves on GoldHEN | UNVERIFIED | Probe falls back to /system/common/lib/ and logs every attempt |
| libSceShaccVSH.sprx loads from userland | UNVERIFIED | Probe attempts load from both prefixes and logs results |
| ES3 context / runtime GLSL compile under Piglet | UNVERIFIED | Steps 9–10 of the probe answer this on the console |
| Probe pkg installs on PS4; returning from main() exits to dashboard | UNVERIFIED | User run (also answers the phase-0 clean-exit question) |
| S0 console profile (FW, GoldHEN, launch method) | UNVERIFIED | Asked again below; still unknown |

## What the user must do next
1. Download the CI artifact: GitHub → Actions → latest green run → Artifacts → `Axiom` (zip). It should contain two pkgs: the main app (IV0000-AXIM00001_00-...) and the probe (IV0000-AXIM00S01_00-SPIKES1000000000.pkg). If only one pkg is inside, say so.
2. Start a UDP listener on a PC on the same LAN as the PS4: `nc -kulw2 9023 | tee s1-capture.txt` (traditional) or `nc -ku -l 9023 | tee s1-capture.txt` (OpenBSD) or `socat -u udp-recv:9023 - | tee s1-capture.txt`. Skip if none available — the log file is the fallback.
3. Install `IV0000-AXIM00S01_00-SPIKES1000000000.pkg` the way you normally install homebrew pkgs, then launch the "Axiom S1 Piglet Probe" bubble.
4. Watch the screen: four full-screen gray steps dark→light (0x33, 0x66, 0x99, 0xFF), each ~1.5 s, then the app should exit to the dashboard by itself.
5. Paste back: (a) the nc capture or the file `/data/axiom/spike_s1.log` (via your FTP homebrew) — at minimum the `[S1] RESULT: ...` and `[S1] channels: ...` lines; (b) whether the four gray screens appeared; (c) whether it exited to the dashboard by itself. If nothing was captured at all, say exactly that.
6. S0 profile: firmware version, GoldHEN version, and how you launch homebrew (installed .pkg vs ELF-loader payload). Optionally also install/run the main app pkg and report what it does.

## Results received so far
(none yet — no CI artifact listing or console outputs provided by the user)

## Decisions made
- S1 probe pattern follows the toolchain's own samples/piglet (not liborbis): sandbox prefix via sceKernelGetFsSandboxRandomWord + sceKernelLoadStartModule, scePigletSetConfigurationVSH with the sample's config values, plain EGL 1.4 flow, OrbisPglWindow native window. No post-load patching (liborbis source shows none).
- Probe tries runtime GLSL (ES 1.00 + 300 es) AND a precompiled glShaderBinary control, because the sample only exercises glShaderBinary ("format 0 which is PSSL") — this splits the shader-path question in one console run.
- ES3 attempted as a separate context (EGL_CONTEXT_CLIENT_VERSION 3) since no GLES3 headers/stubs ship with v0.5.4; ES3-only functions are NOT called.
- Logging triplicated: stdout + UDP broadcast 255.255.255.255:9023 (no console IP needed; direct IP optional via AXIOM_S1_LOG_IP) + /data/axiom/spike_s1.log; unverified channels self-report.
- Probe gets its own TITLE_ID (AXIM00S01) so it installs beside the main app instead of overwriting it; uses the piglet sample's PAID/AUTHINFO verbatim (GPU-using app) vs hello_world's PAID for the main app.
- Root `make all` now builds the probe too, so the CI artifact ships both pkgs and the user needs no local toolchain.
- GPL-3.0 recorded as Axiom's license (user's own commit); Cordial code reuse is now license-compatible but nothing copied yet.

## Open questions and blockers
- S1 console results pending (gating — no Phase 1 work before the go/no-go).
- S0 console profile pending (asked since phase 0).
- If all three log channels fail on console, a fourth channel (e.g. on-screen encoded output or a different transport) will be added before re-running.

## Next stage plan
1. Record the user's S1 output in docs/SPIKES.md (Result + go/no-go Decision for the graphics path) and the S0 profile in HANDOFF.
2. If S1 says go: write the S2 RWX spike and the S3 TLS/C++ spike test programs (S3 is the second gate) following the same pattern.
3. If S1 says no-go on any axis (module load, context, GLSL, rasterization), stop and present options to the user per spec section 9.

## Console profile
Firmware: unknown | GoldHEN: unknown | Launch method: unknown | Roblox APK version: unknown
