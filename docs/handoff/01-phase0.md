# HANDOFF

## Stage
Phase 0: Scaffolding and CI | status: IN PROGRESS

## Summary
Phase 0 scaffolding is being committed: docs (this file, README, PROJECT_SPEC,
SPIKES, THIRD_PARTY), CI workflow, build system (Makefile, src/main.cpp,
sce_sys note) and .gitignore. The full build was dry-run locally against the
real v0.5.4 toolchain archive before pushing (see SPIKES S6); CI has not run
yet at the time of this commit.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main` (freshly created by the first commit; repo was empty)
- Last commit: (this docs commit; final hashes recorded in the end-of-phase handoff)
- CI status: pending first run
- Toolchain tag: v0.5.4, asset `toolchain-llvm-18.tar.gz` (~152 MB, verified from the release page)

## Files created or changed
- `.gitignore` — blocks build output, guest binaries, secrets (committed first)
- `PROJECT_SPEC.md` — governing spec (verbatim copy of the user-provided spec)
- `README.md` — purpose, honest status, build steps, FTP layout, legal notice
- `docs/SPIKES.md` — S0–S6 question/method/result/decision template; S6 partially answered
- `THIRD_PARTY.md` — license inventory; Axiom license TBD
- `HANDOFF.md` — this file

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| v0.5.4 release asset list | VERIFIED | Release page fetched 2026-12-21: single asset `toolchain-llvm-18.tar.gz` |
| Archive layout (OpenOrbis/PS4Toolchain, bin/linux tools, link.x, crt1.o, populated hello_world sample) | VERIFIED | Archive downloaded and listed 2026-12-21 (see SPIKES S6) |
| clang/lld not bundled | VERIFIED | Archive contains no clang/lld binaries |
| Build + pkg pipeline end-to-end on Linux | VERIFIED | Local dry run 2026-12-21: build/eboot.bin (86 KB) + 5.8 MB pkg produced |
| PkgTool.Core needs invariant globalization + libssl 1.1 | VERIFIED | Local failure analysis + fix (SPIKES S6) |
| CI green on GitHub runner | UNVERIFIED | First push just happened; check Actions |
| pkg installs on PS4 with GoldHEN | UNVERIFIED | User must install and report (S0) |
| Returning from main() exits cleanly on Orbis | UNVERIFIED | hello_world sample loops forever; phase 0 binary returns 0 — S0 console run will show |

## What the user must do next
1. Watch the first GitHub Actions run for the initial commits; intermediate commits may be red (files landed incrementally) — only the final HEAD must be green.
2. Paste the Actions result (or run link) back to the session.
3. Prepare for S0: report PS4 firmware, GoldHEN version, how homebrew is launched.

## Results received so far
(none yet — no console outputs provided)

## Decisions made
- pkg.gp4 is generated at build time by create-gp4 (like the hello_world sample); it is gitignored, deviating from the spec's layout listing which showed it as a committed file.
- sce_sys binaries (icon0.png, about/right.sprx) and sce_module prx files are copied at build time from the toolchain's hello_world sample instead of being committed (keeps GPL/proprietary binaries out of the tree).
- TITLE_ID AXIM00001 / CONTENT_ID IV0000-AXIM00001_00-AXIOMPS400000000 chosen for the phase 0 package (sample's BREW00083 must not be reused).
- Makefile sets DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 for PkgTool.Core; CI installs libssl1.1 from a pinned URL (SPIKES S6).

## Open questions and blockers
- Axiom's own license is not chosen (blocks any GPL code reuse, incl. Cordial code and possibly the GPL-derived Makefile structure — see THIRD_PARTY.md).
- Whether the produced pkg installs and exits cleanly on the console (S0).

## Next stage plan
1. Confirm CI green on HEAD; fix if red.
2. Run S0 console profile (user) and record in HANDOFF.
3. Write the S1 Piglet probe test program (spikes/S1) — gating.

## Console profile
Firmware: unknown | GoldHEN: unknown | Launch method: unknown | Roblox APK version: unknown
