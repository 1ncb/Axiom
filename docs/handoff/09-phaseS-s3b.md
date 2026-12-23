# HANDOFF

## Stage
Phase S — **S3 run 1 FAILED (no-go); S3b fix pkg is CI-green (`AXIS00003`), waiting for the
console re-run** | S4 APK inventory complete + AVX2 dispatch follow-up (not proven) |
S1v Vulkan probe PASSED | status: **WAITING ON USER** — install and run the new
`AXIS00003`, paste `S3.log` back. Phase 1 stays blocked until S3b passes.

## Summary
The first S3 console run failed on two checks: `%fs:0x28` was zero on every Orbis thread,
and `thread_local` destructor counts were 0/0/0 instead of 2/3/4. Inspecting the run-1
guest artifact showed why the destructor check could not pass: `tls_probe` was never
odr-used, so it was dropped, `axiom_s3_tls_dtors` compiled to `return 0`, and the
constructor check was constant-folded (no `.init_array` at all). The fixes are in and CI
is green: the host now installs a real per-thread canary at `%fs:0x28` for the guest run,
worker canaries gate the verdict, workers run their TLS destructors while the canary is
installed, the guest genuinely uses the destructor-bearing `thread_local`, and the guest
targets android-23 so its runtime uses `__cxa_thread_atexit_impl` (which the host
provides) instead of process-exit registration. The re-run is the only thing that can
confirm it on the console.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Latest **code** commit: `ed25477` (S3b shims for `__register_atfork`/`syscall`).
  `b023d46` carries the canary and guest fixes.
- CI: run **51354429746** on `ed25477` — **all three jobs success** (`build`,
  `s1v-vulkan`, `s3-tls`), https://github.com/1ncb/Axiom/actions/runs/51354429746
- Toolchain: OpenOrbis SDK v0.5.4 (`toolchain-llvm-18.tar.gz`); Android NDK **r28c**
  for the S3 guest, now targeting **android-23**. Graphics pins unchanged
  (docs/GRAPHICS.md §2).
- S3b artifact `Axiom-S3` on that run: pkg
  `IV0000-AXIS00003_00-TLSANDCPP0000000.pkg`, sha256
  `1c75971e25eec4ed8f39f1ac2666d946faa55dc85f8e74c549de6e25c8460585`,
  6,619,136 bytes; plus `eboot.bin`, the guest `.so` and `guest-undef.txt`.

## Files created or changed
- 2026-12-23 — `spikes/S3/spike_s3.cpp` — per-thread canary install/restore
  (`CanaryGuard`), worker-canary gating, worker TLS destructors run before restore,
  `__register_atfork` and `syscall(SYS_gettid)` shims.
- 2026-12-23 — `spikes/S3/guest_s3.cpp` — `tls_probe` is odr-used (destructor is really
  registered) and `g_ctor_value` is `volatile` (the `.init_array` entry survives -O3).
- 2026-12-23 — `spikes/S3/CMakeLists.txt`, `spikes/S3/README.md`, `README.md`,
  `.github/workflows/build.yml` — guest platform android-21 → **android-23** (first
  bionic with `__cxa_thread_atexit_impl`), with the reason documented.
- 2026-12-23 — `docs/SPIKES.md` (S3 result/decision + new S3b entry), `HANDOFF.md` (this
  rewrite; previous archived as `docs/handoff/08-phaseS-s3-no-go.md`).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| S3 run 1: loader core (map, relocs, TLS values, exceptions, pthread, ctor) | **VERIFIED (console)** | `docs/logs/S3-run1-20261223.log` — all those checks passed |
| S3 run 1: canary and TLS destructors | **FAILED (console)** | canary 0 on all threads; dtor counts 0/0/0 |
| Run-1 destructor check was vacuous | **VERIFIED host-side** | run-1 guest artifact: `axiom_s3_tls_dtors` = `return 0`, no `.init_array`, no `0x714c5301` |
| S3b guest really initializes the destructor-bearing TLS object | **VERIFIED host-side** | new artifact: `PT_TLS` memsz=13, `.init_array` 1 entry, TlsProbe ctor present |
| S3b guest uses `__cxa_thread_atexit_impl` when provided | **VERIFIED host-side** | new artifact imports it (weak); guest `__cxa_thread_atexit` calls it if resolved |
| S3b: all 45 guest imports have host shims | **VERIFIED by list** | `guest-undef.txt` vs the shim table (`__register_atfork`, `syscall` added) |
| S3b: canary is nonzero and stable on console threads | **UNVERIFIED** | needs the console run |
| S3b: thread_local destructors run 2/3/4 | **UNVERIFIED** | needs the console run |
| AVX2 is behind cpuid dispatch | **NOT PROVEN** | `docs/S4-avx2-dispatch-20261223.md`: 0 same-fn/caller/2-hop guards, 47/187 address-taken |
| RADV runs on FW 13.52 | **VERIFIED (console)** | S1v PASS, `docs/logs/S1v-run1-20261223.log` |
| GoldHEN exact version string | UNVERIFIED | user item |
| Roblox APK version | UNKNOWN | not captured with the extracted libraries |

## What the user must do next
1. Open the green run https://github.com/1ncb/Axiom/actions/runs/51354429746 and
   download artifact **`Axiom-S3`**.
2. Unzip it and take `spikes/S3/build/IV0000-AXIS00003_00-TLSANDCPP0000000.pkg`
   (6,619,136 bytes; sha256
   `1c75971e25eec4ed8f39f1ac2666d946faa55dc85f8e74c549de6e25c8460585`).
3. FTP it to `/data/pkg/` in binary mode and install it from GoldHEN's menu (same
   TITLE_ID as the last one, so it replaces the previous S3 install).
4. Launch **"Axiom S3 TLS C++ Probe"** from the dashboard; it runs its tests and exits
   by itself in a few seconds.
5. Fetch `/data/axiom/logs/S3.log` over FTP and paste back the whole
   `=== AXIOM RESULT: S3 ===` … `=== END ===` block (plus `last_step.txt` if it did not
   exit by itself). Optional: put your PC's IP in `/data/axiom/log_target.txt` first to
   stream over UDP (`nc -ku -l 9023`).

## Results received so far
- 2026-12-23 — **S3 run 1: FAIL** (canary zero; TLS destructors 0/0/0). Everything else
  passed; raw log `docs/logs/S3-run1-20261223.log`.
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
- **Phase 1 is still not started.** S3 is gating and run 1 failed; S3b must pass first.
- The S3 probe measures the real mechanism, not optimized-away code: odr-use for the
  destructor object, `volatile` for the constructor value, and android-23 so
  `__cxa_thread_atexit_impl` is the TLS-destructor path (the host provides it).
- The host installs and restores the canary around the guest run rather than leaving
  it set: the enclosing host frame saved the old value at entry and its epilogue would
  otherwise fail.
- AVX2 risk stays **open**: static analysis does not prove dispatch; do not claim
  Jaguar safety.
- Phase 4 JNI names are taken from the APK's dex; surface/input belong to AGDK
  `GameActivity`, and `RegisterNatives` must be supported by the fake `JNIEnv`.

## Open questions and blockers
- S3b console result (gating for Phase 1).
- Are the AVX2 clusters really dispatched at runtime? (S4 follow-up: not proven.)
- Does Roblox actually choose Vulkan on this client at runtime?
- How much VRAM beyond the reported 1322 MiB DEVICE_LOCAL heap can RADV expose?
- Exact GoldHEN version string and the APK version (user items).

## Next stage plan
1. User runs the S3b pkg; record the result in SPIKES S3b.
2. If it passes, start Phase 1 (the full ELF loader); if it fails, decide from the
   verbatim failure whether the TLS/atexit model changes again.
3. Keep the AVX2 question open until a console SIGILL probe exists; do not start
   emulation work on unproven dispatch.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK version: unknown (S4 libraries identified by sha256; APK build not captured)
