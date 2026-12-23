# HANDOFF

## Stage
Phase 1: Loader | status: **IN PROGRESS** | `src/loader.*` is console-validated (S3
probe PASS through it); next is loading `libroblox.so` | S3b PASSED (gate lifted) | S4
complete + AVX2 follow-up (not proven) | S1v PASSED

## Summary
The Phase 1 loader in `src/loader.{h,cpp}` has now run on the console: the S3 probe
rebuilt against it returned **PASS** with the loader's own lines in the log (mapping,
GNU-hash symbol lookup, TLS modid/offset, `PT_GNU_RELRO protected (0x8000 bytes)`), the
canary stable and nonzero, TLS destructors 2/3/4, and `unresolved=0 trap_calls=0`. So
mapping, relocation, TLS, RELRO, `dl_iterate_phdr`, `.init_array` and the bionic shim
path are proven together. What remains in Phase 1 is the real guest: load
`libroblox.so` and get its static constructors to finish with zero trap calls. TPOFF64
and Android packed RELA are still explicit failures until a guest needs them.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Latest **code** commit: `c9fec19` (Phase 1 loader in `src/`). CI run **51358340638**
  on it is green (all three jobs: `build`, `s1v-vulkan`, `s3-tls`),
  https://github.com/1ncb/Axiom/actions/runs/51358340638
- The docs commits after it are documentation-only and change no artifacts.
- Toolchain: OpenOrbis SDK v0.5.4 (`toolchain-llvm-18.tar.gz`); Android NDK **r28c**
  for the S3 guest (android-23). Graphics pins unchanged (docs/GRAPHICS.md §2).
- Pkg that was run: `IV0000-AXIS00003_00-TLSANDCPP0000000.pkg`, sha256
  `5c626f93a83ea876d251c60fe9dbf5adc8bd88131204658a4ea36e21072d0e9a`,
  6,619,136 bytes (artifact `Axiom-S3`).

## Files created or changed
- 2026-12-23 — `docs/logs/S3-run3-20261223.log` — console log of the S3 probe running
  through `src/loader.cpp` (PASS).
- 2026-12-23 — `docs/SPIKES.md` — S3b follow-up: Phase 1 loader path console-validated.
- 2026-12-23 — `HANDOFF.md` (this rewrite; previous archived as
  `docs/handoff/11-phase1-loader-console.md`).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| S3 gate (TLS, C++, canary, pthread, ctor) | **PASSED (console)** | `docs/logs/S3-run2-20261223.log` |
| Phase 1 loader end to end (map, relocs, TLS, RELRO, phdr, init) | **PASSED (console)** | `docs/logs/S3-run3-20261223.log` |
| `src/loader` compiles and links in the Orbis build | **VERIFIED** | CI run 51358340638 |
| TPOFF64 (initial-exec TLS) | **NOT SUPPORTED** | loader fails it explicitly; not used by the S3 guest |
| Android packed RELA (`DT_ANDROID_RELA`) | **NOT SUPPORTED** | loader fails it explicitly; not used by the S3 guest |
| `libroblox.so` loads and its constructors finish | **NOT YET** | needs the user's APK libraries staged for a console run |
| AVX2 is behind cpuid dispatch | **NOT PROVEN** | `docs/S4-avx2-dispatch-20261223.md` |
| RADV runs on FW 13.52 | **VERIFIED (console)** | S1v PASS |

## What the user must do next
Nothing right now. The next console item is a Phase 1 `libroblox.so` harness. It needs
the user's extracted APK libraries staged (they are never committed to the repo), so
the next handoff will list exactly which files and where.

## Results received so far
- 2026-12-23 — **Phase 1 loader PASS (user console run)**: S3 probe through
  `src/loader.cpp`; `docs/logs/S3-run3-20261223.log`.
- 2026-12-23 — **S3b PASS (user console run)**: `docs/logs/S3-run2-20261223.log`.
- 2026-12-23 — S3 run 1 FAIL (canary zero, TLS destructors 0/0/0); diagnosed and fixed.
- 2026-12-23 — S4 (host-side): Vulkan renderer confirmed, 0 ES3-only GL, AVX2 risk.
- 2026-12-23 — **S1v PASS (user console run)**: SPIR-V triangle, GREEN verdict.

## Decisions made
- **Phase 1 loader path is validated on the console**; the remaining Phase 1 work is
  the real guest (`libroblox.so`) and its constructor run.
- TPOFF64 and Android packed RELA fail explicitly rather than misbehaving silently;
  they are added only when a real guest needs them.
- AVX2 risk stays **open**: do not claim Jaguar safety from static analysis.

## Open questions and blockers
- Loading `libroblox.so`: staging the user's libraries, DT_NEEDED module set, shim
  coverage, constructor completion with zero trap calls.
- TPOFF64 / Android packed RELA support (only if the real guest uses them).
- Are the AVX2 clusters really dispatched at runtime? (not proven)
- Does Roblox choose Vulkan at runtime? How much VRAM beyond 1322 MiB can RADV expose?
- Exact GoldHEN version string and the APK version (user items).

## Next stage plan
1. Build the Phase 1 harness for `libroblox.so` and list what the user must stage.
2. Run it on the console: all constructors finish, zero stubs called.
3. Fill loader gaps as the real guest demands them, then move to Phase 2 shims.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK version: unknown (S4 libraries identified by sha256; APK build not captured)
