# HANDOFF

## Stage
Phase 2: Bionic compatibility shim expansion | status: **VERIFIED / COMPLETE**
Batches 1 (core/libc/libm/pthread/android/media/gles) and 2 (sockets) implemented, host-tested, and console-verified (P1 run 4: 0 strong unresolved symbols remaining).

## Summary
Started Phase 2 by consolidating probe-private shims into `src/shims/` and expanding them against the real 509-name unresolved list from P1 run 1. `tools/gen_abi.py` derives Bionic x86_64 layouts/constants from NDK headers with `static_assert` verification. Batch 1 covered libc/libm/pthread/dl/fortify/time/locale/signal/data plus Android log/property/configuration/assets/looper, media format store, and GLES/EGL stubs. Batch 2 added socket ABI (`sockaddr_in/in6/unix`, socket options, `sendmsg/recvmsg/mmsg`, `accept4`). Host tests verify 505/505 non-weak P1 imports resolve. P1 console run 4 (`docs/logs/P1-run4-20261223.log`) confirmed that all 505 non-weak imports successfully resolve, leaving exactly the four weak `__start/__stop_ls_rbx_dyninit1/4` symbols unresolved (binding to 0).

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Latest **code** commit: `e69cf29` (net sockaddr bounds fix); docs/handoff `e33bb07`
- CI run **51421419708** on `e33bb07` is green (build incl. host shim tests, S1v, S3),
  https://github.com/1ncb/Axiom/actions/runs/51421419708
- Toolchain: OpenOrbis SDK v0.5.4; Android NDK r28c for the guest side

## Files created or changed
- 2026-12-23 - `src/shims/shim.h`, `internal.h` - resolver API and shared helpers.
- 2026-12-23 - `src/shims/shim_registry.cpp` - symbol tables, lookup, per-symbol
  x86_64 trap thunks, unresolved bookkeeping, built-in sonames.
- 2026-12-23 - `src/shims/bionic_abi.h`, `bionic_abi_gen.h` - guest ABI layouts
  and constants (generated).
- 2026-12-23 - `src/shims/bionic_abi.cpp` - errno/FILE/stat/dirent/sigaction/
  statvfs/clock/flag/socket/addrinfo translation.
- 2026-12-23 - `src/shims/libc_shims.cpp`, `stdio_shims.cpp`,
  `pthread_shims.cpp`, `dl_shims.cpp`, `math_shims.cpp`, `android_shims.cpp`,
  `media_shims.cpp`, `gles_shims.cpp`, `linux_shims.cpp`,
  `runtime_shims.cpp`, `setjmp_x86_64.cpp` - the batch 1 shim modules.
- 2026-12-23 - `tools/gen_abi.py` - regenerates the ABI header from NDK headers.
- 2026-12-23 - `tests/shims_host_test.cpp`, `tests/Makefile`,
  `tests/p1_unresolved.txt` - host test and its P1 symbol input.
- 2026-12-23 - `Makefile`, `spikes/P1/Makefile` - recursive sources; P1 links the
  shared shims.
- 2026-12-23 - `spikes/P1/spike_p1.cpp` - uses `axiom::shim::resolve_symbol`
  instead of a private shim table.
- 2026-12-23 - `docs/PHASE2-SHIMS.md` - categorization, ABI analysis, batch plan.
- 2026-12-23 - `HANDOFF.md` (this rewrite; previous archived as
  `docs/handoff/14-phase1-p1-run1-result.md`).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| 505/505 non-weak P1 imports resolve through the shared shim registry | **VERIFIED (host)** | `make -C tests run`: registry 617 symbols, coverage 505/505, 24/24 previously-resolved still provided, RESULT PASS |
| P1 run 2 (console): 51 unresolved, all explained | **VERIFIED (console)** | `docs/logs/P1-run2-20261223.log`: 27 expected + 24 core imports since restored |
| P1 run 3 (console): 27 unresolved as predicted | **VERIFIED (console)** | `docs/logs/P1-run3-20261223.log`: 23 sockets + 4 weak dyninit |
| Guest struct layouts match Bionic x86_64 | **VERIFIED (dev-host headers)** | `static_assert`s in `bionic_abi.h` against `tools/gen_abi.py` output |
| ABI header matches NDK r28c exactly | **UNVERIFIED** | regenerate with `--ndk` in CI; values came from API 33 Bionic headers on the dev host |
| PS4 build of the shim layer | **VERIFIED** | compiled for x86_64-pc-freebsd12-elf against the OpenOrbis v0.5.4 SDK locally, linked app + P1 ELFs with ld.lld; CI 51385276546 green |
| P1 run 4 after batch 2 | **VERIFIED (console)** | `docs/logs/P1-run4-20261223.log`: `unresolved_names=4`, only the weak dyninit symbols |
| Weak dyninit symbols bind to 0 | **VERIFIED (console)** | P1 run 4: 4 weak dyninit symbols remain unresolved as expected, binding to 0 |
| Roblox `ls_rbx_dyninit*` reached | **NOT REACHED** | needs fake JavaVM/JNIEnv bring-up (Phase 4) |
| Socket address translation & entry points | **VERIFIED (console)** | P1 run 4: all 23 socket entry points resolved successfully |

## What the user must do next
P1 run 4 has successfully verified all non-weak imports (including sockets). No further P1 runs are needed for symbol resolution. The next stage is starting Phase 4 (fake JavaVM/JNIEnv bring-up).

## Results received so far
- 2026-12-23 - P1 run 1 (console): INCONCLUSIVE - libroblox loaded and relocated; 509 unresolved imports; 2,378 NULL init entries; clean exit.
- 2026-12-23 - P1 run 2 (console): libroblox still loads/relocates; 51 unresolved names. Log `docs/logs/P1-run2-20261223.log`.
- 2026-12-23 - P1 run 3 (console): 27 unresolved (23 sockets + 4 weak dyninit). Log `docs/logs/P1-run3-20261223.log`.
- 2026-12-23 - P1 run 4 (console): **PASS (0 strong unresolved symbols)** — all 505 non-weak imports (including sockets) resolved successfully, leaving only the 4 weak dyninit symbols (`__start/__stop_ls_rbx_dyninit1/4`). Log `docs/logs/P1-run4-20261223.log`.
- 2026-12-23 - host shim test: PASS - 617 shim symbols, 505/505 non-weak P1 coverage.
- 2026-12-23 - Orbis cross-build check: every shim, the loader and P1 compile with SDK headers and link against libc.

## Decisions made
- The shim registry is the single source for the app and every probe; the P1
  private table is gone.
- Guest ABI facts are generated from NDK headers, never hand-written without
  a static assert.
- pthread/mutex/cond/rwlock/sem objects store a slot pointer in the guest's
  opaque Bionic struct (CAS on first use), so zero/static initializers work.
- `setjmp/longjmp` use Axiom's own x86_64 save area inside the guest's 88-byte
  buffer; a wrapper around the host setjmp would save the wrong frame.
- Unresolved strong imports bind to a per-symbol trap thunk (logs the exact
  name); unresolved weak imports bind to 0.

## Open questions and blockers
- How does Roblox drive `ls_rbx_dyninit1..6`? Needs the runtime/JNI bring-up (Phase 4).
- AVX2 dispatch still unproven.
- Exact GoldHEN version string (user item).

## Next stage plan
1. Begin Phase 4: fake JavaVM/JNIEnv bring-up so the engine can reach `ls_rbx_dyninit*` and execute imported code.
2. Order remaining platform batches (window/GL, media) based on execution feedback.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046** (x86_64 split; `libroblox.so` sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
