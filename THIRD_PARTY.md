# THIRD_PARTY

License inventory of every component Axiom uses, links against or borrows
from. Axiom's own license is **GPL-3.0** (user committed `LICENSE` in
fd6b14b, 2026-12-21). Per PROJECT_SPEC.md section 11 (rule 6), GPL code reuse
is now license-compatible — Cordial code may be borrowed in later phases
provided each borrow is recorded here with its origin.

| Component | License | How Axiom uses it | Verified |
| --- | --- | --- | --- |
| OpenOrbis-PS4-Toolchain (v0.5.4) | GPL-3.0 | Build toolchain: headers, stub libraries, `clang` flags, `link.x`, `crt1.o`, `create-fself`, `create-gp4`, `PkgTool.Core`. The Makefile structure and packaging steps are derived from `samples/hello_world/Makefile`. | License claimed in PROJECT_SPEC.md; not redistributed — CI downloads the official release. |
| musl fork (bundled in toolchain) | MIT | The libc the ELF links against (`-lc`). | Per toolchain docs. |
| libc++ fork (bundled in toolchain) | LLVM license (Apache-2.0 w/ LLVM exceptions) | C++ standard library (`-lc++`). | License text shipped in the toolchain archive (`LICENSE`); exact terms to re-read when THIRD_PARTY review happens. |
| Cordial | GPL-3.0 | Design reference only (its `docs/` findings). **No code copied.** | Per PROJECT_SPEC.md. |
| ProsperoBlox (donoigabriel6-a11y) | GPL-3.0 | Prior-art design reference for Phase 4 (Roblox/GameActivity startup order, Java model fields). Pinned `e2df17555ce996f042933b2fffb4609471349662`. **No code copied**; see `docs/PRIOR-ART.md`. | LICENSE + source files read at the pin (2026-12-23). |
| roblox-ps5 (OdobGames) | GPL-3.0 | ProsperoBlox's upstream; prior-art reference for the same startup family and per-thread signal stacks. Pinned `6364e8017d1b86c5d891a941d928cdf398c22dca`. **No code copied.** | Repository metadata + commits read (2026-12-23). |
| FalsoJNI (bundled in ProsperoBlox `third_party/FalsoJNI`) | MIT ("Copyright 2022 Volodymyr Atamanenko") | Evaluated as a fake-JNI fallback. **Not copied**: Axiom's `src/android/fake_jni.cpp` is its own implementation. Keep this notice if any FalsoJNI file is ever taken. | LICENSE read at the pin (2026-12-23). |
| AOSP `jni.h` | Apache-2.0 | Vendored verbatim as `src/android/jni.h` (Copyright (C) 2006 The Android Open Source Project) so the fake `JNIEnv` table has the exact ABI layout the Roblox NDK build expects. The license header is kept in the file. | Copied from the development host's AOSP-derived header; notice preserved. |
| minecraft-linux (`mcpelauncher-linker`, `libjnivm`) | MIT | Planned ports for the loader (Phase 1) and JNI layers, pending S5. | Per PROJECT_SPEC.md; re-verify in repos before porting. |
| fake-jni | MIT (per PROJECT_SPEC.md) | Candidate JNI layer, pending S5. | To verify before use. |
| AOSP bionic | Apache-2.0 | libc behavior and header-layout reference for the generated ABI tables. | Per PROJECT_SPEC.md. |
| AGDK GameActivity | Apache-2.0 | Defines the activity/surface/input contract the engine uses. | Per PROJECT_SPEC.md. |
| SDL-PS4 (OpenOrbis/SDL-PS4, port by znullptr) | UNVERIFIED | NOT USED. Was the optional Phase 3 bring-up path; the Piglet/GLES graphics plan it served is superseded (2026-12-22 pivot). Kept as reference only; check its license before any future use. | Not used; no audit performed. |
| orbisdev/liborbis | UNVERIFIED | NOT USED. Piglet usage reference (GLES 2.0 + Piglet samples); superseded by the Vulkan pivot. | Not used; no audit performed. |
| orbis-ports/mesa-ps4 | MIT (Mesa upstream is MIT) | THE PS4 VULKAN DRIVER. Consumed as the prebuilt bundle release `orbis-mesa-1a59cc147b54` (headers + static RADV archives + manifest naming its parents), pinned to commit `1a59cc147b54e3970814b37313e2f27357672e9d` (branch `orbis` tip) — the bundle is reproducible from that source via its own build script. Provides RADV + `wsi_orbis.c` (headless present → VideoOut flips). | License read in-repo; evaluation and audit in docs/GRAPHICS.md §1.1. |
| orbis-ports/orbis-compat | MIT, with two named exceptions: `include/sys/ioccom.h` BSD-3-Clause and `cmake/orbis-tls.ld` **GPL-3.0-only** (it is the OpenOrbis `link.x` corrected — compatible: Axiom is GPL-3.0) | Platform overlay over the same OpenOrbis v0.5.4 SDK: corrected pthread attr types, stat/mmap/paths interposers, a sleeping futex (`_umtx_op` raw syscall is ENOSYS on Orbis), clock_gettime fix, 64 KiB thread-stack floor, execinfo/crash reporting. Pinned `6922a7b6f4291a28edd239f1a4db50ed7aa00359`; built from source in CI with its own checks. | License ledger in the repo (LICENSING.md); audit in docs/GRAPHICS.md §1.1. |
| orbis-ports/orbis-porting-kit | MIT, same `orbis-tls.ld` GPL-3.0-only exception | Tooling: CMake toolchain file (`cmake/ps4-openorbis.cmake`), the **vkloader** (Vulkan C ABI: vkloader.c + 771 generated weak thunks forwarding to RADV's three ICD symbols), `scripts/ps4/make-pkg.sh` + deploy/logs scripts (packaging mirrors our S6-proven PkgTool flow and self-resolves OpenSSL 1.1), `examples/triangle` (RADV on-screen example, verified on hardware 2026-09-17 upstream). Pinned `213b0c38ff25ea7ca402c8844a6494086d0f1cae`. | License read in-repo; audit in docs/GRAPHICS.md §1.1. |
| Mesa (upstream) | MIT | Upstream of mesa-ps4; the RADV driver and the Vulkan headers in the bundle are Mesa's. Not redistributed — CI downloads the pinned bundle; rebuildable from source. | Per mesa-ps4. |
| iHaiDeeZ/ps4-kit | MIT ("Copyright (c) 2026 ShiroKlein"; Mesa patches under Mesa's MIT; dlmalloc keeps Doug Lea's notice) | **Evaluated, NOT used** (runner-up in docs/GRAPHICS.md §1.2): integrated kit with PacBrew OpenOrbis + clang 21 and Mesa 26.0.8 RADV. Documented fallback if the orbis-ports overlay fails on 13.52 in a diagnosable way. Flagged: its runtime carries DNS/SMB/NFS client code (network surface we do not want). | README + LICENSE read; ConkerLR-PS4 readme cross-checked. |
| glslang (Khronos) | Apache-2.0 | Host-side build tool only (CI + build host): compiles tri.vert/tri.frag to SPIR-V at build time and embeds the arrays. Never shipped to the console. | Tool of the orbis-porting-kit triangle example; license per the glslang repository. |
| Vulkan headers | MIT (Khronos; shipped inside the Mesa bundle's include/) | Compile-time headers for the probe, pinned to the exact copy RADV was built against (a mismatched vulkan_core.h is a silent struct-layout bug). | Part of the orbis-mesa bundle manifest. |
| Moonlight-ps4 | UNVERIFIED | CI/packaging pattern reference only, not a dependency. | Check before borrowing anything. |
| Sober | Closed source | Conceptual reference only. Nothing used, nothing copied. | — |
| Roblox Android APK libraries | Proprietary (Roblox) | NEVER committed or distributed. The user extracts them from their own APK and uploads them to their own console. | — |
| Sony Orbis system modules (`right.sprx`, sample sce_sys icons) | Proprietary (Sony) | `right.sprx` and the sample icons are copied at build time from the toolchain's hello_world sample, never committed to this repo. Sony GPU modules (Piglet/Shacc/GnmDriver) are NOT loaded by the S1v probe or later phases: RADV submits GNM command buffers directly from userland and links only the `-lSceGnmDriver`/`-lSceVideoOut` stubs. | — |

Note on the GPL-derived build files: the Makefile and packaging flow in this
repository are derived from the GPL-3.0 hello_world sample (the build flags
themselves — target triple, `-isysroot`, linker script, fself/paid flags — are
functional constants of the toolchain). Axiom is GPL-3.0, so the derivation is
license-compatible and no rewrite is needed; the flags/structure provenance is
kept documented here for completeness.
