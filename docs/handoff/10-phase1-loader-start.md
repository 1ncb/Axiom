# HANDOFF

## Stage
Phase 1: Loader | status: **IN PROGRESS** | S3b PASSED on console 2026-12-23 (S3 gate
lifted) | S4 APK inventory complete + AVX2 dispatch follow-up (not proven) | S1v
Vulkan probe PASSED

## Summary
S3b (the fixed TLS/C++ probe, `AXIS00003`) ran on the console and returned **PASS**:
`%fs:0x28` is nonzero and stable on main and worker threads, `thread_local` destructors
ran 2/3/4 as expected, the constructor and `.init_array` are real, and every import
resolved (`unresolved=0 trap_calls=0`). The S3 gate is lifted, so Phase 1 (the full ELF
loader) has started: the next increment moves the loader out of the S3 spike into
`src/loader.*` and drives the same console-proven S3 test library through it.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Latest **code** commit: `ed25477` (S3b host shims). CI run **51354429746** on it is
  green (all three jobs), https://github.com/1ncb/Axiom/actions/runs/51354429746
- Toolchain: OpenOrbis SDK v0.5.4 (`toolchain-llvm-18.tar.gz`); Android NDK **r28c**
  for the S3 guest (android-23). Graphics pins unchanged (docs/GRAPHICS.md §2).
- S3b artifact `Axiom-S3` (the pkg that passed): sha256
  `1c75971e25eec4ed8f39f1ac2666d946faa55dc85f8e74c549de6e25c8460585`,
  6,619,136 bytes.

## Files created or changed
- 2026-12-23 — `docs/logs/S3-run2-20261223.log` — raw console log of the passing S3b run.
- 2026-12-23 — `docs/SPIKES.md` — S3b result PASS and the GO decision for Phase 1.
- 2026-12-23 — `HANDOFF.md` (this rewrite; previous archived as
  `docs/handoff/09-phaseS-s3b.md`).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| S3 gate (TLS, C++, canary, pthread, ctor) | **PASSED (console)** | `docs/logs/S3-run2-20261223.log`; all result keys ok, unresolved=0 |
| Per-thread canary at `%fs:0x28` | **VERIFIED (console)** | main `0xc36c8f75bdb8d200`; workers distinct and stable |
| `thread_local` destructors at thread/main exit | **VERIFIED (console)** | 2/3/4 as expected |
| Phase 1 loader in `src/` | **NOT YET** | next increment |
| AVX2 is behind cpuid dispatch | **NOT PROVEN** | `docs/S4-avx2-dispatch-20261223.md`: 0 same-fn/caller/2-hop guards |
| RADV runs on FW 13.52 | **VERIFIED (console)** | S1v PASS, `docs/logs/S1v-run1-20261223.log` |
| GoldHEN exact version string | UNVERIFIED | user item |
| Roblox APK version | UNKNOWN | not captured with the extracted libraries |

## What the user must do next
Nothing right now. The next console item is a Phase 1 probe build; when it is ready it
will be listed here with its artifact and TITLE_ID.

## Results received so far
- 2026-12-23 — **S3b PASS (user console run)**: canary stable, TLS destructors 2/3/4,
  all checks ok; raw log `docs/logs/S3-run2-20261223.log`.
- 2026-12-23 — S3 run 1 FAIL (canary zero, TLS destructors 0/0/0) and its diagnosis;
  fixed in S3b.
- 2026-12-23 — S4 (host-side): Vulkan renderer confirmed, 0 ES3-only GL, AVX2 risk.
- 2026-12-23 — **S1v PASS (user console run)**: clears byte-exact, SPIR-V triangle,
  GREEN verdict, clean exit.

## Decisions made
- **GO for Phase 1** (S3 gate lifted by S3b PASS).
- The loader is being moved into `src/` as reusable code; the S3 probe stays the test
  harness because its test library is console-proven.
- AVX2 risk stays **open**: static analysis does not prove dispatch; do not claim
  Jaguar safety.

## Open questions and blockers
- Phase 1 loader feature set (RELR, Android RELA, TPOFF64, static TLS, NEEDED modules).
- Are the AVX2 clusters really dispatched at runtime? (needs a console SIGILL probe)
- Does Roblox actually choose Vulkan on this client at runtime?
- How much VRAM beyond the reported 1322 MiB DEVICE_LOCAL heap can RADV expose?
- Exact GoldHEN version string and the APK version (user items).

## Next stage plan
1. Implement `src/loader.*` (Phase 1 loader) and drive the S3 guest through it in the
   S3 host probe; CI builds, then a console run re-validates the same PASS.
2. Then load `libroblox.so` and get all static constructors to finish with zero stubs
   called (the Phase 1 acceptance criterion).
3. Keep the AVX2 question open until a console SIGILL probe exists.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK version: unknown (S4 libraries identified by sha256; APK build not captured)
