# HANDOFF

## Stage
Phase 1: Loader | status: **IN PROGRESS** | `src/loader.*` landed and CI-green; the S3
probe now runs through it and a console re-validation is pending | S3b PASSED (gate
lifted) | S4 complete + AVX2 follow-up (not proven) | S1v PASSED

## Summary
The S3 gate is lifted (S3b PASS on console: stable nonzero `%fs:0x28`, TLS destructors
2/3/4, all imports resolved). Phase 1 has started: the loader is now reusable code in
`src/loader.{h,cpp}` instead of living inside the S3 spike. It covers PT_LOAD mapping
(mmap, `sceKernelMmap` fallback), PT_DYNAMIC, PT_TLS + per-thread general-dynamic TLS,
both hash tables, RELA/JMPREL/RELR, DT_NEEDED, PT_GNU_RELRO, the module registry for
`dl_iterate_phdr`, and DT_INIT/`.init_array`. The S3 probe keeps only its bionic shims,
C++ TLS-destructor list, canary guard and tests. CI is green; the same probe must be
re-run on the console to prove the new loader path.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Latest **code** commit: `c9fec19` (Phase 1 loader in `src/`). CI run **51358340638**
  on it is green (all three jobs: `build`, `s1v-vulkan`, `s3-tls`),
  https://github.com/1ncb/Axiom/actions/runs/51358340638
- Toolchain: OpenOrbis SDK v0.5.4 (`toolchain-llvm-18.tar.gz`); Android NDK **r28c**
  for the S3 guest (android-23). Graphics pins unchanged (docs/GRAPHICS.md §2).
- S3 artifact from that run: pkg `IV0000-AXIS00003_00-TLSANDCPP0000000.pkg`, sha256
  `5c626f93a83ea876d251c60fe9dbf5adc8bd88131204658a4ea36e21072d0e9a`,
  6,619,136 bytes.

## Files created or changed
- 2026-12-23 — `src/loader.h`, `src/loader.cpp` — the Phase 1 guest ELF loader
  (mapping, dynamic section, hash lookup, relocations, TLS registry, RELRO,
  `dl_iterate_phdr` module list, initializers).
- 2026-12-23 — `spikes/S3/spike_s3.cpp` — now calls the loader; removed the duplicated
  in-probe loader and TLS block allocator (the C++ TLS-destructor list stays here).
- 2026-12-23 — `spikes/S3/Makefile` — compiles `src/loader.cpp` and defines
  `AXIOM_ORBIS=1` for the `sceKernelMmap` fallback.
- 2026-12-23 — `HANDOFF.md` (this rewrite; previous archived as
  `docs/handoff/10-phase1-loader-start.md`), `docs/SPIKES.md` (S3b note).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| S3 gate (TLS, C++, canary, pthread, ctor) | **PASSED (console)** | `docs/logs/S3-run2-20261223.log` |
| `src/loader` compiles and links in the Orbis build | **VERIFIED** | CI run 51358340638, jobs `s3-tls`/`build` success |
| Loader maps/relocates a real guest and finds exports | **VERIFIED host-side** | local smoke test on the S3 guest: GNU hash lookup, 1,688 relocations, TLS modid 1 |
| S3 probe still PASSes through the new loader | **UNVERIFIED** | needs the console re-run of `AXIS00003` |
| TPOFF64 (initial-exec TLS) | **NOT SUPPORTED** | loader fails it explicitly; not used by the S3 guest |
| Android packed RELA (`DT_ANDROID_RELA`) | **NOT SUPPORTED** | loader fails it explicitly; not used by the S3 guest |
| `libroblox.so` loads and its constructors finish | **NOT YET** | needs the user's APK libraries on the console path |
| AVX2 is behind cpuid dispatch | **NOT PROVEN** | `docs/S4-avx2-dispatch-20261223.md` |
| RADV runs on FW 13.52 | **VERIFIED (console)** | S1v PASS |

## What the user must do next
1. Download artifact **`Axiom-S3`** from
   https://github.com/1ncb/Axiom/actions/runs/51358340638 (6,619,136 bytes; sha256
   `5c626f93a83ea876d251c60fe9dbf5adc8bd88131204658a4ea36e21072d0e9a`).
2. Install `IV0000-AXIS00003_00-TLSANDCPP0000000.pkg` from `/data/pkg` (it replaces the
   previous S3 install) and launch **"Axiom S3 TLS C++ Probe"**.
3. Paste back the `=== AXIOM RESULT: S3 ===` block from `/data/axiom/logs/S3.log`
   (plus `last_step.txt` if it does not exit by itself). Expected: PASS again, now
   through `src/loader.cpp`.

## Results received so far
- 2026-12-23 — **S3b PASS (user console run)**: canary stable, TLS destructors 2/3/4,
  all checks ok; raw log `docs/logs/S3-run2-20261223.log`.
- 2026-12-23 — S3 run 1 FAIL (canary zero, TLS destructors 0/0/0); diagnosed and fixed.
- 2026-12-23 — S4 (host-side): Vulkan renderer confirmed, 0 ES3-only GL, AVX2 risk.
- 2026-12-23 — **S1v PASS (user console run)**: clears byte-exact, SPIR-V triangle,
  GREEN verdict, clean exit.

## Decisions made
- **GO for Phase 1** (S3 gate lifted).
- The loader is reusable code in `src/`; the S3 probe remains the console test harness
  because its test library is console-proven.
- TPOFF64 and Android packed RELA fail explicitly rather than misbehaving silently;
  they are the next loader items when a guest needs them.
- AVX2 risk stays **open**: do not claim Jaguar safety from static analysis.

## Open questions and blockers
- Console re-run of the S3 probe through `src/loader` (the immediate validation).
- Then `libroblox.so`: needs the user's extracted APK libraries staged for a console run.
- TPOFF64 / Android packed RELA support (only if the real guest uses them).
- Are the AVX2 clusters really dispatched at runtime? (not proven)
- Does Roblox choose Vulkan at runtime? How much VRAM beyond 1322 MiB can RADV expose?
- Exact GoldHEN version string and the APK version (user items).

## Next stage plan
1. User re-runs `AXIS00003`; if PASS, the loader path is console-validated.
2. Add the Phase 1 harness for `libroblox.so` (embed or stage the user's libraries) and
   drive constructors to completion with zero trap calls.
3. Fill the remaining loader gaps as the real guest demands them (TPOFF64, Android
   packed RELA, more bionic shims in Phase 2).

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK version: unknown (S4 libraries identified by sha256; APK build not captured)
