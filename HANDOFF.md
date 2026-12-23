# HANDOFF

## Stage
Phase S — **S4 APK inventory COMPLETE (2026-12-23)**: the client ships a Vulkan renderer, 0 ES3-only GL imports, 0 BMI2/FMA3 but 20,236 AVX2 occurrences (Jaguar assumption at risk) | S1v Vulkan probe PASSED on console (2026-12-23) | S3 TLS/C++ remains gating and unrun | status: WAITING ON USER — (1) GoldHEN exact version string, (2) optional confirmation of the APK version the libraries came from. Nothing to run on the console until the S3 pkg ships.

## Summary
S4 ran against the eight x86_64 libraries the user extracted from their APK
(full report `docs/S4-inventory-20261223-105941.txt`). `libroblox.so` needs 10
Android libraries (EGL/GLESv2 linked, **Vulkan only dlopen'd**), imports 582
undefined symbols (74 `gl*`, 17 `egl*`, **0 `vk*`**), and imports **zero ES3-only
GL functions**. It carries two Vulkan dlopen targets, 29 `VK_*` extension
strings (including `VK_KHR_android_surface`, `VK_KHR_surface`, swapchain) and
619 `vk*` entry-point names. The Jaguar scan found **no BMI2 and no FMA3, but
20,236 AVX2** instructions (libroblox 15,453; libbacktrace 4,710; camera image
processing 73), cross-checked identically with llvm-objdump. Two tool matcher
bugs were fixed in `tools/inventory.sh`. SPIKES S4 records the result and
decision; this handoff replaces the S1v one (archived as
`docs/handoff/05-phaseS-s1v.md`).

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main` (not protected)
- Last commit before this handoff: 657e941 (inventory.sh shebang restore /
  archive wording). This handoff and the S4 report are the next commit.
- CI: run 51316422762 on baffe1b (S4) — **both jobs success** (`build`,
  `s1v-vulkan`), https://github.com/1ncb/Axiom/actions/runs/51316422762 ;
  previous landed-workflow run (32, on 0da7b0b) was also green.
- Toolchain: OpenOrbis SDK v0.5.4 unchanged (S4 is a host-side analysis and
  needs no toolchain). Graphics pins unchanged: orbis-compat 6922a7b6,
  kit 213b0c38, bundle orbis-mesa-1a59cc147b54 (docs/GRAPHICS.md §2).

## Files created or changed
- 2026-12-23 — `docs/S4-inventory-20261223-105941.txt` (this commit) — the full
  S4 text inventory (ELF identity, DT_NEEDED, imports, GL classification,
  Vulkan strings, entry points, Jaguar mnemonic scan, segment alignment, and
  the cross-library summary) for all eight extracted libraries. Symbol and
  string names only; no libraries are committed.
- 2026-12-23 — `tools/inventory.sh` (this commit) — two matcher fixes found by
  the run: strip ELF symbol-version suffixes (`@@LIBROBLOX`) before comparing
  `Java_*` exports with the known entry-point list (was reporting 0 of 26,
  now 18 of 26), and add the four core ES2 `glDelete{Buffers,Framebuffers,
  Renderbuffers,Textures}` names to the ES2 list (they were labelled
  "extension/unknown").
- 2026-12-23 — `docs/SPIKES.md` (this commit) — S4 Result and Decision filled
  in (Vulkan confirmed as the target; AVX2 presence recorded as a CPU risk).
- 2026-12-23 — `HANDOFF.md` (this commit) — this rewrite.
- 2026-12-23 — `docs/handoff/05-phaseS-s1v.md` (this commit) — archived previous
  handoff.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| The client ships a Vulkan renderer | **VERIFIED as strings** (S4) | 2 dlopen targets (`libvulkan.so`, `libvulkan.so.1`), 29 `VK_*` names incl. android_surface/surface/swapchain, 619 `vk*` names in `libroblox.so`; zero `vk*` imports → dlopen model |
| Roblox's renderer *selection* logic (which device gets Vulkan vs GLES) | UNVERIFIED | Strings show the capability, not the rule; the client binary decides. Observed behavior comes when the engine runs |
| ES3-only GL functions in the client | **VERIFIED absent** (S4) | 74 `gl*` imports, all ES2-level; 0 ES3-only |
| EGL/GLESv2 are linked (not only dlopen'd) | VERIFIED (S4) | `DT_NEEDED` includes `libEGL.so` and `libGLESv2.so`; GLES leftovers must still bind in Phase 3 |
| Jaguar runs the binary without instruction emulation | **NOT SUPPORTED / UNVERIFIED** (S4) | 0 BMI2, 0 FMA3, but 20,236 AVX2 occurrences; runtime dispatch plausible (121 `cpuid`, WebRTC AVX2 kill switch) but unproven |
| Known engine-driving JNI names still match | **PARTLY** (S4) | 18/26 found; the 8 surface/input callbacks are absent as dynamic exports — `NativeGLInterface_*` names appear instead; re-derive the Phase 4 contract |
| RADV runs on FW 13.52 | **VERIFIED (console 2026-12-23)** | S1v PASS, raw log `docs/logs/S1v-run1-20261223.log` |
| S3 (TLS/C++) still gating for Phase 1 | UNCHANGED, UNRUN | SPIKES S3 pending; S1v and S4 passing do not lift it |
| GoldHEN exact version string | UNVERIFIED | User item — read Settings > GoldHEN and report the exact text |
| Roblox APK version | UNKNOWN | Not captured with the extracted libraries; user can report it |

## What the user must do next
0. Nothing on the console right now. **S1v is already PASSED**, so do not re-run
   it. The next console item is **S3 (TLS/C++, TITLE_ID `AXIS00003`)** when it is
   authored and CI-built; it is not built yet.
1. Report the exact GoldHEN version string from Settings > GoldHEN.
2. Optional for the record: the Roblox APK version/build the extracted
   libraries came from (`libroblox.so` sha256 in SPIKES S4 identifies them).

## Results received so far
- 2026-12-23 — S4 (this session, host-side): full report banked; Vulkan renderer
  confirmed, 0 ES3-only GL, 20,236 AVX2 / 0 BMI2 / 0 FMA3.
- 2026-12-23 — **S1v PASS (user console run)**: four gray clears byte-exact, a
  SPIR-V triangle presented ~8 s, GREEN verdict frame, clean exit; raw log at
  `docs/logs/S1v-run1-20261223.log`.
- 2026-12-23 — phase-0 main app re-run (user): `app.log` PASS again; clean exit.
- 2026-12-23 — user (chat): OrbisNet disabled; the payload sender is the user's
  own app-installation tooling (catch #9 closed; caution kept for test sessions).
- 2026-12-21/22 — S1 history (superseded): CE-32957-6 content-id lesson,
  AXIS0nnnn TITLE_ID rule, Piglet `eglGetDisplay` → `EGL_NO_DISPLAY` on 13.52.
- 2026-12-21 — S0 console profile (user): PS4 Slim/Belize, FW 13.52, GoldHEN
  "b19" (exact string UNVERIFIED), pkg-only via `/data/pkg`.

## Decisions made
- Graphics target confirmed by S4 (2026-12-23): Vulkan via RADV remains the plan;
  the client demonstrably carries a Vulkan renderer and no ES3-only GL import.
  The GLES contingency stays ES2-compatible.
- CPU risk opened (2026-12-23): AVX2 must be explained (runtime dispatch) or
  emulated before claiming Jaguar can run the client. No emulation work is
  started until the dispatch question is answered. Cordial's `libbadcpu` is not
  sufficient for AVX2.
- Phase 4 JNI names are not taken from Cordial-era memory: the surface/input
  callbacks observed in PROJECT_SPEC §4 are not exported by this build; the
  contract will be re-derived from the APK's Java side.
- S1v's result stands as GO for graphics; S4 does not lift S3's gate.

## Open questions and blockers
- Are the AVX2 instructions in `libroblox.so` behind runtime CPU dispatch? (S4
  follow-up: analyse the 28 AVX2 clusters and their `cpuid` guards.)
- Does Roblox actually choose Vulkan on this client at runtime? (S4 proves the
  code is present, not the selection rule.)
- How much VRAM beyond the reported 1322 MiB DEVICE_LOCAL heap can RADV expose?
  (S1v follow-up, after S3.)
- Exact GoldHEN version string and the APK version (user items).

## Next stage plan
1. Author S3 (TLS/C++, gating): guest NDK `.so` + Orbis loader host (AXIS00003)
   + CI job; ship the pkg, then the user runs it on the console.
2. Meanwhile analyse the AVX2 call-site clusters in `libroblox.so` to decide
   dispatch vs emulation.
3. S1v follow-up (VRAM ceiling) after S3, before any memory-budget work.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED — exact string pending) | Launch method: browser exploit, semi-untethered (re-run after every reboot); homebrew as .pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK version: unknown (S4 libraries identified by sha256; APK build not captured)
