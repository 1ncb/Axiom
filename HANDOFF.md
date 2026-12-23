# HANDOFF

## Stage
Phase 2: Bionic compatibility shim expansion | status: **IN PROGRESS** | batch 1
implemented (batches 1-2), host-tested (505/505 non-weak P1 imports); PS4 build green; console run 3: 27 unresolved exactly as predicted

## Summary
Started Phase 2 by consolidating the probe-private shims into `src/shims/` and
expanding them against the real 509-name unresolved list from P1 run 1.
`tools/gen_abi.py` now derives Bionic x86_64 layouts and constants from NDK
headers; every guest structure is static-asserted against them. Batch 1 covers
libc/libm/pthread/dl/fortify/time/locale/signal/data plus Android
log/property/configuration/assets/looper, the media format store and GLES/EGL
stubs. A host test builds every shim and verifies 482 of the 509 names resolve;
the remaining 25 are 21 socket entry points (batch 2) and the four weak
`__start/__stop_ls_rbx_dyninit1/4` symbols, which must stay 0. Console run 2
(P1.log) then showed 51 unresolved: 27 expected plus 24 core imports the old
private P1 table had provided (stdio, mmap, exit, sysconf, syscall, syslog,
`__errno`, `__cxa_*`). Those 24 are restored in `20cc628` and pinned by
`tests/p1_resolved.txt`. Console run 3 confirmed 27 unresolved, and batch 2
(socket ABI) now provides the 23 socket names, leaving only the four weak
dyninit names.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Latest **code** commit: `2fcab1e` (socket ABI shims, batch 2)
- CI run **51391479554** on it is green (build incl. host shim tests, S1v, S3),
  https://github.com/1ncb/Axiom/actions/runs/51391479554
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
| P1 run 4 after batch 2 | **UNVERIFIED (console)** | next P1 run; expected unresolved names = only the 4 weak dyninit symbols |
| Weak dyninit symbols bind to 0 | **FIXED, console pending** | `8acd587`; registry returns 0 for weak unresolved |
| Roblox `ls_rbx_dyninit*` reached | **NOT REACHED** | needs fake JavaVM/JNIEnv bring-up (Phase 4) |
| GLES/EGL, media codecs, socket addresses | **DEFERRED** | stubs now; batches 2-4 in `docs/PHASE2-SHIMS.md` |

## What the user must do next
After CI produces the next `Axiom` artifact, install the P1 pkg (`AXIS00004`)
and paste `/data/axiom/logs/P1.log` back. Expected: the same successful
load/relocate lines, and the unresolved list reduced to socket entry points
plus the four dyninit names. No new files need to be uploaded.

## Results received so far
- 2026-12-23 - P1 run 1 (console): INCONCLUSIVE - libroblox loaded and
  relocated; 509 unresolved imports; 2,378 NULL init entries; clean exit.
- 2026-12-23 - P1 run 2 (console): libroblox still loads/relocates; 51 unresolved names, 24 of them a registry regression now fixed. Log `docs/logs/P1-run2-20261223.log`.
- 2026-12-23 - P1 run 3 (console): 27 unresolved exactly as predicted (23 sockets + 4 weak dyninit). Log `docs/logs/P1-run3-20261223.log`.
- 2026-12-23 - host shim test: PASS - 617 shim symbols, 505/505 non-weak P1 coverage, 24/24 previously-resolved imports still provided.
- 2026-12-23 - Orbis cross-build check: every shim, the loader and P1 compile with the SDK headers and link against its libc.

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
- Need the console P1 re-run to confirm the new resolver and the actual trap
  call sites once Roblox init runs.
- How does Roblox drive `ls_rbx_dyninit1..6`? Still needs the runtime/JNI
  bring-up; the missing 1/4 sections are expected to be 0.
- AVX2 dispatch still unproven.
- Exact GoldHEN version string (user item).

## Next stage plan
1. Console P1 re-run after `2fcab1e`; expected unresolved names: only the 4 weak dyninit symbols.
2. Begin the fake JavaVM/JNIEnv path so the engine can actually reach
   `ls_rbx_dyninit*` and the trap log shows which imports execute.
3. Use that trap log to order the remaining platform batches (window/GL, media).

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046** (x86_64 split; `libroblox.so` sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
