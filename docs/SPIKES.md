# SPIKES

Every spike is recorded as **Question / Method / Result / Decision**. S1v and
S3 were the gates; both passed on console (S1v 2026-12-23, S3b 2026-12-23).
Results are filled in from user-provided console output only — never invented.

## S0 — Console profile (answered 2026-12-21, user report; several items UNVERIFIED)

- Question: What firmware and GoldHEN version does the console run, and how is homebrew launched (installed `.pkg` vs ELF-loader payload)?
- Method: User reports firmware, GoldHEN version and launch method; optionally run the Phase 0 pkg and report what happens.
- Result (2026-12-21, user report):
  - Console: PS4 Slim, codename Belize, firmware 13.52.
  - GoldHEN: user reports "b19" (UNVERIFIED — exact string from Settings > GoldHEN to be confirmed later). Public evidence points to 2.4b18.11/.12/.13 as the latest builds around this firmware; no feature is assumed beyond what the version actually confirmed on the console supports.
  - Jailbreak: browser-based exploit, semi-untethered; must be re-run after every full restart. No test may depend on rest mode or on a payload surviving a reboot.
  - Delivery: Axiom ships only as a `.pkg` (no payloads, no BinLoader for Axiom itself). Install route: FTP the `.pkg` to `/data/pkg`, then install it from GoldHEN's menu — exact menu path and any file-naming requirements UNVERIFIED, to be confirmed on the console.
  - FTP: GoldHEN's FTP server is believed to be on port 2121 (UNVERIFIED — check in the FTP app).
  - Network: the console may be kept offline from Sony's servers; FTP over the local network is assumed to work; no test assumes internet access.
  - Toolchain risk: FW 13.52 is UNTESTED with OpenOrbis v0.5.4 — the third-party reference (Moonlight-ps4) validated only FW 9.00. Stubs, NIDs, and the locations/exports of libScePigletv2VSH / libSceShaccVSH must not be assumed to match older firmware; S1 must list the real module directory contents and report every module-load error code verbatim.
  - Safety: test programs may write only under `/data/axiom/`. No kernel patching, no touching system files, no rest-mode tests.
  - First-run data points (2026-12-21): the S1 probe pkg refused to install (see S1); the main app pkg installed but crashed on boot with no log captured (see HANDOFF.md "Results received").
  - Follow-up (2026-12-22): the retrofitted phase-0 main app ran to completion on the console — /data/axiom/logs/app.log (10 lines, === AXIOM RESULT: app === PASS) + last_step.txt "2 CLEAN EXIT"; /data/axiom/logs/ writability VERIFIED. The same session's kernel log is recorded under S1 attempt 2.
- Decision: Profile recorded. Axiom is pkg-only, installed from `/data/pkg` via GoldHEN's menu, on a semi-untethered browser exploit. Everything the console has not confirmed (GoldHEN version string, FTP port, installer menu path, 13.52 × v0.5.4 stub/NID/module-location compatibility) stays UNVERIFIED and no code may assume it.

## S1 — Piglet probe — **SUPERSEDED by S1v** (results kept; attempts 1–5 recorded)

> **SUPERSEDED, 2026-12-22 (graphics pivot).** Piglet is dropped; the graphics plan is
> Vulkan through mesa-ps4's RADV — rationale, candidate research and pins in
> `docs/GRAPHICS.md`. This section's results are KEPT because two of them outlive Piglet:
> the CE-32957-6 content-id lesson (packaging rule for every future spike pkg) and the
> S0-era module-enumeration facts. The attempt-5 prerequisite-ladder pkg was built and
> committed but never run on the console — under the pivot it is moot and will not be
> run. A second console run of the attempt-4 build was later supplied (uploaded
> `S1.log`, fresh sandbox word `7BWgDhAvZh` instead of `IZx7Pp1Pm3` — the word changes
> per boot) and reproduced the attempt-4 behavior exactly: same steps, same
> `eglGetDisplay` failure, same clean exit. Nothing below is altered by the pivot.

- Question (original): Is Piglet usable as an ES 2.0-class renderer from Orbis userland — which module paths exist, what GL version/strings does it report, and does GLSL ES 1.00/3.00 compile? Why does liborbis patch Piglet after loading it?
- Method: Standalone test program: enumerate `/system/common/lib/` (and other plausible locations), load Piglet and Shacc following liborbis/SDL-PS4, create a context, print `GL_VERSION`, `GL_SHADING_LANGUAGE_VERSION`, `GL_EXTENSIONS`, `GL_MAX_TEXTURE_SIZE`; compile one GLSL ES 1.00 and one 3.00 shader; clear to four channel values (0x33, 0x66, 0x99, 0xFF) and `glReadPixels` them back.
- Prepared (2026-12-21): probe written at `spikes/S1/` (run/build instructions in its README; CI ships the probe pkg in the build artifact). Research changed the pattern source: the v0.5.4 archive itself ships `samples/piglet` — module loading is `sceKernelLoadStartModule(path, 0, NULL, 0, NULL, &mstart)` from the sandbox prefix returned by `sceKernelGetFsSandboxRandomWord()` (`/<word>/common/lib/`), then `scePigletSetConfigurationVSH` with `OrbisPglConfig` (flags `ORBIS_PGL_FLAGS_USE_COMPOSITE_EXT | ORBIS_PGL_FLAGS_USE_FLEXIBLE_MEMORY | 0x60`), then a plain EGL 1.4 flow where the native window is an `OrbisPglWindow` (declared in `EGL/eglplatform.h` under `__PIGLET__`, `uID` in [0-7]). The sample links `-lScePigletv2VSH -lScePrecompiledShaders` and notes "PS4's glShaderBinary only has format 0 which is PSSL" — it never calls `glShaderSource`, so runtime-GLSL acceptance stays an open question the probe answers directly. The liborbis half-question resolved differently than the spec assumed: `liborbisGl/source/orbisGl.c` (master, d0b11bd) performs NO patching after load and calls only `scePigletSetConfigurationVSH` with the same flag triple; it has no `sceKernelLoadStartModule` calls (modules assumed preloaded) and no `libSceShaccVSH` use — the "liborbis patches Piglet" claim is not confirmed by that source, so the probe follows the toolchain sample (no patching). The probe additionally attempts an ES3 context (`EGL_CONTEXT_CLIENT_VERSION 3`), tries loading `libSceShaccVSH.sprx` (loadability only — no OpenOrbis stub/header exists for its exports), and runs a precompiled `glShaderBinary` control test. Log channels: stdout + UDP broadcast (`255.255.255.255:9023`, direct IP optional) + `/data/axiom/spike_s1.log`; the latter two are unverified on console and report their own status in the run summary.
- Result (2026-12-21, attempt 1): `IV0000-AXIM00S01_00-SPIKES1000000000.pkg` refuses to install on the console; no probe step ran and no log was produced. Exact installer error text and the downloaded pkg file size are not yet captured, so the cause is UNVERIFIED (attempt-2 checks: compare file size/SHA-256 against the CI artifact, install via the S0 `/data/pkg` route, capture the exact GoldHEN installer error text). The probe has since been retrofitted to the shared logging header `src/axiom_log.h`: log file moved to `/data/axiom/logs/S1.log`, UDP target read from `/data/axiom/log_target.txt`, `/data/axiom/logs/last_step.txt` crash marker, on-screen step text drawn through the probe's own EGL surface.
- Result (2026-12-22, attempt 2): refused to install again on the same console; the exact installer error text and the downloaded pkg size were again not captured, so the cause stays UNVERIFIED and no packaging change was made — there is nothing to justify one without the error text. A user-side kernel log from that session (PS4KLOG.txt, ~38 min window) contains no AXIM00001/AXIM00S01 process events and no installer activity, so the refusal itself was not observed. What the window does show: GoldHEN active (Plugins Loader loaded `/data/OrbisNet/OrbisNet.sprx`), and two SIGILL crash reports that are NOT Axiom — GoldHEN's payloader accepted two 16396-byte BIN-format payloads from 192.168.43.1 over TCP, and both injected GoldHENLoader threads died with a privileged-instruction fault inside ScePartyDaemon (pids 859 and 902); the system killed and relaunched NPXS21002 each time. Axiom ships no payloads (S0 decision), so both crashes are foreign to this project; the sender (192.168.43.x = Android hotspot subnet, likely a phone app) is unidentified and must be disabled for attempt 3 — it crashes a system daemon twice per session and contaminates kernel-log evidence. Unidentified log line: "[app] connecting 192.168.43.226:3232".
- Result (2026-12-22, attempt 3): refused a third time via GoldHEN's native installer, and the error text was finally captured: **CE-32957-6**. This session's kernel log (klog_1797928142806.txt) covers the attempt itself: GoldHEN debug settings → `id_pkginstaller` → `id_install` scenes with two `SceAppInst`/`SceBgft` install calls, and still zero AXIM process events — the pkg never launched, consistent with a refusal at BGFT registration. No payloader/SIGILL pair in this window, but the foreign `/data/OrbisNet/OrbisNet.sprx` plugin is still installed and phoned home again (log first line: "[app] connecting 10.200.84.128:3232" — different IP than attempt 2's 192.168.43.226; removal still pending).
- Diagnosis (2026-12-22): CE-32957-6 maps to `SCE_BGFT_ERROR_INVALID_CONTENTID` (0x80990055, PSDevWiki Error Codes) — BGFT rejected the package's **content-id format**, not its integrity. The only string in the pkg that violates the format every known-installing package follows is the TITLE_ID: `AXIM00001` (main app, installs) and the toolchain sample's `BREW00083` (installs) both match `[A-Z]{4}[0-9]{5}` (the CUSA00000 shape), while `AXIM00S01` puts a letter inside the digit block. The 16-char entitlement tail is free-form (the three installing pkgs use three different tail shapes), and every other sfo/gp4 field is identical to the main app's. Fix: spike TITLE_IDs move to the `AXIS0nnnn` scheme (S1 = `AXIS00001`), content id `IV0000-AXIS00001_00-SPIKES1000000000`; no other packaging change. Verified locally against the real v0.5.4 archive with the exact CI packaging flow: the fixed metadata builds a 6,619,136-byte pkg with consistent gp4/sfo metadata, structurally identical to the known-good main pkg (same flow, only the strings differ).
- Result (2026-12-22, attempt 4 — FIRST EXECUTION): the fixed pkg `IV0000-AXIS00001_00-SPIKES1000000000.pkg` **installed and launched** — the CE-32957-6 diagnosis and the AXIS0nnnn fix are console-confirmed. The probe ran until its first real blocker and then exited cleanly by design (logger shut down, err=0, 59 lines — no crash). Verbatim data from `/data/axiom/logs/S1.log`:
  - `/system/common/lib` does **not exist** for an app process (opendir errno=2). The S0-era assumption about the module location is refuted on FW 13.52: modules live in the app sandbox at `/<sandboxword>/common/lib/` (word `IZx7Pp1Pm3` this run, 439 entries listed in the log).
  - Piglet `libScePigletv2VSH.sprx`: EXISTS and **loads** (`sceKernelLoadStartModule` OK, handle 0x000040fa, module_start=0 — its own dependencies resolved and its init ran). Precompiled Shaders `libScePrecompiledShaders.sprx`: EXISTS and **loads** (handle 0x000040fb).
  - Shacc `libSceShaccVSH.sprx`: **NOT PRESENT anywhere probed** — absent from the 439-entry sandbox lib listing, stat missing in all three prefixes, both load attempts fail with 0x80020002 (file not found). On FW 13.52 the app-visible module set has no Shacc.
  - `sceSysmoduleLoadModuleInternal(SYSTEM_SERVICE)` -> 0x00000000; `sceSystemServiceHideSplashScreen` -> 0x00000000; `scePigletSetConfigurationVSH` **accepted** (config identical to the v0.5.4 sample: same flags, 250/512/170 MB, unk_0x5C=2).
  - `eglGetDisplay(EGL_DEFAULT_DISPLAY)` returned **EGL_NO_DISPLAY** — the probe bailed at step 6 by design; GL strings, runtime-GLSL, ES3-context and readback questions remain UNANSWERED. The failure is inside Piglet's display acquisition, not our flow: config matches the sample exactly and Piglet's module_start already returned 0. The run's result block mis-identified the cause as the benign errno=2 listing (first-error aggregation bug in the logging header, fixed this revision — the log's "first error" line must not be trusted from attempt-4 logs).
- Revision (2026-12-22, attempt-5 pkg committed same day): two probe defects fixed and step 6 becomes a prerequisite ladder, because attempt 4 proved everything before display acquisition works. Changes: (a) `src/axiom_log.h` gains `axiom_log_soft()` — expected misses (optional paths, absent modules, failed variants) are logged verbatim but excluded from "first error" tracking; (b) the probe captures `eglGetError()` at every EGL call site, so the failure mode is a code, not a phrase; (c) step 6 walks the only header-visible display prerequisites not yet tried, one per `eglGetDisplay` attempt, first success continues into the unchanged sample flow: A baseline (sample flow) → B `sceSysmoduleLoadModuleInternal(PRECOMPILED_SHADERS 0x80000064)` (system route for the shader stack — the manual sprx load is not necessarily the same registration) → C `sceSysmoduleLoadModuleInternal(VIDEO_OUT 0x80000022)` → D load `libSceGLSlimClientVSH.sprx` (present in the sandbox lib dir; the sample never loads it) → E load `libSceGnmDriver.sprx` → F reconfigure without `ORBIS_PGL_FLAGS_USE_FLEXIBLE_MEMORY`. On a total failure the result block now carries the ladder summary and the last `eglGetError` verbatim. Rebuilt locally against the real v0.5.4 archive (clang 19.1.7 / lld 19.1.7): both pkgs build clean, 6,619,136 bytes each.
- Decision: still pending — go/no-go for the graphics path. S1 remains gating and the attempt-5 ladder pkg decides: if any ladder attempt yields a display, the remaining GL questions complete this spike in the same run; if all six fail, the verbatim `eglGetError` codes plus the ladder results are the decision basis, and per PROJECT_SPEC.md section 9 the failure is presented to the user with options (e.g. abandoning Piglet for a GNM-based path as the official client does — S7 — or further probe variants). S7 changes nothing here: the official client never exercises Piglet, so this probe's console run remains the only source of truth for feasibility.

## S1v — Vulkan probe (gating, replaces S1) — **PASSED on console 2026-12-23**

- Question: Does the RADV graphics path work end to end on FW 13.52 — does a Vulkan instance and device come up on this console, does rasterization reach pixels that can be read back, and does a SPIR-V pipeline draw?
- Method (go rule: ALL five steps pass, else report the exact error and stop — no fallbacks): the smallest possible program that, on FW 13.52: (1) creates a Vulkan instance and device; (2) logs API version, driver, all instance and device extensions, features, limits, presentation formats and memory heaps; (3) clears the screen to four known colors (0x33/0x66/0x99/0xFF gray, ~1.5 s each) and reads the pixels back (offscreen 256x256 image → host-visible buffer, byte-verified ±1 per channel); (4) draws one triangle with a SPIR-V shader (red/green/blue on dark blue, held ~8 s); (5) exits cleanly (return 0 — the console-proven Axiom pattern). On-screen verdict frame: GREEN ≈ PASS, RED ≈ FAIL. Logging via `src/axiom_log.h` exactly as every other probe (`/data/axiom/logs/S1v.log`, UDP via `log_target.txt`, `last_step.txt`, one `=== AXIOM RESULT: S1v ===` block; this probe's cap is 600 lines because the extension/limit dumps are the point).
- Prepared (2026-12-22, pivot session): probe written at `spikes/S1v/` (`spike_s1v.c` + `tri.vert`/`tri.frag` compiled to embedded SPIR-V by glslangValidator at build time + CMakeLists.txt + README). Built on the pinned orbis-ports stack chosen in `docs/GRAPHICS.md` §2: OpenOrbis SDK v0.5.4 (unchanged from Phase 0) + orbis-compat `6922a7b6f4291a28edd239f1a4db50ed7aa00359` (overlay, built from source) + orbis-porting-kit `213b0c38ff25ea7ca402c8844a6494086d0f1cae` (toolchain file + vkloader + make-pkg.sh) + orbis-mesa bundle release `orbis-mesa-1a59cc147b54` (= mesa-ps4 `1a59cc147b54e3970814b37313e2f27357672e9d`, headers + static RADV archives + manifest). Presentation is `VK_EXT_headless_surface` (the one platform-specific line; presents flip via `wsi_orbis.c` onto `sceVideoOut`). Packaging: TITLE_ID `AXIS00002`, content id `IV0000-AXIS00002_00-VULKANS1V0000000` (`[A-Z]{4}[0-9]{5}` — the CE-32957-6 rule). CI: new `s1v-vulkan` job, artifact `Axiom-S1v`; the Phase 0 `build` job is untouched. The probe source was syntax-checked against the Khronos Vulkan headers with `gcc -fsyntax-only -Wall -Wextra` (clean); a full cross build runs in CI.
- Result (2026-12-23, first console run): **PASS — all five steps, first try.**
  Raw log banked at `docs/logs/S1v-run1-20261223.log` (156 lines, `dropped=0`,
  `file=ok udp=off`). Pkg from CI artifact `Axiom-S1v` (workflow run 32, job
  `s1v-vulkan` success on the landed-workflow commit 0da7b0b). Installed and
  launched from `/data/pkg` per the S0 route — the CE-32957-6 TITLE_ID rule
  held (`AXIS00002`). User report matches the log: four gray flashes, then the
  triangle, then the green verdict frame; no crash dialog reported (none mentioned — to be confirmed by the user). Verbatim
  key data:
  - Loader: `vkEnumerateInstanceVersion` = 1.4.359 (0x00404167); 14 instance
    extensions incl. `VK_EXT_headless_surface` + `VK_KHR_surface`; layers empty.
  - Device: 1 physical device — `'PlayStation 4 Liverpool (RADV ORBIS)
    (RADV LIVERPOOL)'`, apiVersion **1.3.359**, driverVersion **26.2.99**
    (0x06802063), vendorID 0x1002 (AMD), deviceID 0x9920, type INTEGRATED;
    197 device extensions (incl. `VK_KHR_swapchain`, `VK_KHR_dynamic_rendering`,
    `VK_EXT_descriptor_buffer`, the `VK_AMD_*` family); 55 core features dumped.
  - Memory: heap[0] 661 MiB host, heap[1] **1322 MiB DEVICE_LOCAL**; 7 memory
    types (host-visible+coherent and DEVICE_LOCAL+HOST_VISIBLE+COHERENT present).
  - Notable feature bits: `textureCompressionETC2=0`, `textureCompressionASTC_LDR=0`,
    `textureCompressionBC=1`; sparse binding/residency all 0; `tessellationShader=1`,
    `shaderFloat64=1`, `shaderInt64=1`.
  - Queue: 1 family, flags 0xf, 1 queue, tsValidBits 64, present supported.
  - Swapchain: 4 images, 1920x1080, format 37 (`VK_FORMAT_R8G8B8A8_UNORM`),
    present modes: FIFO only (vsync).
  - Step 3 (clears): 4/4 colors byte-exact on the 256x256 offscreen image —
    `33 33 33 ff`, `66 66 66 ff`, `99 99 99 ff`, `ff ff ff ff`; 0/4 channels
    out of tolerance.
  - Step 4 (triangle): pipeline from embedded SPIR-V; 28 command buffers; grays
    presented 90 frames each; triangle presented 480 frames (~8 s),
    red/green/blue on dark background.
  - Step 5 (exit): clean return-0; verdict frame GREEN held ~2 s; result block
    `PASS`; `lines=156 dropped=0 err=0`.
  - Observations feeding later phases (not failures): (a) only ~1.3 GiB of VRAM
    is exposed as DEVICE_LOCAL although the console has 8 GiB — how much more
    can be mapped is an open question for the loader phases; (b) no ETC2/ASTC
    hardware decode (BC only — GCN 1.1) while Roblox Android ships ETC2/ASTC
    textures → Phase 2 needs transcoding or an RGBA fallback; (c) FIFO-only
    presentation → latency strategy is vsync-bound; (d) the loader reports
    1.4.359 while the device caps at 1.3.359.
- Decision: **GO — the Vulkan/RADV graphics path is proven end to end on FW 13.52** (instance → device → clear+readback → SPIR-V triangle → present → clean exit, first try). Piglet stays dropped; no fallback path is warranted by these results. S1v itself gates nothing further; the next gates are S3 (TLS/C++ loader go/no-go) and S4 (APK inventory).

## Graphics pivot catches (recorded 2026-12-22, status per item)

From the pivot brief — each with a status and how it gets resolved:

1. **RADV on FW 13.52 unproven** — **RESOLVED 2026-12-23**: S1v PASSED on the user's console (all five steps, first try; raw log at `docs/logs/S1v-run1-20261223.log`).
2. **Toolchain mismatch** — RESOLVED by choice: the orbis-ports stack uses the same OpenOrbis v0.5.4 SDK we already pin (host clang/lld + overlay), not ps4-kit's PacBrew clang 21. Phase 0 build untouched; S1v builds in its own CI job.
3. **Roblox may not pick Vulkan** — OPEN/UNVERIFIED. Selection logic unknown (reported Android version, GPU/driver, extensions, server flags). `tools/inventory.sh` (S4) greps the user's APK for Vulkan strings/entry-point names as the first evidence. No assumption encoded.
4. **The libvulkan.so shim is real work** — PARTLY PRE-SOLVED: the kit's vkloader forwards the Vulkan C ABI to RADV's three ICD symbols for a statically linked eboot (S1v uses it verbatim). The Android half (`VK_KHR_android_surface` translation, swapchain behavior for a dlopen'd guest, Bionic-to-native ABI boundary at callbacks) is Phase 3 work.
5. **Zink fallback** — DEFERRED. Its lead (Nabouna32/OrbisDevKit) is a GitHub 404 (checked 2026-12-22); partial evidence, added overhead; nothing in the plan depends on it.
6. **Jaguar is weak, ~5 GB RAM** — ACKNOWLEDGED. Not promised playable. orbis-ports evidence says RADV's per-frame overhead is small (OpenGothic 45-60 fps 1080p, CPU-bound) but Roblox's workload is unknown; measured when something renders.
7. **S3 still gating** — UNCHANGED. Working graphics do not show that `libroblox.so` can load. S3 gates Phase 1 regardless of S1v's outcome. (Useful measured fact from the orbis-ports work to respect when we spawn threads: Orbis default thread stack is 64 KiB and RADV pipeline compiles want ~72 KB — compile pipelines on the main thread or raise the stack.)
8. **Third-party code runs on the user's console** — AUDIT DONE for the chosen stack (docs/GRAPHICS.md §1.1/§1.2/§4): sources read; licenses checked (MIT + one GPL-3.0-only linker script, BSD-3-Clause header); NO kernel patching or payloads found anywhere; console-side network code exists only as opt-in components we do not link; the one prebuilt artifact (the Mesa bundle) is rebuildable from source and ships a manifest naming its parents. ps4-kit's DNS/SMB/NFS runtime code flagged and avoided.
9. **Foreign plugin + payload sender** — **RESOLVED 2026-12-23 (user report)**: the user confirms "orbisnet is disabled" (`/data/OrbisNet/OrbisNet.sprx` — reported disabled; we did not independently observe the file state), and the 192.168.43.1 payload sender is identified: "the payload is just how i install apps" — it is the user's own app-installation tooling, not a third party. The security gate (no session cookie before this is dealt with) is lifted. Operational caution stays: those payloads are what SIGILL-crashed GoldHENLoader threads twice (SPIKES S1, attempt 2) and can contaminate kernel-log evidence — don't run the sender during Axiom test sessions.
10. **Unofficial client / ToS** — ACKNOWLEDGED in README. Old APKs likely refused by servers eventually; expect to track updates.

## S2 — RWX (not run)

- Question: Can Orbis map executable memory (`sceKernelMmap`), receive a copied function and call it (16 KB alignment)?
- Method: Standalone test program per PROJECT_SPEC.md Phase S.
- Result: pending
- Decision: pending

## S3 — TLS and C++ (gating) — run 1 **FAIL**, run 2 (S3b) **PASSED on console 2026-12-23**

- Question: Do guest-thread TLS access (`%fs:0x28` stack canary), C++ exceptions, `thread_local`, pthread primitives and static constructors survive when an NDK-built x86_64 `.so` is loaded and run on Orbis threads?
- Method: Build a small NDK `.so` with a C++ exception, `thread_local`, stack-protected function, `pthread_mutex`/`pthread_cond`, static constructors; load and run it on Orbis threads; report `%fs:0x28` contents and stability.
- Prepared (2026-12-23): `spikes/S3/` — `guest_s3.cpp` is built by the NDK as an Android x86_64 `.so` with `c++_static` (the shape of `libroblox.so`: S4 found no `libc++_shared.so` in its DT_NEEDED). `spike_s3.cpp` is the Orbis host: a minimal ELF loader (`sceKernelMmap` RWX, RELATIVE/GLOB_DAT/JUMP_SLOT/64/DTPMOD64/DTPOFF64 relocations, `.init_array`), general-dynamic TLS via `__tls_get_addr` + a per-thread block and `__cxa_thread_atexit_impl`, a `dl_iterate_phdr` shim that reports the guest module to the guest's own libunwind, and a bionic→Orbis pthread side table (the Phase 2 plan). The guest `.so` is embedded in the eboot (`tools/bin2c.py`), so the pkg is self-contained. TITLE_ID `AXIS00003`, content id `IV0000-AXIS00003_00-TLSANDCPP0000000`; CI job `s3-tls` (NDK download + guest build + host build) uploads artifact `Axiom-S3`. Log `/data/axiom/logs/S3.log`; the probe prints the `%fs:0x28` values, per-thread TLS counters, mutex counter (2×5000), condvar ping-pong (200 rounds), throw/catch on main and a worker thread, TLS destructor counts (2 then 3), and the unresolved-import count. `PASS` requires every check; `INCONCLUSIVE` = all checks pass but an unresolved import was trapped; `FAIL` otherwise.
- Built (2026-12-23): CI run **51328598650** on `ae76a62`, job `s3-tls` success; artifact `Axiom-S3` (pkg `IV0000-AXIS00003_00-TLSANDCPP0000000.pkg`, sha256 `381a1e66727abce4f8500f4b94294a6d33ccfc963b5fd2e4deda33fbc5dea71f`, 6,619,136 bytes). The guest uses **native ELF TLS** (PT_TLS, `__tls_get_addr`, one `R_X86_64_DTPMOD64`; no TPOFF/TLSDESC), and every one of its 40 undefined imports has a host shim (list in the artifact's `guest-undef.txt`).
- Result (2026-12-23, console run 1): **FAIL.** Raw log banked at
  `docs/logs/S3-run1-20261223.log` (36 lines, `dropped=0`, `file=ok udp=off`). The pkg
  installed and launched and the probe ran all 11 steps to its own result block (no
  trap, no crash). Guest blob 252,664 bytes mapped at `0x200368000` (size `0x4c000`,
  `min_vaddr=0`, span `0x45cf0`); dynsym 343 entries; `PT_TLS` filesz=0 memsz=8 align=4;
  `PT_GNU_EH_FRAME` present; 1,678 relocations (RELATIVE 1,208, GLOB_DAT 22, JUMP_SLOT
  73, 64 374, DTPMOD64 1, DTPOFF64/TPOFF64/TLSDESC 0, unsupported 0); `.init_array` 0
  entries; guest ABI version 1.
  - Passing checks: static constructor `0x53433354` (expected); main-thread TLS
    `bump(3)=3003` then `bump(1)=4004`; worker TLS independent (`a=5005 b=2002
    main=4004`); mutex counter 10000/10000 (rc 0/0); condvar ping-pong 200/200 (rc
    0/0); C++ throw/catch 14/14 on main and on a worker thread.
  - Failure 1 — **canary zero**: `%fs:0x28` reads 0 on the main thread (both the host
    read and the guest's own reads) and 0 on both worker threads. The slot is readable
    and stable but zero, so no per-thread stack canary is installed at `%fs:0x28` on
    Orbis threads; the guest's stack-protector check compares against a predictable
    value.
  - Failure 2 — **`thread_local` destructors never ran**: counts 0/0/0 after the
    workers exited, after the next phase and after main, expected 2/3/4. TLS values
    were correct and per-thread independent, so this is the atexit/key-destructor
    bookkeeping, not TLS addressing.
  - Verdict line: `FAIL`; `ctor=ok canary=BAD main_tls=ok worker_tls=ok mutex=ok cond=ok exc_main=ok exc_worker=ok tls_dtors=BAD unresolved=0 trap_calls=0`.
    Every guest import resolved to a host shim (`unresolved=0`, `trap_calls=0`); the
    failures are in the TLS/atexit model, not missing shims.
- Decision: **NO-GO for Phase 1 as designed** (S3 is gating and `PASS` requires every
  check). The loader core works on the console — mapping, relocations, general-dynamic
  TLS, C++ exceptions, pthread primitives and constructors all passed. Two host-side
  gaps must be fixed and re-run before the loader is built: (a) install a nonzero
  per-thread canary at `%fs:0x28` for guest threads (or prove the guest never reads
  it), and (b) make `__cxa_thread_atexit_impl` registrations run at thread exit and at
  main exit. **Phase 1 was not started.** A repeat console run (S3b) decides the gate.
  Superseded: S3b passed on console (below).

## S3b — TLS/C++ probe re-run (fixes for S3's two failures) — **PASSED on console 2026-12-23**

- Question: Same as S3, after fixing the two run-1 failures: is a real per-thread canary present at `%fs:0x28`, and do `thread_local` destructors run at thread exit and at main exit?
- Diagnosis (2026-12-23, from the run-1 artifact, no console): run 1's guest had **no `.init_array`** and `axiom_s3_tls_dtors` was compiled to `return 0`. The `CtorProbe` store was constant-folded, and `tls_probe` (the only object with a destructor) was never odr-used, so no destructor was ever registered — the destructor check could not pass. The API-21 guest also imported no `__cxa_thread_atexit_impl`; its runtime fallback registers TLS destructors at process exit, not thread exit.
- Method (fixes): (a) the host installs a nonzero per-thread canary at `%fs:0x28` around the guest run (restored before the enclosing frame returns) and runs each worker's TLS destructors before restoring it; worker canaries now gate the verdict; (b) the guest odr-uses `tls_probe` and the constructor value is `volatile`, so `-O3` cannot drop the `.init_array` entry or the destructor registration; (c) the guest targets **android-23** (first bionic with `__cxa_thread_atexit_impl`) instead of android-21; (d) host shims added for the new imports `__register_atfork` (`pthread_atfork`) and `syscall` (`SYS_gettid`=186 via `pthread_self`).
- Built (2026-12-23): CI run **51354429746** on `ed25477`, all three jobs success; artifact `Axiom-S3` (pkg `IV0000-AXIS00003_00-TLSANDCPP0000000.pkg`, sha256 `1c75971e25eec4ed8f39f1ac2666d946faa55dc85f8e74c549de6e25c8460585`, 6,619,136 bytes). Verified from the artifact: the guest's 45 undefined names are all covered by host shims; `__cxa_thread_atexit_impl` is now a weak import and the loader resolves it to the host shim (the guest's own `__cxa_thread_atexit` calls it when resolved); guest `PT_TLS` memsz=13 and `.init_array` has 1 entry (both checks are non-vacuous now).
- Result (2026-12-23, console run 2): **PASS.** Raw log banked at
  `docs/logs/S3-run2-20261223.log` (36 lines, `dropped=0`, `file=ok udp=off`). Guest
  blob 253,128 bytes mapped at `0x200368000` (size `0x4c000`, span `0x45f30`); dynsym
  351; `PT_TLS` filesz=0 memsz=13 align=4; `PT_GNU_EH_FRAME` present; 1,688 relocations
  (RELATIVE 1,210, GLOB_DAT 23, JUMP_SLOT 80, 64 374, DTPMOD64 1, unsupported 0);
  `.init_array` **1 entry**; ctor `0x53433354`.
  - Canary: main `host=guest1=guest2=0xc36c8f75bdb8d200` (**STABLE**); workers
    `a=0xa7492dc0801a9a00 b=0xc2f54ad2a156c100` (**STABLE**, distinct per thread).
  - TLS: main `bump(3)=3004` `bump(1)=4006`; workers `a=5006 b=2003 main=4006`
    (INDEPENDENT). `thread_local` destructors `after phase1=2 after phase2=3 after
    main=4` (**OK**, expected 2/3/4).
  - Mutex 10000/10000, condvar ping-pong 200/200, exceptions 14/14 on main and worker;
    `unresolved=0 trap_calls=0`.
  - Verdict: `PASS`; `ctor=ok canary=ok worker_canary=ok main_tls=ok worker_tls=ok
    mutex=ok cond=ok exc_main=ok exc_worker=ok tls_dtors=ok unresolved=0 trap_calls=0`.
- Decision: **GO for Phase 1.** The S3 gate is lifted: a guest canary at `%fs:0x28`
  is nonzero and stable per Orbis thread when the loader installs it, and
  `thread_local` destructors run at thread exit and main exit through
  `__cxa_thread_atexit_impl` + the pthread-key shim. Phase 1 (the full ELF loader)
  starts from this PASS.
- Follow-up (2026-12-23, console run 3): the same probe rebuilt on the Phase 1
  loader (`src/loader.cpp`) **PASSed again** — raw log
  `docs/logs/S3-run3-20261223.log` (35 lines; the log shows the loader's own
  map/hash/TLS/RELRO lines, `PT_GNU_RELRO protected (0x8000 bytes)`, canary stable,
  destructors 2/3/4, `unresolved=0 trap_calls=0`). The Phase 1 loader path is
  console-validated.

## S4 — PC-side inventory, no console — **COMPLETE (2026-12-23)**

- Question: Which Android libraries and undefined symbols does the user's exact Roblox APK need; do any ES3-only GL functions appear; are BMI2/AVX2/FMA3 instructions present (Jaguar cannot run them)?
- Method: `tools/inventory.sh` (Phase S tool, written 2026-12-22) over the extracted APK libraries: DT_NEEDED, undefined dynamic symbols, `gl*` symbols checked against the embedded ES2 function list (ES3-only functions flagged), **Vulkan-related strings** (dlopen targets, `VK_*` extension names, `vk*` function names — Vulkan is dlopen'd so imports alone will not show it), **entry-point names** (Java_* exports plus the known engine-driving natives), and an objdump scan for BMI2/AVX2/FMA3 (AVX2 detection requires %ymm operands — Jaguar has AVX1, so bare 128-bit integer mnemonics must not count). Results saved to `docs/`. Run on the user's PC against libraries they extracted from their own APK; the tool is read-only and the report contains symbol/string names only.
- Result (2026-12-23, run on the user's extracted libraries at `axiom_apk/x86_64/lib/x86_64/`, Termux/Android host): full report banked at `docs/S4-inventory-20261223-105941.txt` (8 files, all ELF x86-64; `libroblox.so` 121,905,560 bytes, sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`; APK version not captured). `libroblox.so`:
  - DT_NEEDED (10): `libandroid.so`, `liblog.so`, `libOpenMAXAL.so`, `libmediandk.so`, `libGLESv2.so`, `libEGL.so`, `libOpenSLES.so`, `libdl.so`, `libm.so`, `libc.so`. **No `libvulkan.so`** (it is dlopen'd); EGL/GLESv2 are linked.
  - Undefined dynamic symbols: 582 total — `gl*` 74, `egl*` 17, `vk*` **0**, android/JNI-ish 15.
  - `gl*` vs ES2 list: **74 ES2-level, 0 ES3-only**. (Four were previously miscategorised because the tool's ES2 list lacked `glDeleteBuffers/Framebuffers/Renderbuffers/Textures`; fixed in this revision.)
  - Vulkan-related strings: **2 dlopen targets** (`libvulkan.so`, `libvulkan.so.1`), **29 `VK_*` strings**, **619 `vk*` function-name strings**. Notable extensions: `VK_KHR_android_surface`, `VK_KHR_surface`, `VK_KHR_swapchain`, `VK_KHR_get_physical_device_properties2`, `VK_KHR_maintenance1/2`, `VK_KHR_multiview`, `VK_KHR_sampler_ycbcr_conversion`, `VK_KHR_bind_memory2`, `VK_KHR_get_memory_requirements2`, `VK_ANDROID_external_memory_android_hardware_buffer`, `VK_EXT_debug_utils/report/marker`, `VK_EXT_validation_features`, `VK_EXT_device_fault`, `VK_EXT_extended_dynamic_state`, `VK_EXT_queue_family_foreign`, `VK_EXT_texture_compression_astc_hdr`, `VK_GOOGLE_display_timing`. Some `VK_*` entries are truncated fragments of adjacent string data (e.g. `VK_EXT_dH`).
  - Entry points: **597 `Java_*` exports**. 18 of the 26 known engine-driving names found: `initializeNativeCode`, `nativeSetFilesDirectory`, `nativeSetCacheDirectory`, `nativeSetExternalDirectory`, `nativeSetBaseDataDirectories`, `nativeSetAssetPath`, `nativeSetRobloxVersion`, `nativeSetRobloxChannel`, `nativeSetDeviceInfo`, `nativeAppBridgeSetInitParams`, `nativePreloadFlagOverrides`, `nativeRetryInit`, `nativeAppBridgeV2InitWithParams`, `nativeAppBridgeStartLuaAppDM`, `nativeAppBridgeV2StartAppWithParams`, `nativeSetMultipleCookies`, `nativeSetUserId`, `updateOnSetCookieHandler`. **NOT present as dynamic exports: the eight surface/input callbacks** `onSurfaceCreatedNative`, `onSurfaceChangedNative`, `onSurfaceRedrawNeededNative`, `onSurfaceDestroyedNative`, `onKeyDownNative`, `onKeyUpNative`, `onTouchEventNative`, `setInputConnectionNative`; the build exports `Java_com_roblox_engine_jni_NativeGLInterface_*` (e.g. `nativePassKeyEvent`, `nativeAppBridgeV2UpdateSurface*`) instead. The Phase 4 JNI contract must be re-derived from the APK's Java side, not assumed from Cordial-era names.
  - Jaguar-hostile instruction scan: **BMI2 0, FMA3 0, AVX2 20,236** occurrences across the set — `libroblox.so` 15,453, `libbacktrace-native.so` 4,710, `libimage_processing_util_jni.so` 73, all other libraries 0. The same scan was repeated with **llvm-objdump**: identical per-library counts (15,453 / 4,710 / 73), so the numbers are not an objdump artefact. The AVX2 hits in `libroblox.so` cluster in 28 distinct 64 KiB regions; the binary contains 121 `cpuid` instructions and a `WebRTC-Agc2SimdAvx2KillSwitch` string, so runtime feature dispatch is plausible but **not proven**. Presence is not execution, but nothing in this scan shows the build is Jaguar-safe as shipped.
  - Other libraries: `libbacktrace-native`, `libdatastore_shared_counter`, `libimage_processing_util_jni` (androidx camera), `librenderscript-toolkit`, `libsurface_util_jni` (androidx camera), `libtrampoline`, `libzstd-jni-1.5.7-6` — no ES3-only GL, no Vulkan strings, no BMI2/FMA3; AVX2 only in the two listed above.
- Decision: **S4 COMPLETE, two findings.**
  1. *Graphics:* the Vulkan plan is confirmed as the right target for this client — it ships a Vulkan renderer (two dlopen targets, Android-surface/swapchain extension strings, 619 entry-point names) while importing zero `vk*` symbols, exactly the dlopen model Phase 3 plans for. Zero ES3-only GL imports means the GLES contingency is ES2-compatible too.
  2. *CPU:* the spec's assumption that Jaguar runs the binary without instruction emulation is **not supported** by this build: BMI2/FMA3 are absent but ~20k AVX2 occurrences are present. Next step is to establish whether they are behind runtime CPU dispatch (analyse the AVX2 call-site clusters) before any emulation plan; Cordial's `libbadcpu` (scalar POPCNT/MOVBE/LZCNT/TZCNT/ANDN/BLS*) would not cover AVX2.
  S4 does not lift S3's gate.
- Follow-up (2026-12-23, host-side, no console): the AVX2 clusters were checked for `cpuid` dispatch - full report `docs/S4-avx2-dispatch-20261223.md`. Result: **not proven**. The exact matcher gives **22,529** AVX2 instructions in `libroblox.so` (not 15,453: S4's matcher drops half the mnemonics in its extraction regex - a tool bug to fix before quoting the count again), in **187 functions / 37** 64 KiB regions. `cpuid` occurs 121 times (41 functions) and `xgetbv` 17 times, but **0** AVX2 functions have `cpuid` in themselves, a direct caller or a 2-hop caller, and **0** references to the AVX2 feature-flag globals appear inside any AVX2 cluster. A CPU-feature detection routine exists (it sets an AVX2 bit at global `0x7503274`) and WebRTC has an AVX2 kill switch, and 47/187 AVX2 functions are address-taken - so runtime dispatch is plausible for parts of the code, but it is not demonstrated for the clusters. Jaguar safety stays unproven; do not claim it.
- Follow-up (2026-12-23, Phase 4 Step 0, code only, no console): the runtime half is now in the tree. `src/cpu_features.cpp` logs the real CPUID feature set (and `/proc/cpuinfo`), never a spoofed one; `src/signal_guard.cpp` installs SIGILL/SIGSEGV/SIGBUS/SIGFPE/SIGABRT handlers on an alternate stack that write the fault address, guest module + offset and register state with async-signal-safe `write(2)`, then re-raise. P4 keeps it installed for the whole engine run. The gate stays **open**: only a console SIGILL (or working emulation) can prove which AVX2 path runs.

## S5 — Port feasibility (not run)

- Question: Do `mcpelauncher-linker`, `libjnivm` and `fake-jni` compile under OpenOrbis (musl, libc++, exceptions, RTTI), and is porting them better than rewriting?
- Method: Attempt minimal builds against the toolchain; record failures.
- Result: pending. Phase 4 bring-up (2026-12-23) wrote Axiom's own fake JNI (`src/android/fake_jni.cpp`, host-tested) instead of porting FalsoJNI; FalsoJNI (MIT, ProsperoBlox `third_party/FalsoJNI`) remains the fallback if the own layer proves too small. See `docs/PRIOR-ART.md`.
- Decision: pending — port vs rewrite for Phase 1/4 (the loader already chose its own implementation; the JNI layer is still being evaluated against FalsoJNI).

## S6 — Toolchain Linux pkg step — partially answered 2026-12-21

- Question: What does the pkg tool need to run on Ubuntu CI (e.g. a .NET runtime)?
- Method: Downloaded the v0.5.4 release asset (`toolchain-llvm-18.tar.gz`), extracted it and ran `bin/linux/PkgTool.Core` directly on Debian 13 (no ICU installed, OpenSSL 3 only, host clang 19 + lld 19 from Debian packages).
- Result: `PkgTool.Core` is self-contained (no `dotnet` runtime needed) but: (a) it aborts without ICU unless `DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1`; (b) its bundled `System.Security.Cryptography.Native.OpenSsl.so` probes only `libssl.so.1.1`, `libssl.so.1.0.2`, `libssl.so.1.0.0` — never `libssl.so.3` — so hosts with OpenSSL 3 only fail with "No usable version of libssl was found". With libssl 1.1 on `LD_LIBRARY_PATH`, `sfo_new/sfo_setentry`, `create-gp4` and `pkg_build` all succeeded and produced a 5.8 MB signed pkg from the generated gp4.
- Decision: The Makefile sets the invariant flag for every PkgTool call; CI installs libssl1.1 from the pinned Ubuntu focal pool URL and prepends it to `LD_LIBRARY_PATH`. Remaining: confirm the produced pkg installs and runs on the console (S0 follow-up). First data point: the main app pkg (same packaging flow) installs but crashes on boot; the probe pkg is refused by the installer (S1 attempt 1). Update (2026-12-22): the retrofitted main app pkg built by this exact flow installed AND ran to a clean exit on the console (app.log PASS); the probe pkg is still refused (attempts 1–2). Both pkgs come from the same Makefile flow and differ only in metadata and self fields (TITLE_ID AXIM00001 vs AXIM00S01, content id, TITLE, piglet PAID 0x3800000000000035 + AUTHINFO, extra linked libs) plus whatever the transfer/install route did to the file — the verbatim installer error text is what ranks these. Update (2026-12-22, attempt 3): the error text landed — CE-32957-6 = BGFT invalid content id, i.e. the S1 metadata strings, not the flow; the toolchain/PkgTool pipeline itself is fully exonerated, fix recorded under S1.
- Update (2026-12-24, Phase 4 run 4): OpenOrbis `create-fself` has a `.bss` mapping hazard. Its `GenerateProgramHeaders` computes the read-write `PT_LOAD` `Memsz` as `(last .data addr - first .data addr) + last .data size + align(.bss size, 16)`, ignoring the alignment gap between the end of `.data` and the start of `.bss`. A single `.bss` symbol with `alignas(16384)` raised `.bss` alignment to 0x4000, created a 0x3730 gap, and left the last 0x3728 bytes of `.bss` outside the mapped segment; the P4 run-4 binary faulted in `.init_array` before `main` and wrote no logs. Rule: keep `.bss` section alignment at 16 in Axiom ELFs (align large buffers by hand at runtime); verified by source and local ELF arithmetic, fix in commit `70edd8d`.

## S7 — Official PS4 client graphics-path survey (PC-side, no console) — answered 2026-12-21

- Question: Does the official PS4 Roblox client (CUSA06122) use Piglet/GLES or GNM?
- Method: `readoelf -d` on the dumped eboot.bin (read-only inspection, no patching, dump not committed to the repo).
- Result (2026-12-21, user-run): GNM. Imports `libSceGnmDriver.prx` and `libSceVideoOut.prx`. No `libScePigletv2VSH` or `libSceShaccVSH` in the NEEDED list. Also confirms `libSceNpAuth.prx` / `libSceNpManager.prx` / `libSceSigninDialog.prx` dependencies, consistent with the PSN-auth wall that blocks the official app on this console (unrelated to Axiom, which never links these modules).
- Decision: No positive or negative evidence on whether Piglet can run Roblox's GLES renderer — the official client never attempts that path, so there is no reference implementation to borrow here. S1 (the Piglet probe) was the intended source of truth; the graphics pivot (SUPERSEDED, above) makes this survey historical context: the official client's GNM path remains one more reason no official PS4 reference exists for any of Axiom's graphics plans. Do not use the dump for anything beyond this read-only comparison, and do not commit it to the repo.

## Archive of resolved assumptions

- 2026-12-21 — v0.5.4 release asset list verified via the release page: single asset `toolchain-llvm-18.tar.gz` (~152 MB); archive extracts to `OpenOrbis/PS4Toolchain/` and contains `bin/linux/{create-gp4,create-fself,PkgTool.Core,readoelf}`, `link.x`, `lib/crt1.o`, populated `samples/hello_world` (including `sce_sys/about/right.sprx`, `sce_sys/icon0.png`, `sce_module/{libc.prx,libSceFios2.prx}`), and `extra/setup-toolchain.sh`. clang/lld are NOT bundled.
- 2026-12-21 — the v0.5.4 archive also contains `samples/piglet` (full EGL/GLES sample; `sce_module/{libc.prx,libSceFios2.prx}` like hello_world) and `samples/networking` (plain BSD socket API works via musl — TCP server example with no `sceNetInit` call). Header/struct facts used by the S1 probe verified in the archive: `OrbisPglConfig` (`include/orbis/Pigletv2VSH.h`, 0x88 bytes), `OrbisPglWindow` (`include/EGL/eglplatform.h`), `ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE = 0x80000010` (`include/orbis/_types/sysmodule.h`), `sceKernelGetFsSandboxRandomWord`/`sceKernelLoadStartModule`/`sceKernelStopUnloadModule` (`include/orbis/libkernel.h`), and stub symbols `scePrecompiledShaderEntries`, `scePigletSetConfigurationVSH`, `eglCreateWindowSurface` (in `lib/libScePrecompiledShaders.so` / `lib/libScePigletv2VSH.so`). No GLES3 headers ship, so `glGetStringi` exists in the stub but is not declared — the probe uses ES2-style `glGetString` only.
- 2026-12-21 — orbisdev/liborbis (`liborbisGl/source/orbisGl.c`, master d0b11bd): no Piglet patching, no module loading, no Shacc; only `scePigletSetConfigurationVSH` with `SCE_PGL_FLAGS_USE_COMPOSITE_EXT | SCE_PGL_FLAGS_USE_FLEXIBLE_MEMORY | 0x60`, processOrder 1, and debug-position fields set to the viewport size.
- 2026-12-21 — S1 probe builds clean against v0.5.4 on Linux (clang 19/lld 19 from Debian packages, same flags as the sample): eboot.bin 620 KB, signed pkg 6.6 MB (`IV0000-AXIM00S01_00-SPIKES1000000000`, piglet-sample PAID 0x3800000000000035 + AUTHINFO). Root `make all` now builds the probe too, so CI ships both pkgs in the artifact. Console behaviour remains unverified until the user runs it.
- 2026-12-21 — S1 probe retrofitted to the shared logging header `src/axiom_log.h` (user logging rules): every line goes to `/data/axiom/logs/S1.log` (flush + fsync per line), UDP to the address in `/data/axiom/log_target.txt` if that file exists (LAN broadcast dropped), `/data/axiom/logs/last_step.txt` updated per step, step names and the final result drawn as on-screen text (3x5 bitmap font via glScissor/glClear on the probe's EGL surface — no SDL dependency), one compact `=== AXIOM RESULT: S1 ===` block at the end, log soft-capped at 300 lines, writes only under `/data/axiom/`. The phase-0 main app uses the same header so a crash leaves a `last_step.txt` breadcrumb.
- 2026-12-22 — console evidence for the logging retrofit: /data/axiom/logs/ is writable by the installed phase-0 pkg (app.log: file=ok, 10 lines, err=0, fsync-per-line survived; last_step.txt held "2 CLEAN EXIT"). UDP channel was not configured (header self-reported udp=off target=n/a) — still unverified, optional.
