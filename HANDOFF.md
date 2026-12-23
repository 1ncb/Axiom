# HANDOFF

## Stage
Phase S — **S3 TLS/C++ probe AUTHORED and CI-BUILT (`AXIS00003`), waiting for the console run** | S4 APK inventory complete + AVX2 dispatch follow-up (not proven) | S1v Vulkan probe PASSED | status: **WAITING ON USER** — install and run `AXIS00003`, paste `S3.log` back.

## Summary
S3 is no longer unrun-but-unauthored: `spikes/S3/` now builds an installable pkg. CI job
`s3-tls` (artifact `Axiom-S3`, run 51328598650 on `ae76a62`) builds an NDK x86_64 guest
`.so` with native TLS and static libc++, embeds it in the Orbis eboot, and packages
`IV0000-AXIS00003_00-TLSANDCPP0000000.pkg`. The Orbis host is a minimal ELF loader with
general-dynamic TLS (`__tls_get_addr`), `__cxa_thread_atexit_impl`, a `dl_iterate_phdr`
shim for the guest's own libunwind, and bionic→Orbis pthread side tables. The next
console item is this pkg. Separately, the S4 AVX2 follow-up found **no provable cpuid
guard** around the AVX2 code (and corrected the AVX2 count from 15,453 to 22,529), and
the Phase 4 JNI contract was extracted exactly from the APK's dex files.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Latest **code** commit: `ae76a62` (spike S3 final build). The docs/handoff
  commits after it are documentation-only and do not change the artifacts.
- CI: run **51328598650** on `ae76a62` — **all three jobs success** (`build`,
  `s1v-vulkan`, `s3-tls`), https://github.com/1ncb/Axiom/actions/runs/51328598650 ;
  the docs-only handoff run **51329838823** on `26ac53c` was green too.
- Toolchain: OpenOrbis SDK v0.5.4 (`toolchain-llvm-18.tar.gz`); Android NDK **r28c**
  for the S3 guest. Graphics pins unchanged (docs/GRAPHICS.md §2).
- S3 artifact `Axiom-S3` on that run contains the pkg (sha256
  `381a1e66727abce4f8500f4b94294a6d33ccfc963b5fd2e4deda33fbc5dea71f`,
  6,619,136 bytes), `eboot.bin` (389,952), the guest `libaxiom_s3_guest.so`
  (252,472, stripped) and `guest-undef.txt`.

## Files created or changed
- 2026-12-23 — `spikes/S3/guest_s3.cpp` — the NDK guest: C++ exception, `thread_local`
  objects with destructors, stack-protected canary reader, static mutex/condvar,
  `.init_array` constructor.
- 2026-12-23 — `spikes/S3/spike_s3.cpp` — the Orbis host: ELF loader (`sceKernelMmap`/mmap
  RWX, RELATIVE/GLOB_DAT/JUMP_SLOT/64/DTPMOD64/DTPOFF64/IRELATIVE), TLS block
  allocator, `__cxa_thread_atexit_impl`, `dl_iterate_phdr` shim, bionic pthread/stdio
  shims, worker-thread tests and the PASS/FAIL/INCONCLUSIVE verdict.
- 2026-12-23 — `spikes/S3/CMakeLists.txt` + `spikes/S3/Makefile` + `spikes/S3/README.md`
  — NDK guest build (c++_static, native TLS) and OpenOrbis host/pkg build (`AXIS00003`).
- 2026-12-23 — `tools/bin2c.py` — embeds the guest `.so` into the eboot (pkg is
  self-contained).
- 2026-12-23 — `tools/dex_methods.py` — stdlib DEX method dumper used for the Phase 4
  inventory.
- 2026-12-23 — `.github/workflows/build.yml` — new `s3-tls` job (NDK r28c download,
  guest build, undefined-symbol list, host pkg, artifact `Axiom-S3`).
- 2026-12-23 — `docs/phase4-jni-inventory.md` — exact JNI signatures from the APK:
  `NativeGLInterface` (84 natives), AGDK `GameActivity` (24, incl. `initializeNativeCode`
  and the eight surface/input natives), `NativeGLJavaInterface` callbacks,
  `NativeInputInterface`, `NativeSettingsInterface`.
- 2026-12-23 — `docs/S4-avx2-dispatch-20261223.md` — AVX2 cluster/dispatch analysis.
- 2026-12-23 — `tools/inventory.sh` — AVX2 extraction regex fixed (it dropped half the
  mnemonics and undercounted).
- 2026-12-23 — `docs/SPIKES.md` (S3 Prepared + S4 follow-up), `README.md` (S3 build
  section, three CI jobs), `HANDOFF.md` (this rewrite; previous archived as
  `docs/handoff/06-phaseS-s4.md`).

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| S3 pkg builds in CI and is uploaded | **VERIFIED** | run 51328598650, job `s3-tls` success; artifact `Axiom-S3` |
| S3 pkg installs/launches on the console | **UNVERIFIED** | needs the user run (below) |
| Guest `.so` now uses native ELF TLS, not emutls | **VERIFIED host-side** | artifact: PT_TLS present, `__tls_get_addr` undefined, `R_X86_64_DTPMOD64`; no TPOFF/TLSDESC |
| Every guest import has a host shim | **VERIFIED by list** | `guest-undef.txt` (40 names) vs the shim table in `spike_s3.cpp` — all covered; the console run is the real test |
| `%fs:0x28` canary works on Orbis threads | **UNVERIFIED** | S3 logs the host and guest values; needs console |
| C++ exceptions unwind through guest `.eh_frame` | **UNVERIFIED** | S3 throws/catches on main and on a worker; needs console |
| AVX2 is behind cpuid dispatch | **NOT PROVEN** | `docs/S4-avx2-dispatch-20261223.md`: 0 same-fn/caller/2-hop guards, 47/187 address-taken, AVX2 feature check exists elsewhere |
| NativeGLInterface JNI signatures | **VERIFIED from dex** | `docs/phase4-jni-inventory.md` (parsed from `classes.dex`) |
| RADV runs on FW 13.52 | **VERIFIED (console)** | S1v PASS, `docs/logs/S1v-run1-20261223.log` |
| GoldHEN exact version string | UNVERIFIED | user item |
| Roblox APK version | UNKNOWN | not captured with the extracted libraries |

## What the user must do next
1. Open the green run https://github.com/1ncb/Axiom/actions/runs/51328598650 and
   download the artifact **`Axiom-S3`** (GitHub delivers it as a zip).
2. Unzip it and take `spikes/S3/build/IV0000-AXIS00003_00-TLSANDCPP0000000.pkg`
   (6,619,136 bytes; sha256 `381a1e66727abce4f8500f4b94294a6d33ccfc963b5fd2e4deda33fbc5dea71f`).
3. FTP it to the console's `/data/pkg/` in **binary** mode (same route as the other
   homebrew pkgs).
4. Install it from GoldHEN's menu (the Package Installer path used for the main app).
   If the installer refuses it, note the **exact error text** and the pkg size on disk.
5. Launch **"Axiom S3 TLS C++ Probe"** from the dashboard. It runs its tests and exits
   by itself in a few seconds.
6. Fetch `/data/axiom/logs/S3.log` over FTP and paste back:
   - the whole `=== AXIOM RESULT: S3 ===` … `=== END ===` block,
   - `/data/axiom/logs/last_step.txt` if it crashed or did not exit by itself,
   - what you saw on screen (the probe draws nothing; a quick silent exit to the
     dashboard is the expected success shape).
   Optional: put your PC's IP into `/data/axiom/log_target.txt` before launching to
   stream the log over UDP (`nc -ku -l 9023`).

## Results received so far
- 2026-12-23 — S4 (host-side): Vulkan renderer confirmed, 0 ES3-only GL, AVX2 risk; AVX2 dispatch follow-up recorded (not proven).
- 2026-12-23 — **S1v PASS (user console run)**: clears byte-exact, SPIR-V triangle, GREEN verdict, clean exit; raw log `docs/logs/S1v-run1-20261223.log`.
- 2026-12-23 — phase-0 main app re-run (user): `app.log` PASS; clean exit.
- 2026-12-23 — user (chat): OrbisNet disabled; the payload sender is the user's own app-installation tooling.
- 2026-12-21/22 — S1 history (superseded): CE-32957-6 content-id lesson, AXIS0nnnn TITLE_ID rule, Piglet `eglGetDisplay` → `EGL_NO_DISPLAY` on 13.52.

## Decisions made
- S3 guest mirrors `libroblox.so`'s runtime shape: static libc++ (`c++_static`) and **native ELF TLS** (emutls was observed in the first build and deliberately disabled). If the console run shows native TLS is the wrong model, that is itself the S3 answer.
- S3 uses the non-GPU hello_world PAID value (no graphics in the probe) and `TITLE_ID AXIS00003` (CE-32957-6 rule).
- S3 verdict semantics: `PASS` = every check; `INCONCLUSIVE` = checks pass but an unresolved import was trapped; `FAIL` = a real failure.
- AVX2 risk stays **open**: static analysis does not prove dispatch; do not claim Jaguar safety.
- Phase 4 JNI names are now taken from the APK's dex (Cordial-era list retired). Surface/input belong to AGDK `GameActivity`, not `NativeGLInterface`; `RegisterNatives` must be supported by the fake `JNIEnv` (the eight AGDK natives are not `Java_*` exports).

## Open questions and blockers
- S3 console result (gating for Phase 1) — the pkg is ready.
- Are the AVX2 clusters really dispatched at runtime? (S4 follow-up: not proven; needs a console SIGILL probe or emulation.)
- Does Roblox actually choose Vulkan on this client at runtime?
- How much VRAM beyond the reported 1322 MiB DEVICE_LOCAL heap can RADV expose?
- Exact GoldHEN version string and the APK version (user items).

## Next stage plan
1. User runs `AXIS00003`; record the result in SPIKES S3 and decide go/no-go for the loader.
2. Fix whatever S3 exposes (TLS, unwinding, pthread or shim gaps), then S5 port feasibility.
3. Keep the AVX2 question open until a console SIGILL probe exists; do not start emulation work on unproven dispatch.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK version: unknown (S4 libraries identified by sha256; APK build not captured)
