# HANDOFF

## Stage
Phase S — **S3 TLS/C++ probe FAILED on console (2026-12-23): no-go for Phase 1** | S4 APK
inventory complete + AVX2 dispatch follow-up (not proven) | S1v Vulkan probe PASSED |
status: **NO-GO** — fix the two S3 failures (canary, TLS destructors), rebuild and re-run
as S3b before starting the Phase 1 loader.

## Summary
The S3 pkg `AXIS00003` ran on the console and returned **FAIL**. The loader core is
proven: the guest mapped and relocated, general-dynamic TLS returned the right
per-thread values, C++ exceptions unwound on main and on a worker, pthread mutex/condvar
worked, and the static constructor ran. Two host-side gaps failed the gate:
`%fs:0x28` (the stack canary slot) reads **zero** on every Orbis thread, and
`thread_local` destructors **never ran** (0/0/0 instead of 2/3/4) even though TLS values
were correct. Every guest import resolved to a host shim (`unresolved=0`,
`trap_calls=0`), so this is the TLS/atexit model, not missing shims. Per the S3 go rule
(S3 is gating, `PASS` requires every check) **Phase 1 is not started**. Raw log:
`docs/logs/S3-run1-20261223.log`; full result in `docs/SPIKES.md` S3.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Latest **code** commit: `ae76a62` (spike S3 final build). This handoff's commits are
  documentation-only (log, SPIKES, HANDOFF) and change no artifacts.
- CI: run **51328598650** on `ae76a62` — **all three jobs success** (`build`,
  `s1v-vulkan`, `s3-tls`), https://github.com/1ncb/Axiom/actions/runs/51328598650 ;
  the docs-only handoff run **51329838823** on `26ac53c` was green too.
- Toolchain: OpenOrbis SDK v0.5.4 (`toolchain-llvm-18.tar.gz`); Android NDK **r28c**
  for the S3 guest. Graphics pins unchanged (docs/GRAPHICS.md §2).
- S3 artifact `Axiom-S3` (run 51328598650) remains the pkg that was run: pkg sha256
  `381a1e66727abce4f8500f4b94294a6d33ccfc963b5fd2e4deda33fbc5dea71f`,
  6,619,136 bytes; guest `libaxiom_s3_guest.so` 252,472 (252,664 bytes embedded).

## Files created or changed
- 2026-12-23 — `docs/logs/S3-run1-20261223.log` — raw console log of the S3 run
  (36 lines, `dropped=0`, `file=ok udp=off`).
- 2026-12-23 — `docs/SPIKES.md` — S3 result and no-go decision filled in; S4 follow-up
  unchanged.
- 2026-12-23 — `HANDOFF.md` (this rewrite; previous archived as
  `docs/handoff/07-phaseS-s3.md`).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| S3 pkg installs and launches on the console | **VERIFIED (console)** | S3 run produced a complete log ending in its own result block |
| Guest ELF maps, relocates and resolves | **VERIFIED (console)** | 1,678 relocations, unsupported=0; `unresolved=0 trap_calls=0` |
| General-dynamic TLS values are per-thread correct | **VERIFIED (console)** | main 3003→4004; workers a=5005 b=2002, main=4004 |
| C++ exceptions unwind through guest `.eh_frame` | **VERIFIED (console)** | throw/catch 14/14 on main and worker |
| pthread mutex/condvar and static constructor | **VERIFIED (console)** | 10000/10000, 200/200, ctor `0x53433354` |
| `%fs:0x28` canary on Orbis threads | **FAILED** | reads 0 on host and guest, main and workers — no canary installed |
| `thread_local` destructors at thread/main exit | **FAILED** | 0/0/0, expected 2/3/4 |
| AVX2 is behind cpuid dispatch | **NOT PROVEN** | `docs/S4-avx2-dispatch-20261223.md`: 0 same-fn/caller/2-hop guards, 47/187 address-taken |
| RADV runs on FW 13.52 | **VERIFIED (console)** | S1v PASS, `docs/logs/S1v-run1-20261223.log` |
| GoldHEN exact version string | UNVERIFIED | user item |
| Roblox APK version | UNKNOWN | not captured with the extracted libraries |

## What the user must do next
Nothing on the console right now: the next console item is the **S3b** pkg that fixes
the two failures. When it is built and uploaded, run it exactly like S3 (install from
`/data/pkg`, launch, fetch `/data/axiom/logs/S3.log`) and paste the result block back.
Optional for any run: put your PC's IP into `/data/axiom/log_target.txt` to stream over
UDP (`nc -ku -l 9023`).

## Results received so far
- 2026-12-23 — **S3 console run: FAIL** (canary zero; TLS destructors 0/0/0). Everything
  else passed; raw log `docs/logs/S3-run1-20261223.log`.
- 2026-12-23 — S4 (host-side): Vulkan renderer confirmed, 0 ES3-only GL, AVX2 risk;
  AVX2 dispatch follow-up recorded (not proven).
- 2026-12-23 — **S1v PASS (user console run)**: clears byte-exact, SPIR-V triangle,
  GREEN verdict, clean exit; raw log `docs/logs/S1v-run1-20261223.log`.
- 2026-12-23 — phase-0 main app re-run (user): `app.log` PASS; clean exit.
- 2026-12-23 — user (chat): OrbisNet disabled; the payload sender is the user's own
  app-installation tooling.
- 2026-12-21/22 — S1 history (superseded): CE-32957-6 content-id lesson, AXIS0nnnn
  TITLE_ID rule, Piglet `eglGetDisplay` → `EGL_NO_DISPLAY` on 13.52.

## Decisions made
- **S3 is a no-go as designed: Phase 1 is not started.** The two failures are host-side
  and must be fixed and re-run: (a) install a nonzero per-thread canary at `%fs:0x28`
  for guest threads (or prove the guest never reads it), (b) make
  `__cxa_thread_atexit_impl` registrations run at thread exit and at main exit.
- S3 guest mirrors `libroblox.so`'s runtime shape: static libc++ (`c++_static`) and
  **native ELF TLS** (emutls was observed in the first build and deliberately disabled).
  The console run confirms native TLS addressing is the right model for values.
- S3 uses the non-GPU hello_world PAID value (no graphics in the probe) and
  `TITLE_ID AXIS00003` (CE-32957-6 rule).
- AVX2 risk stays **open**: static analysis does not prove dispatch; do not claim
  Jaguar safety.
- Phase 4 JNI names are taken from the APK's dex (Cordial-era list retired).
  Surface/input belong to AGDK `GameActivity`, not `NativeGLInterface`;
  `RegisterNatives` must be supported by the fake `JNIEnv`.

## Open questions and blockers
- S3b re-run (gating for Phase 1) after the canary and TLS-destructor fixes.
- Are the AVX2 clusters really dispatched at runtime? (S4 follow-up: not proven; needs
  a console SIGILL probe or emulation.)
- Does Roblox actually choose Vulkan on this client at runtime?
- How much VRAM beyond the reported 1322 MiB DEVICE_LOCAL heap can RADV expose?
- Exact GoldHEN version string and the APK version (user items).

## Next stage plan
1. Fix `spikes/S3/spike_s3.cpp`: per-thread canary at `%fs:0x28` and thread-exit/main-exit
   execution of the `__cxa_thread_atexit_impl` list; rebuild `AXIS00003` (or bump the
   TITLE_ID), re-run on the console, record the result in SPIKES S3.
2. If S3b passes, start Phase 1 (the full ELF loader); if it fails again, decide from the
   verbatim failures whether the model changes.
3. Keep the AVX2 question open until a console SIGILL probe exists; do not start
   emulation work on unproven dispatch.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK version: unknown (S4 libraries identified by sha256; APK build not captured)
