# SPIKES

Every spike is recorded as **Question / Method / Result / Decision**. S1 and S3
are gating: do not continue past them without console results. Results are
filled in from user-provided console output only — never invented.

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

## S3 — TLS and C++ (gating) (not run)

- Question: Do guest-thread TLS access (`%fs:0x28` stack canary), C++ exceptions, `thread_local`, pthread primitives and static constructors survive when an NDK-built x86_64 `.so` is loaded and run on Orbis threads?
- Method: Build a small NDK `.so` with a C++ exception, `thread_local`, stack-protected function, `pthread_mutex`/`pthread_cond`, static constructors; load and run it on Orbis threads; report `%fs:0x28` contents and stability.
- Result: pending
- Decision: pending — go/no-go for the loader design (Phase 1).

## S4 — PC-side inventory, no console (not run)

- Question: Which Android libraries and undefined symbols does the user's exact Roblox APK need; do any ES3-only GL functions appear; are BMI2/AVX2/FMA3 instructions present (Jaguar cannot run them)?
- Method: `tools/inventory.sh` (Phase S tool, written 2026-12-22) over the extracted APK libraries: DT_NEEDED, undefined dynamic symbols, `gl*` symbols checked against the embedded ES2 function list (ES3-only functions flagged), **Vulkan-related strings** (dlopen targets, `VK_*` extension names, `vk*` function names — Vulkan is dlopen'd so imports alone will not show it), **entry-point names** (Java_* exports plus the known engine-driving natives), and an objdump scan for BMI2/AVX2/FMA3 (AVX2 detection requires %ymm operands — Jaguar has AVX1, so bare 128-bit integer mnemonics must not count). Results saved to `docs/`. Run on the user's PC against libraries they extracted from their own APK; the tool is read-only and the report contains symbol/string names only.
- Result: pending
- Decision: pending

## S5 — Port feasibility (not run)

- Question: Do `mcpelauncher-linker`, `libjnivm` and `fake-jni` compile under OpenOrbis (musl, libc++, exceptions, RTTI), and is porting them better than rewriting?
- Method: Attempt minimal builds against the toolchain; record failures.
- Result: pending
- Decision: pending — port vs rewrite for Phase 1/4.

## S6 — Toolchain Linux pkg step — partially answered 2026-12-21

- Question: What does the pkg tool need to run on Ubuntu CI (e.g. a .NET runtime)?
- Method: Downloaded the v0.5.4 release asset (`toolchain-llvm-18.tar.gz`), extracted it and ran `bin/linux/PkgTool.Core` directly on Debian 13 (no ICU installed, OpenSSL 3 only, host clang 19 + lld 19 from Debian packages).
- Result: `PkgTool.Core` is self-contained (no `dotnet` runtime needed) but: (a) it aborts without ICU unless `DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1`; (b) its bundled `System.Security.Cryptography.Native.OpenSsl.so` probes only `libssl.so.1.1`, `libssl.so.1.0.2`, `libssl.so.1.0.0` — never `libssl.so.3` — so hosts with OpenSSL 3 only fail with "No usable version of libssl was found". With libssl 1.1 on `LD_LIBRARY_PATH`, `sfo_new/sfo_setentry`, `create-gp4` and `pkg_build` all succeeded and produced a 5.8 MB signed pkg from the generated gp4.
- Decision: The Makefile sets the invariant flag for every PkgTool call; CI installs libssl1.1 from the pinned Ubuntu focal pool URL and prepends it to `LD_LIBRARY_PATH`. Remaining: confirm the produced pkg installs and runs on the console (S0 follow-up). First data point: the main app pkg (same packaging flow) installs but crashes on boot; the probe pkg is refused by the installer (S1 attempt 1). Update (2026-12-22): the retrofitted main app pkg built by this exact flow installed AND ran to a clean exit on the console (app.log PASS); the probe pkg is still refused (attempts 1–2). Both pkgs come from the same Makefile flow and differ only in metadata and self fields (TITLE_ID AXIM00001 vs AXIM00S01, content id, TITLE, piglet PAID 0x3800000000000035 + AUTHINFO, extra linked libs) plus whatever the transfer/install route did to the file — the verbatim installer error text is what ranks these. Update (2026-12-22, attempt 3): the error text landed — CE-32957-6 = BGFT invalid content id, i.e. the S1 metadata strings, not the flow; the toolchain/PkgTool pipeline itself is fully exonerated, fix recorded under S1.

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
