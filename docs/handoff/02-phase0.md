# HANDOFF

## Stage
Phase 0: Scaffolding and CI | status: WAITING ON USER

## Summary
Scaffolding committed: .gitignore (5ca770a), project docs (9d76998), build
system (6e213d5). The full build was dry-run locally against the real OpenOrbis
v0.5.4 release archive before pushing: eboot.bin (86 KB) and a signed 5.8 MB
.pkg were produced (see docs/SPIKES.md S6 for the PkgTool.Core fixes).
BLOCKED: `.github/workflows/build.yml` could not be committed — the GitHub
App lacks the `workflow` permission (403 on both the Contents and git data
APIs). Per spec 2A.6 the file is delivered to the user in full for a manual
commit or a permission fix. CI has not run yet (no workflow file on the repo).

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main` (repo was empty; committed directly to main — no branch protection present)
- Last commit: 6e213d5 (this handoff update is the commit right after it)
- CI status: NOT STARTED — no workflow file on the repo yet, so no Actions runs exist
- Toolchain tag: v0.5.4; release asset `toolchain-llvm-18.tar.gz` (~152 MB, verified via release page + full download)

## Files created or changed
- `.gitignore` (5ca770a) — blocks build outputs, guest binaries (.apk/.xapk/.so/.sprx/.prx/.sfo), secrets
- `PROJECT_SPEC.md` (9d76998) — governing spec, verbatim copy of the user-provided file (byte-identical, diff-checked)
- `README.md` (9d76998) — purpose, honest status, build steps, FTP layout, legal/account notice
- `docs/SPIKES.md` (9d76998) — S0–S6 question/method/result/decision records; S6 partially answered
- `THIRD_PARTY.md` (9d76998) — license inventory; Axiom's own license still unchosen
- `HANDOFF.md` (9d76998 → this commit) — status file; previous version archived at docs/handoff/01-phase0.md
- `Makefile` (6e213d5) — derived from hello_world sample; flags, link.x, crt1.o, fself/paid, sfo/gp4/pkg steps copied verbatim
- `src/main.cpp` (6e213d5) — phase 0 bring-up binary; stdout logging, exits cleanly; UDP logging deferred with explicit trap note
- `sce_sys/README.md` (6e213d5) — documents that sce_sys/sce_module binaries are copied from the toolchain sample at build time
- `.github/workflows/build.yml` — NOT COMMITTED (plugin permission blocker); full content delivered in chat for manual commit

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| v0.5.4 asset list (single asset `toolchain-llvm-18.tar.gz`) | VERIFIED | Release page fetched and asset downloaded 2026-12-21 |
| Archive layout (OpenOrbis/PS4Toolchain, bin/linux tools, link.x, crt1.o, populated hello_world sample, extra/setup-toolchain.sh) | VERIFIED | Archive downloaded and inspected 2026-12-21 |
| clang/lld not bundled with the release | VERIFIED | Archive contains no clang/lld binaries |
| Full build + packaging pipeline on Linux | VERIFIED | Local dry run 2026-12-21: eboot.bin 86 KB + 5.8 MB signed pkg (SPIKES S6) |
| PkgTool.Core needs invariant globalization + libssl 1.1 | VERIFIED | Failure analysis + fix (SPIKES S6) |
| CI green on GitHub runner | UNVERIFIED | BLOCKED: workflow file not committed (plugin lacks `workflow` permission) |
| pkg installs on PS4 with GoldHEN | UNVERIFIED | User must install and report (S0) |
| Returning from main() exits cleanly on Orbis | UNVERIFIED | hello_world sample loops forever; phase 0 binary returns 0 — S0 console run will show |
| Tabs in committed Makefile survived the push | UNVERIFIED | Local file has 28 tab-led recipe lines; a push-path regression is possible — check the blob on GitHub after the next session start |

## What the user must do next
1. Land the CI workflow — choose ONE:
   - Option A (recommended): GitHub → Settings → Applications → Installed GitHub Apps → open the app used by this assistant → make sure repository access includes `Axiom` and grant/confirm the `workflow` (and `contents`) permission; then tell the session to retry `phase0: add CI workflow`.
   - Option B (manual): create `.github/workflows/build.yml` in the repo with the exact content provided in the chat and commit with message `phase0: add CI workflow`.
2. After the workflow lands: open the Actions tab, let the build run, and paste the result (green/red + run link). If red, paste the failing step's log.
3. S0 console profile: report the PS4 firmware version, GoldHEN version, and how homebrew is launched (installed `.pkg` vs ELF-loader payload). Optionally `make -j` locally and install the produced pkg, then report what happens on screen.

## Results received so far
(none yet — no CI logs or console outputs provided)

## Decisions made
- pkg.gp4 generated at build time by create-gp4 (exactly like the hello_world sample), gitignored — deviates from the spec layout listing which showed it as a repo file; reason: the sample's own flow generates it and a committed gp4 would drift.
- sce_sys binaries (icon0.png, about/right.sprx) and sce_module prx files copied at build time from the toolchain's hello_world sample instead of committed (keeps GPL/proprietary binaries out of the tree).
- TITLE_ID AXIM00001 / CONTENT_ID IV0000-AXIM00001_00-AXIOMPS400000000 chosen (sample's BREW00083 must not be reused).
- Makefile sets DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 for PkgTool.Core; CI installs libssl1.1 from a pinned Ubuntu focal pool URL (SPIKES S6).
- Phase 0 binary logs to stdout only; UDP logging deferred with an explicit trap note in src/main.cpp (Orbis net init unverified).
- CI workflow commit attempted twice via two different API paths after the first 403; both rejected — per 2A.6 no further retries without a permission fix.

## Open questions and blockers
- BLOCKED: `.github/workflows/build.yml` cannot be written by the GitHub App (needs the `workflow` permission). User action required (see above).
- Axiom's own license is not chosen (blocks GPL code reuse incl. Cordial code; note about the GPL-derived Makefile structure in THIRD_PARTY.md).
- Whether the produced pkg installs and exits cleanly on the console (S0).

## Next stage plan
1. Land build.yml (user action), confirm CI green on HEAD; fix per log if red.
2. Record S0 console profile in HANDOFF.
3. Write spikes/S1 piglet probe test program (gating) — no further phases before S1/S3 results.

## Console profile
Firmware: unknown | GoldHEN: unknown | Launch method: unknown | Roblox APK version: unknown
