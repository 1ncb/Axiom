# SPIKES

Every spike is recorded as **Question / Method / Result / Decision**. S1 and S3
are gating: do not continue past them without console results. Results are
filled in from user-provided console output only — never invented.

## S0 — Console profile (not run)

- Question: What firmware and GoldHEN version does the console run, and how is homebrew launched (installed `.pkg` vs ELF-loader payload)?
- Method: User reports firmware, GoldHEN version and launch method; optionally run the Phase 0 pkg and report what happens.
- Result: pending
- Decision: pending

## S1 — Piglet probe (gating) (prepared, not run)

- Question: Is Piglet usable as an ES 2.0-class renderer from Orbis userland — which module paths exist, what GL version/strings does it report, and does GLSL ES 1.00/3.00 compile? Why does liborbis patch Piglet after loading it?
- Method: Standalone test program: enumerate `/system/common/lib/` (and other plausible locations), load Piglet and Shacc following liborbis/SDL-PS4, create a context, print `GL_VERSION`, `GL_SHADING_LANGUAGE_VERSION`, `GL_EXTENSIONS`, `GL_MAX_TEXTURE_SIZE`; compile one GLSL ES 1.00 and one 3.00 shader; clear to four channel values (0x33, 0x66, 0x99, 0xFF) and `glReadPixels` them back.
- Prepared (2026-12-21): probe written at `spikes/S1/` (run/build instructions in its README; CI ships the probe pkg in the build artifact). Research changed the pattern source: the v0.5.4 archive itself ships `samples/piglet` — module loading is `sceKernelLoadStartModule(path, 0, NULL, 0, NULL, &mstart)` from the sandbox prefix returned by `sceKernelGetFsSandboxRandomWord()` (`/<word>/common/lib/`), then `scePigletSetConfigurationVSH` with `OrbisPglConfig` (flags `ORBIS_PGL_FLAGS_USE_COMPOSITE_EXT | ORBIS_PGL_FLAGS_USE_FLEXIBLE_MEMORY | 0x60`), then a plain EGL 1.4 flow where the native window is an `OrbisPglWindow` (declared in `EGL/eglplatform.h` under `__PIGLET__`, `uID` in [0-7]). The sample links `-lScePigletv2VSH -lScePrecompiledShaders` and notes "PS4's glShaderBinary only has format 0 which is PSSL" — it never calls `glShaderSource`, so runtime-GLSL acceptance stays an open question the probe answers directly. The liborbis half-question resolved differently than the spec assumed: `liborbisGl/source/orbisGl.c` (master, d0b11bd) performs NO patching after load and calls only `scePigletSetConfigurationVSH` with the same flag triple; it has no `sceKernelLoadStartModule` calls (modules assumed preloaded) and no `libSceShaccVSH` use — the "liborbis patches Piglet" claim is not confirmed by that source, so the probe follows the toolchain sample (no patching). The probe additionally attempts an ES3 context (`EGL_CONTEXT_CLIENT_VERSION 3`), tries loading `libSceShaccVSH.sprx` (loadability only — no OpenOrbis stub/header exists for its exports), and runs a precompiled `glShaderBinary` control test. Log channels: stdout + UDP broadcast (`255.255.255.255:9023`, direct IP optional) + `/data/axiom/spike_s1.log`; the latter two are unverified on console and report their own status in the run summary.
- Result: pending
- Decision: pending — go/no-go for the graphics path.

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
- Method: `tools/inventory.sh` (Phase S5 tool) over the extracted APK libraries: DT_NEEDED, undefined symbols, `gl*` symbols checked against the ES2 function list, objdump scan for BMI2/AVX2/FMA3. Results saved to `docs/`.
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
- Decision: The Makefile sets the invariant flag for every PkgTool call; CI installs libssl1.1 from the pinned Ubuntu focal pool URL and prepends it to `LD_LIBRARY_PATH`. Remaining: confirm the produced pkg installs and runs on the console (S0 follow-up).

## Archive of resolved assumptions

- 2026-12-21 — v0.5.4 release asset list verified via the release page: single asset `toolchain-llvm-18.tar.gz` (~152 MB); archive extracts to `OpenOrbis/PS4Toolchain/` and contains `bin/linux/{create-gp4,create-fself,PkgTool.Core,readoelf}`, `link.x`, `lib/crt1.o`, populated `samples/hello_world` (including `sce_sys/about/right.sprx`, `sce_sys/icon0.png`, `sce_module/{libc.prx,libSceFios2.prx}`), and `extra/setup-toolchain.sh`. clang/lld are NOT bundled.
- 2026-12-21 — the v0.5.4 archive also contains `samples/piglet` (full EGL/GLES sample; `sce_module/{libc.prx,libSceFios2.prx}` like hello_world) and `samples/networking` (plain BSD socket API works via musl — TCP server example with no `sceNetInit` call). Header/struct facts used by the S1 probe verified in the archive: `OrbisPglConfig` (`include/orbis/Pigletv2VSH.h`, 0x88 bytes), `OrbisPglWindow` (`include/EGL/eglplatform.h`), `ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE = 0x80000010` (`include/orbis/_types/sysmodule.h`), `sceKernelGetFsSandboxRandomWord`/`sceKernelLoadStartModule`/`sceKernelStopUnloadModule` (`include/orbis/libkernel.h`), and stub symbols `scePrecompiledShaderEntries`, `scePigletSetConfigurationVSH`, `eglCreateWindowSurface` (in `lib/libScePrecompiledShaders.so` / `lib/libScePigletv2VSH.so`). No GLES3 headers ship, so `glGetStringi` exists in the stub but is not declared — the probe uses ES2-style `glGetString` only.
- 2026-12-21 — orbisdev/liborbis (`liborbisGl/source/orbisGl.c`, master d0b11bd): no Piglet patching, no module loading, no Shacc; only `scePigletSetConfigurationVSH` with `SCE_PGL_FLAGS_USE_COMPOSITE_EXT | SCE_PGL_FLAGS_USE_FLEXIBLE_MEMORY | 0x60`, processOrder 1, and debug-position fields set to the viewport size.
- 2026-12-21 — S1 probe builds clean against v0.5.4 on Linux (clang 19/lld 19 from Debian packages, same flags as the sample): eboot.bin 620 KB, signed pkg 6.6 MB (`IV0000-AXIM00S01_00-SPIKES1000000000`, piglet-sample PAID 0x3800000000000035 + AUTHINFO). Root `make all` now builds the probe too, so CI ships both pkgs in the artifact. Console behaviour remains unverified until the user runs it.
