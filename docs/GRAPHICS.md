# GRAPHICS.md — the Vulkan pivot: research, decision and pins

Written 2026-12-22 when Axiom dropped Piglet and switched the graphics plan to
Vulkan through a PS4 port of Mesa RADV. Everything below was read from the
candidates' actual repositories (file paths and commit SHAs given) — nothing is
taken from a README blurb without reading the file behind it. This document is
the authority on graphics; PROJECT_SPEC.md points here wherever they overlap.

## 0. Why the pivot

**Roblox's own minimum spec was re-verified, and the old assumption is dead.**

- The official help page ([Roblox Mobile System Requirements](https://en.help.roblox.com/hc/en-us/articles/203625474-Roblox-Mobile-System-Requirements), fetched 2026-12-22) says: *"The Roblox application requires Android OS 8.0 or higher"* and *"Android devices need to support at least OpenGL ES 3.0"*. **No GLES2 requirement anywhere; no mention of Vulkan on that page.**
- Roblox launched its Android Vulkan renderer in 2018 (Arseny Kapoulkine,
  ["Getting Faster and Leaner on Mobile: Optimizing Roblox with Vulkan"](https://medium.com/@zeuxcg/getting-faster-and-leaner-on-mobile-optimizing-roblox-with-vulkan-7c79950fef69), June 2020: *"In 2018, we've launched our Vulkan renderer and since then it has been steadily growing in market share compared to our OpenGL renderer"*). The engine's own render-architecture talk (Kapoulkine, *The (rendering) Architecture of Roblox*, Engine Architecture conference 2021 PDF) states the engine delivers worlds *"from GLES2/DX9 devices up to DX11/Vulkan/Metal"*.
- Consequence for Axiom: PROJECT_SPEC.md assumed Piglet (an ES 2.0-class
  module, per the OpenOrbis sample and SDL-PS4) could serve Roblox's
  *"mandatory GLES2 path"*. Current builds officially require **ES 3.0-class**
  at minimum, Piglet ships no ES3 headers (verified against the v0.5.4 archive,
  see SPIKES S1), and a Vulkan renderer exists in the target client. S1's
  console evidence (attempt 4: `eglGetDisplay` → `EGL_NO_DISPLAY` even with the
  sample-identical configuration, on FW 13.52) independently showed the Piglet
  path is blocked at display acquisition. Both the spec error and the console
  evidence point the same way: **drop Piglet, target Vulkan.**

**What decides Vulkan vs GLES inside the Roblox client: UNVERIFIED.** It plausibly
depends on reported Android version, GPU/driver detection, Vulkan extension
checks, or server-side flags. Nothing read states the rule; the client binary
decides. Do not assume — `tools/inventory.sh` (S4) greps the user's own APK for
Vulkan-related strings and entry-point names, and that output ranks this
question. Until then every statement about the selection logic is a hypothesis.

## 1. Candidates evaluated

Three leads were given. Each was read before judging. The table is per the
pivot brief: license (vs our GPL-3.0), toolchain, firmware evidence, kernel
patching / payload requirements, writes outside /data, network access, and
prebuilt binaries that cannot be rebuilt from source.

### 1.1 orbis-ports stack — **CHOSEN**

An organisation of five repositories, all public, all by Mikołaj Mikołajczyk.
This is the stack that first got RADV running on a PS4.

| repo | what it is | license | pinned |
| --- | --- | --- | --- |
| [orbis-ports/mesa-ps4](https://github.com/orbis-ports/mesa-ps4) | Mesa fork, branch `orbis`: no-DRM winsys arm, `CHIP_LIVERPOOL`/`GLADIUS`, `wsi_orbis.c` (headless present → `sceVideoOutRegisterBuffers` + `sceVideoOutSubmitFlip`), GNM submission under GoldHEN | MIT (Mesa upstream is MIT) | `1a59cc147b54e3970814b37313e2f27357672e9d` (branch `orbis` tip) = prebuilt bundle release `orbis-mesa-1a59cc147b54` (published 2026-09-18) |
| [orbis-ports/orbis-compat](https://github.com/orbis-ports/orbis-compat) | Platform overlay on top of the **same OpenOrbis v0.5.4 SDK we already use**: corrected pthread attr types (measured on hardware), `struct stat` interposer, mmap interposers, a futex that actually sleeps (`_umtx_op` raw syscall is ENOSYS on Orbis; raw syscalls are refused wholesale), `clock_gettime` fix (the SDK ships Linux clock ids over a FreeBSD kernel — the "monotonic" clock ran at ~15% real time), 64 KiB default thread-stack floor, `execinfo.h`, crash reporting | MIT, with two named exceptions: `include/sys/ioccom.h` (BSD-3-Clause) and `cmake/orbis-tls.ld` (**GPL-3.0-only** — it is the OpenOrbis `link.x` corrected; fine for Axiom, which is GPL-3.0) | `6922a7b6f4291a28edd239f1a4db50ed7aa00359` (tip; docs-only archive notice on top) |
| [orbis-ports/orbis-porting-kit](https://github.com/orbis-ports/orbis-porting-kit) | The tooling: CMake toolchain file (`cmake/ps4-openorbis.cmake`), **vkloader** (`vkloader.c` + 771 generated weak thunks = the Vulkan C ABI forwarding to RADV's three ICD symbols), packaging (`scripts/ps4/make-pkg.sh` mirrors our S6-proven PkgTool flow and self-resolves OpenSSL 1.1), `deploy.sh`, `logs.sh`, `examples/triangle` | MIT, same `orbis-tls.ld` GPL-3.0-only exception | `213b0c38ff25ea7ca402c8844a6494086d0f1cae` (tip; docs-only archive notice on top) |
| [orbis-ports/ps4-mesa-docs](https://github.com/orbis-ports/ps4-mesa-docs) | The written record of the RADV port: running handoff, plan, five research investigations, radeon_info dumps, CTS guide | MIT | reference only, read 2026-12-22 |

**License compatibility with GPL-3.0:** MIT components are unproblematic. The
one GPL-3.0-only file (`orbis-tls.ld`) is a linker script (directs the linker,
not linked into the output) and Axiom is GPL-3.0 anyway — compatible either way.

**Toolchain:** the stock OpenOrbis SDK **v0.5.4** (`toolchain-llvm-18.tar.gz` —
byte-identical `create-fself`/`link.x` to a developer install, measured and
recorded in the kit's action comments) plus host clang/lld/llvm from apt and
the orbis-compat overlay. **This is our current toolchain, not a new one** —
the exact reason it ranks first. Include order is load-bearing and encoded in
the toolchain file (libc++ first, overlay between it and the SDK C headers,
`-include orbis_prefix.h`).

**Firmware tested:** no file read in the organisation names a firmware version.
The console evidence is a GoldHEN PS4 installing pkgs from `/data/pkg` over FTP
port 2121 (same shape as our S0 profile; the maintainer's console IP
192.168.100.2 appears in scripts). **FW 13.52 is therefore UNPROVEN for this
stack — that is precisely what spike S1v decides.** The maintained GPU target
(`CHIP_LIVERPOOL`, GCN 1.1) covers the Slim's Belize APU class; `GLADIUS` (Pro)
is also handled but irrelevant to us.

**Kernel patching / payloads:** none found anywhere in the four repositories.
Everything is userland under GoldHEN: `sceKernelMmap`/`sceKernelMprotect` for
memory, GNM submission through the driver's own user-mapped rings, and the
kernel's GPU page tables reached *via the documented syscall surface*
(ps4-mesa-docs: "`sceKernelMprotect` reaches the GPU's page tables. Measured.").
No .bin payloads, no BinLoader, no kernel module. Axiom ships none of this as
payloads anyway — it is pkg-only (S0 decision).

**Writes outside /data:** the pkg installs under `/data/pkg` and the runtime
writes logs and env files under `/data` (`/data/orbis-env.txt`, mesa logs).
Package content installs under `/data/pkg` and app data as installed. Nothing
writes to system paths in anything read.

**Network access:** the console-side code has no telemetry. The optional
`ps4_app`/`orbis_netlog` components link `-lSceNet` and are **opt-in targets**
(not in the default archive) — we will not add them. FTP upload happens from
the PC. ps4-kit, by contrast, carries DNS + SMB/NFS client code in its runtime
(flagged under 1.2).

**Prebuilt binaries:** exactly one — the **Mesa bundle** release
`orbis-mesa-1a59cc147b54` (~16 MB gzipped): RADV static archives
(`libvulkan_radeon.a`, gallium, EGL/GLES stubs) **plus the matching Vulkan
headers plus a `manifest.txt` naming its parents** (including the list of
orbis-compat symbols the archives import, which CI asserts against the overlay
about to be linked). It is produced by mesa-ps4's release workflow from the
pinned commit; headers and archives ship as one asset precisely because a
mismatched `vulkan_core.h` is a silent struct-layout bug. **Rebuildable from
source** via `mesa-ps4/ps4/build.sh` if ever needed — the bundle is a
determinism convenience, not an opaque blob. Everything else (overlay archive,
vkloader, our probe) is built from source in CI.

**Console evidence (from ps4-mesa-docs HANDOFF.md, each line a separate run):**
- Vulkan CTS (`deqp-vk`, CTS 1.4.6.1 fork) runs on the console: `dEQP-VK.memory.*` **6363/6363**, `object_management.multithreaded_*` 134/134, conditional_rendering 906 for 21 failures, geometry 180/181. Known open defects are documented (GS rings undersized in two ways, `event.device_set_reset`, transform_feedback cluster) — the record is honest about them.
- **OpenGothic 45–60 fps at 1920×1080** through RADV (Vulkan), vs 30 fps on the project's earlier native GNM backend.
- RetroArchV, Sonic 3 A.I.R. ports exist on the org's website; `examples/triangle` (RADV → headless surface → swapchain → SPIR-V pipeline → present) **verified on hardware 2026-09-17** per the kit README.
- Also measured there, and directly relevant to our later phases: default thread stack is **64 KiB** (Sony's number) — every pipeline compile wants ~72 KB of frame; first `vkCreateGraphicsPipelines` must run on a 2 MB-stack thread or the overlay's interposer.

**Caveats recorded honestly:**
- orbis-compat and orbis-porting-kit are **archived**: their READMEs say they
  are superseded by an "orbsdk" repository that **is not visible on GitHub**
  (org listing 2026-12-22 shows exactly five repos, no orbsdk). Archived is not
  broken — the org's own ports still build against these trees — but the
  successor is unavailable, so we pin the archived tips by SHA and treat them
  as frozen. If orbsdk is ever published, migrating is a later decision.
- mesa-ps4's branch is "one staged change set" over upstream Mesa; its own
  docs warn records go stale. We read code/files, not summaries, and pin SHAs.
- The `orbis-compat` @ tip includes one feature commit (the shared JIT arena,
  `1f87342`, 2026-09-18) whose own message says "Not yet run on hardware" —
  it is named-API (`orbis_jit_*`) reached only by callers, so S1v does not
  exercise it; recorded here so nobody assumes it was console-proven.

### 1.2 iHaiDeeZ/ps4-kit — runner-up

[ps4-kit](https://github.com/iHaiDeeZ/ps4-kit) ("The shared PS4 homebrew base
of iHaiDeeZ's ports"). Read: `README.md`, `LICENSE`, `gpu/` tree, plus the
dependent port [ConkerLR-PS4](https://github.com/iHaiDeeZ/ConkerLR-PS4)
(readme) which pins ps4-kit commit `873ff7a`.

- **License:** MIT ("Copyright (c) 2026 ShiroKlein"), Mesa patches covered by Mesa's MIT, dlmalloc keeps Doug Lea's notice. GPL-compatible.
- **What it is:** an integrated kit — its own toolchain layer (**PacBrew OpenOrbis at `/opt/pacbrew/ps4/openorbis`, clang/LLVM 21 + libc++ 21**, `-march=btver2`), a runtime (dlmalloc heap, stdio locks, file layer, thread priorities), diagnostics (crash log, profilers), **Mesa 26.0.8 + RADV as 35 PS4 patches with a Vulkan swapchain on VideoOut**, vkd3d (D3D12), an experimental D3D9 subset, CMake integration (`ps4-kit.cmake`: `ps4_kit_link_mesa`), packaging + FTP upload scripts, and `samples/kit-test` (console self-test).
- **Console evidence:** its ports run — Conker: Live & Reloaded at native 60 fps/1080p via RADV (`nv2a_vk`), xemu-ps4 boots Halo 2's title screen, plus Tekken Tag 2, Etterna, Godot, Space Cadet Pinball. ConkerLR was *"developed on a launch-model PS4"*; bug reports are asked to include firmware — **no firmware version is stated in anything read; FW 13.52 unproven here too.**
- **Kernel patching/payloads:** none found. Writes under `/data/<port>/` and pkg installs. Console network: upload from PC.
- **Why not chosen (ranked):**
  1. **Toolchain divergence** — PacBrew OpenOrbis + clang 21 is a *second* toolchain our CI would have to install and keep working alongside v0.5.4; the pivot brief flagged exactly this mismatch (its catch #2). The orbis-ports stack runs on the SDK we already pin.
  2. **No prebuilt Mesa** — `gpu/build-mesa.sh` builds Mesa 26.0.8 from source on the build host (heavy, slow CI, more moving parts); orbis-ports publishes a pinned, header-matched bundle.
  3. CMake-centric integration designed for its own kit layout; our repo is GNU-make based on the SDK's Makefile flow. (Not decisive on its own.)
  4. Runtime surface we do not need (DNS/SMB/NFS client code under `/net`, thread-priority scheduler) — more code to audit before it runs on the user's console, not more value for S1v.
- Kept as the documented fallback: if the orbis-ports overlay proves broken on 13.52 in a way S1v can diagnose, ps4-kit is the second candidate to try, and its `samples/kit-test` is a comparable self-test.

### 1.3 Nabouna32/OrbisDevKit — dead lead

`GET /repos/Nabouna32/OrbisDevKit` → **404 Not Found** (checked 2026-12-22).
The repository does not exist publicly (renamed, deleted, or made private).
Nothing can be evaluated; the prompt scoped it to a possible **Zink fallback**
(OpenGL-on-Vulkan) anyway. Fallback status: if RADV works but a GLES path is
ever needed for something Roblox still does through EGL, Zink-on-RADV remains
a *hypothesis* — it adds overhead, its PS4 evidence is partial (the prompt's
catch #5), and with GLES2/GLES3 questions now mooted by the Vulkan plan it is
deferred without a lead. Recorded in SPIKES.md; no repo pinned because none
exists to pin.

## 2. Decision

**Use the orbis-ports stack. Exact pins:**

| component | pin | used as |
| --- | --- | --- |
| mesa-ps4 | `1a59cc147b54e3970814b37313e2f27357672e9d` | prebuilt bundle release `orbis-mesa-1a59cc147b54` (headers + static RADV archives + manifest) |
| orbis-porting-kit | `213b0c38ff25ea7ca402c8844a6494086d0f1cae` | CMake toolchain file, vkloader, `make-pkg.sh` (checked out in CI) |
| orbis-compat | `6922a7b6f4291a28edd239f1a4db50ed7aa00359` | overlay headers + `liborbis-compat.a` (built from source in CI by the setup action) |
| setup-orbis action | `orbis-ports/orbis-porting-kit/.github/actions/setup-orbis@v1.0.0` | installs SDK v0.5.4 + overlay @ pin + Mesa bundle @ pin, exports `OO_PS4_TOOLCHAIN`/`ORBIS_COMPAT_DIR`/`ORBIS_MESA_SRC`/`ORBIS_MESA_BUILD`, asserts Mesa's recorded imports are still defined by the overlay |
| OpenOrbis SDK | `v0.5.4` (unchanged) | build + packaging, same as Phase 0 |

**Why (condensed):** same SDK we already pin (zero toolchain churn on the
working Phase 0 build, which stays intact and untouched); prebuilt,
header-matched, manifest-bearing RADV bundle (CI never builds Mesa); the
vkloader shim already solves the "libvulkan.so shim" half for a statically
linked eboot (S1v uses it verbatim); strongest and most honestly documented
console evidence of any candidate (CTS numbers, not screenshots); MIT
throughout except one GPL-3.0-only linker script that suits us fine; no kernel
patching, no payloads, no console network access, no unrebuildable prebuilts.

**What stays ours (not delegated to the stack):** the Bionic/JNI/loader layers
of Axiom (Phases 1/2/4), the future `libvulkan.so` shim that Roblox's
`dlopen("libVulkan.so")` will find — for S1v the engine-facing surface is the
kit's vkloader thunks; the Android-surface translation (`VK_KHR_android_surface`
→ PS4 presenter) is Phase 3 work built on the same RADV + `wsi_orbis` bottom
half. Logging stays `src/axiom_log.h`. Packaging conventions (TITLE_ID
`[A-Z]{4}[0-9]{5}`, CE-32957-6 lesson) stay ours — the spike's ID is
`AXIS00002`, content id `IV0000-AXIS00002_00-VULKANS1V0000000`.

## 3. Architecture S1v rides on (one paragraph)

There is no Vulkan loader and no ICD registry on Orbis, and there cannot be
one: the eboot is statically linked. RADV is linked in as a static archive
(`libvulkan_radeon.a`) which exports only the three ICD entry points
(`vk_icdGetInstanceProcAddr`, `vk_icdNegotiateLoaderICDInterfaceVersion`,
`vk_icdGetPhysicalDeviceProcAddr`); the vkloader defines the ~130 `vk*` entry
points a program calls and forwards each through the ICD door. Presentation:
the app creates a `VK_EXT_headless_surface` (the one platform-specific line);
mesa-ps4's `wsi_orbis.c` turns swapchain presents into
`sceVideoOutRegisterBuffers` + `sceVideoOutSubmitFlip` — a real flip, not a
copy. The driver submits GNM command buffers directly to the GPU under
GoldHEN, with VRAM-domain allocations backed by the GARLIC pool (measured on
the orbis-ports console: coherent-bus traffic was the single biggest frame
cost until moved). The link also pulls `libz.a` (RADV's shader disk cache
imports deflate/inflate/crc32) and `-lSceGnmDriver -lSceVideoOut`.

## 4. Risks this plan carries (mapped to the pivot brief's catches)

| # | catch | status / how we resolve it |
| --- | --- | --- |
| 1 | Nothing shows these RADV ports on FW 13.52 | **UNPROVEN by design.** No candidate documents a firmware version. S1v is written to answer exactly this on the user's console; nothing else may claim 13.52 support until it passes. |
| 2 | Toolchain mismatch | Resolved by choosing the stack that uses our pinned SDK v0.5.4. The Phase 0 build (`make`, S1 piglet pkg) is untouched; S1v builds in a separate CI job and lands as a separate artifact. |
| 3 | Roblox may not pick its Vulkan renderer | UNVERIFIED — selection logic unknown; `tools/inventory.sh` (S4) greps the user's APK for Vulkan strings/entry points as the first real evidence. No assumption is encoded anywhere. |
| 4 | The libvulkan.so shim is real work | Partly pre-solved: the kit's vkloader forwards the Vulkan C ABI to RADV's ICD symbols for a statically linked eboot (S1v uses it verbatim). The *Android* half — `VK_KHR_android_surface` translation and swapchain behaviour for a `dlopen`ed guest — is Phase 3, built on `wsi_orbis`'s presenter. |
| 5 | Zink is only a fallback | Deferred; its lead (OrbisDevKit) is a 404. Nothing in the plan depends on it. |
| 6 | Jaguar is weak, ~5 GB RAM | Not promised playable. The orbis-ports evidence (OpenGothic 45–60 fps 1080p, CPU-bound frames) says the driver adds little per-frame overhead, but Roblox's workload is unknown. Measured on console when something renders. |
| 7 | S3 (TLS and C++) still gating | Unchanged: working graphics do not prove `libroblox.so` loads. S3 stays gating for Phase 1. |
| 8 | Third-party code runs on the user's console | Done for this decision: sources read, licenses checked (above), no kernel patching or payloads found, console-side network code opt-in and not used, the one prebuilt bundle is rebuildable and manifest-named. The audit note is this file. |
| 9 | Foreign plugin `/data/OrbisNet/OrbisNet.sprx` + payloads from 192.168.43.1 | **CLOSED 2026-12-23 (user report):** "orbisnet is disabled", and the payload sender is the user's own app-installation tooling ("the payload is just how i install apps") — not a third party. The no-session-cookie gate is lifted; banked as user report (file state not independently observed). Caution kept: don't run the sender during Axiom test sessions (it SIGILL-crashed GoldHENLoader twice — SPIKES S1). |
| 10 | Unofficial client / ToS / old APKs | Unchanged and stated in README: research-only, account risk is the user's, update-tracking expected as servers refuse old clients. |

## 5. Sources actually read (not summaries)

- en.help.roblox.com article 203625474 (fetched verbatim 2026-12-22)
- medium.com/@zeuxcg "Optimizing Roblox with Vulkan" (2020; snippet verified via search, page body behind Cloudflare — the 2018 launch claim is corroborated by the Reboot Develop Red 2019 Khronos events page and the engine-architecture 2021 PDF)
- enginearchitecture.org *The (rendering) Architecture of Roblox* (2021) PDF
- github.com/iHaiDeeZ/ps4-kit: README.md, LICENSE, gpu/ tree listing
- github.com/iHaiDeeZ/ConkerLR-PS4: README.md
- github.com/orbis-ports: org repo listing; mesa-ps4 releases (5 bundles listed, latest `orbis-mesa-1a59cc147b54`)
- orbis-ports/ps4-mesa-docs: README.md, docs/HANDOFF.md (full)
- orbis-ports/orbis-compat: README.md (full, incl. §2/§3/§6/§7/§9)
- orbis-ports/orbis-porting-kit @ v1.0.0 and main tip: README.md, cmake/ps4-openorbis.cmake, cmake/ps4-package.cmake, vkloader/CMakeLists.txt, examples/triangle/{CMakeLists.txt,triangle.c}, .github/actions/setup-orbis/action.yml, scripts/ps4/ listing, scripts/ps4/make-pkg.sh
