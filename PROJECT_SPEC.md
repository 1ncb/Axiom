# PROJECT_SPEC.md: Axiom (Android x86_64 Roblox runtime for PS4, OpenOrbis)

You are the lead engineer on Axiom. Read this whole document before writing any code. Obey the Working Rules (section 11) and the Handoff Protocol (section 10) at all times.

## 0. Session start protocol (every session, no exceptions)
1. Pull the latest state of the GitHub repo `Axiom` (section 2A), then read `HANDOFF.md` (if it exists), this file, and `docs/SPIKES.md`.
2. State in one paragraph where the project stands and what you will do next.
3. Do not redo finished work. Do not skip a gating spike.

## 1. Objective
Axiom is an experimental homebrew runtime for a jailbroken PS4 (GoldHEN, Orbis OS) built with the OpenOrbis PS4 Toolchain. It loads a user-supplied Roblox Android x86_64 build (`libroblox.so` plus companion libraries) using a ported Android linker, Bionic compatibility shims, a fake JavaVM, and a Vulkan renderer built on Mesa RADV ported to the PS4 (the orbis-ports stack; see `docs/GRAPHICS.md` — the graphics authority). Piglet/GLES was the original graphics plan and is SUPERSEDED (spike S1; docs/SPIKES.md).

- It is NOT a port of the official PS4 Roblox package.
- It does NOT boot Linux.
- It applies the approach of the Linux projects Sober (closed source) and Cordial (open source, GPL-3.0) to Orbis OS.
- It is a research project. Feasibility on PS4 hardware is unproven and playable performance is not promised. The first realistic milestone is the Roblox app shell rendering on screen.

## 2. How to work (you cannot run the PS4)
You cannot execute anything on the console. Therefore:
1. Write code, build scripts and test programs.
2. For every spike in section 7, write the test program, update `HANDOFF.md`, then STOP and ask the user to run it and paste the output. Do not continue past a gating spike without results.
3. Never invent results, API signatures, file paths, flags, asset names or library behavior. If unsure, write "unverified", check the real headers in `$OO_PS4_TOOLCHAIN/include` and the toolchain's `samples/`, and log the question in `docs/SPIKES.md`.
4. Copy build flags, linker scripts, target triple and packaging steps from the OpenOrbis `samples/hello_world` Makefile. Do not guess them.
5. If you have web access, use it to verify anything in section 5. If you do not, keep it parameterized and say so in `HANDOFF.md`.

## 2A. GitHub: commit to the user's repo `Axiom`
You have the GitHub plugin connected to the user's account. All work is committed there.
1. **Target**: the repository named exactly `Axiom` on the connected user's own account. At the start of Phase 0, confirm the authenticated account and that `Axiom` exists (list or fetch the repo). If it does not exist, or the plugin is not authorized, STOP and tell the user. Do not create a differently named repo, do not use a fork or someone else's repo, and do not create the repo without asking.
2. **Branch**: commit to the default branch (`main`) unless it is protected, in which case use a branch named `phase-N-<topic>` and tell the user how to merge it. Never force-push, rewrite history, or delete branches or files you did not create.
3. **Commits**: small and logical, one concern each. Messages: `phase0: add gitignore`, `spike: S1 piglet probe`, `handoff: <stage>`. Commit `HANDOFF.md` after every stage (section 10).
4. **Before the first push**: write `.gitignore` first and check that nothing in the commit matches `*.apk`, `*.xapk`, `*.so`, `*.pkg`, `eboot.bin`, `build/`, cookies, tokens, `.env`, or any Roblox or Sony file. If a secret or binary was ever committed by mistake, stop and tell the user immediately rather than trying to hide it.
5. **CI**: after each push, check the GitHub Actions run for that commit if the plugin allows it. Record the result and run link in `HANDOFF.md`. If CI fails, fix it before starting the next stage. If you cannot read CI status, say so and ask the user to paste the log.
6. **If the plugin fails** (auth, rate limit, permissions): do not pretend a commit happened. Output the files in full, say what failed in `HANDOFF.md`, and ask the user to fix access or commit manually.
7. **Never** put credentials, session cookies or tokens in the repo, in commit messages, in issues, or in logs you commit.

## 3. Prior art (read before coding)
- **Cordial** (github.com/luohoa97/cordial, GPL-3.0): runs the official Roblox Android x86_64 build natively on Linux. Its `docs/` folder (findings, framework API inventory, path to a frame, sign-in) is the best map of what Roblox needs. Do NOT copy Cordial code unless Axiom is GPL-compatible. The user must choose Axiom's license before any Cordial code is reused. Reading it for design is fine. USER HERE, IT IS GPL COMPATIBLE. CORDIAL CODE IS PERMITTED.
- **minecraft-linux** (MIT): `mcpelauncher-linker` (Android linker ported to Linux), `libjnivm`, `fake-jni`. Primary candidates to PORT for the loader and JNI layers.
- **AOSP bionic** (Apache-2.0) for libc behavior and header layouts.
- **AGDK GameActivity** (Apache-2.0) defines the activity, surface and input contract Roblox uses.
- **OpenOrbis PS4 Toolchain**, **SDL-PS4** (OpenOrbis/SDL-PS4, port by znullptr; its GLES2 renderer is backed by Piglet — superseded path, kept as reference only), and **orbisdev/liborbis** (GLES 2.0 plus Piglet samples — superseded path).
- **orbis-ports stack (CHOSEN graphics path)**: `orbis-ports/mesa-ps4` (Mesa fork, branch `orbis`: RADV on `CHIP_LIVERPOOL`, no-DRM winsys, `wsi_orbis.c` video-out swapchain), `orbis-ports/orbis-compat` (platform overlay on top of the SAME OpenOrbis v0.5.4 SDK: corrected pthread types, stat/mmap interposers, working futex, clock fix, thread-stack floor), `orbis-ports/orbis-porting-kit` (CMake toolchain file, the **vkloader** Vulkan C ABI shim, make-pkg/deploy scripts, `examples/triangle`), and `orbis-ports/ps4-mesa-docs` (the written record of the RADV port: CTS results, research, measurements). MIT (one GPL-3.0-only linker script, fine for Axiom). Pins and full evaluation: `docs/GRAPHICS.md`.
- **iHaiDeeZ/ps4-kit** (runner-up, not used): integrated kit with PacBrew OpenOrbis + clang 21, Mesa 26.0.8 + RADV as 35 patches, vkd3d, packaging. Documented fallback if the orbis-ports overlay fails on 13.52 in a diagnosable way.
- **Moonlight-ps4** (JaimeJimenezG/Moonlight-ps4): a recent third-party homebrew that builds against OpenOrbis v0.5.4 with scripts for dependencies and `.pkg` packaging, validated on FW 9.00 with GoldHEN. Use it as a reference for packaging and CI patterns, not as authority.
- **Sober**: conceptual reference only (closed source).

Key difference: Sober and Cordial run on Linux, where Android's syscalls, errno values and struct layouts already match the host. Orbis is FreeBSD-based, so Axiom must also do the Linux-to-FreeBSD ABI translation. Cordial never needed this.

## 4. Established facts about Roblox (from Cordial's docs, mid-2026 builds; re-verify against the user's APK)
- Roblox for Android ships as split APKs. `base.apk` has no native code. `split_config.x86_64.apk` has `lib/x86_64/` with about 11 objects, including `libroblox.so` (about 116 MB, stripped, NDK r28c).
- The x86_64 build runs natively on an x86-64 host. No binary translation.
- 13 Android libraries appear in DT_NEEDED, with 644 unique undefined symbols (490 from libc/libm/libdl). Regenerate for the user's exact APK version (S4).
- Vulkan is loaded with `dlopen`, not linked. The official help page (verified 2026-12-22) requires **Android OS 8.0+ and OpenGL ES 3.0 at minimum** — GLES2 is NOT a mandatory path for current builds; the client has shipped a **Vulkan renderer since 2018** (Kapoulkine, "Optimizing Roblox with Vulkan", 2020). Which backend a given device gets is UNVERIFIED (see section 7). Graphics plan: provide a `libvulkan.so` shim that forwards to RADV (Phase 3). Audio is OpenSL ES, not AAudio.
- JNI registration is static (693 `Java_*` exports, 518 in `libroblox.so`). There is no `RegisterNatives` table to recover. FastFlags are delivered through the JNI interface `com.roblox.client.flags.FlagJniInterface`, not a config file.
- The game surface is AGDK `GameActivity`. Entry: `long initializeNativeCode(String internalDataPath, String obbPath, String externalDataPath, AssetManager assetMgr, byte[] savedState, Configuration config)`, returning a handle passed to every later call. Surface callbacks: `onSurfaceCreatedNative(handle, Surface)`, `onSurfaceChangedNative(handle, Surface, format, width, height)`, `onSurfaceRedrawNeededNative`, `onSurfaceDestroyedNative`. Input: `onKeyDownNative`, `onKeyUpNative`, `onTouchEventNative` (17 parameters), `setInputConnectionNative`.
- `JNI_OnLoad` cannot run in isolation. Pre-existing Roblox threads call back through the JNI invocation interface and need globals the Java startup sequence normally sets. Reproduce that sequence (Phase 4).
- Cordial's engine-driving order (names from its sign-in notes; confirm against the APK): `nativeSetFilesDirectory`, `nativeSetCacheDirectory`, `nativeSetExternalDirectory`, `nativeSetBaseDataDirectories`, `nativeSetAssetPath`, `nativeSetRobloxVersion`, `nativeSetRobloxChannel`, `nativeSetDeviceInfo`, `nativeAppBridgeSetInitParams`, `nativePreloadFlagOverrides`, `nativeRetryInit`, `nativeAppBridgeV2InitWithParams`, `nativeAppBridgeStartLuaAppDM`, `nativeAppBridgeV2StartAppWithParams`.
- Assets are read through `AAssetManager_*` (31 `libandroid.so` symbols). `Java_com_roblox_client_JNIAAssetManagerSetup_initNative` exists. Nothing renders until assets work.
- ABI lessons from Cordial: shared symbol names do not mean shared ABI. Real failures were wrong `sysconf` selectors (bionic `_SC_PAGESIZE` is 39; 145 of 147 constants differ from glibc), different `pthread_cond_t` and `sem_t` sizes, and `__sF` (legacy stdio) being an array of `FILE`. Failures appeared far from their cause.
- Login: username/password login is rendered by Roblox's Lua app shell by default (`FIntLuaAppLoginMethod` = 1). Captcha and community pages need a WebView. The engine's HTTP client uses a session cookie. Injection path: `NativeSettingsInterface.nativeSetMultipleCookies(domain, cookies)`, `nativeSetUserId`, fill in `StartAppParams` (`appUserId`, `username`, `isUnder13`, `membershipType`) and `NativeUserJavaInterface`, and register an `OnSetCookieHandler` via `JNICookieProtocol.updateOnSetCookieHandler`.
- The build assumes an x86-64-v2 baseline. Cordial vendors `libbadcpu`, a SIGILL handler emulating POPCNT, MOVBE, LZCNT, TZCNT, ANDN, BLSI, BLSMSK and BLSR for CPUs lacking them.

## 5. OpenOrbis toolchain facts (checked in this review) and open questions

### Confirmed
- Repo: `OpenOrbis/OpenOrbis-PS4-Toolchain`, GPL-3.0, release state "beta". Release tag **`v0.5.4`** exists (published by kiwidoggie). Older tags include v0.5.3, v0.5.2, v0.5.1.
- A third-party project (Moonlight-ps4) lists OpenOrbis v0.5.4 as its requirement and reports validation on FW 9.00 with GoldHEN.
- The README says to use the **release zip or an installer**, because the repo itself does not contain built binaries and libraries.
- `clang` and `lld` are NOT bundled. They must be installed separately (`apt install clang lld` on Debian/Ubuntu). `OO_PS4_TOOLCHAIN` must point at the toolchain root.
- Layout: `bin/{windows,linux,macos}`, `include/` (PS4-specific headers plus EGL/GLES and freetype headers), `lib/`, `samples/` (including `hello_world` and an SDL2 sample), `scripts/`, `extra/` (including `setup-project.sh`, which creates a project from `hello_world` on Linux and macOS).
- Samples link against a statically compiled **musl** fork. C++ samples link a statically compiled **libc++** from an OpenOrbis llvm-project fork. C++ exception support is credited in the README.
- Tools: `create-fself` (eboot.bin and PRX), `create-gp4`, `orbis-lib-gen` (stubs), `readoelf`, and maxton's LibOrbisPkg (param.sfo and the final .pkg). The README notes Windows needs the .NET runtime for LibOrbisPkg. **Linux requirements for the pkg step are unverified.**
- The roadmap lists "finalize GPU rendering support" for v0.7, so the GPU path was never finalized in the toolchain; Axiom's graphics no longer depend on the toolchain's GPU story (RADV is supplied by the orbis-ports stack).
- The repo has a `Dockerfile`, `DOCKER.md`, and a "Build and Push to Docker Hub" workflow that ran on the v0.5.4 release.

### NOT confirmed (do not assume; resolve with the discovery step in Phase 0)
- The exact **asset filenames** attached to v0.5.4. Do not hardcode names such as `PS4-Toolchain-Linux.tar.gz`; that name was NOT found. A community Dockerfile (date unknown) downloaded `https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/v<ver>/v<ver>.tar.gz`, so older releases used a `v<ver>.tar.gz` pattern. The README mentions a release zip. Names may differ per release.
- The Docker Hub image name. Do not use one in CI until it is confirmed. A third-party image, `xfangfang/pacbrew:231021`, bundles OpenOrbis tooling and an SDL2 with GLES2 support, per a project README; treat it as an optional fallback, not a dependency.
- Whether Linux needs `extra/setup-toolchain.sh`. An older README told Linux users to run it to mark binaries executable; the current README does not mention it. CI must `chmod +x` the Linux binaries defensively and run the script only if it exists.
- The exact clang target triple and flags (copy from `samples/hello_world/Makefile`).

## 6. Constraints
- Host: PS4, AMD Jaguar x86_64 (SysV AMD64 ABI, same as the guest), Orbis OS based on FreeBSD 9, jailbroken with GoldHEN. Plan for roughly 5 GB of usable app memory.
- Memory: SDK mapping granularity is 16 KB (`0x4000`). Align every host mapping and size to `0x4000`. Adjacent `PT_LOAD` segments can share a 16 KB page, making per-segment RX/RW impossible. Map the guest image RWX as one block unless proven safe otherwise.
- Never bundle Sony modules. The Piglet-era constraint is moot (Piglet is not loaded anymore) but the rule stands: no Sony binary of any kind enters the repo or the pkg beyond the toolchain's standard `sce_module` prx files.
- Graphics stack binaries: RADV is consumed as the pinned orbis-mesa bundle (headers + static archives + manifest) or rebuilt from mesa-ps4 source; never redistribute Roblox or Sony binaries in the same package.
- Never commit the APK, any `.so` from it, or any Roblox asset. The user extracts libraries on a PC and uploads them by FTP to `/data/axiom/lib/` and `/data/axiom/assets/`.
- Host code uses only OpenOrbis SDK and musl headers. No Linux-only headers (`<sys/epoll.h>`, `<linux/futex.h>`, `<sys/prctl.h>`). Guest-ABI structures with Linux or Bionic layouts live in generated headers.
- Account and legal: an unofficial client may violate Roblox's terms and could risk the user's account. Session cookies are credentials: memory only, never logged. State this in the README.

## 7. Unverified assumptions (hypotheses; each has a spike)
- The orbis-ports RADV stack runs on FW 13.52: UNPROVEN. No candidate documents a firmware version; the console evidence (CTS runs, OpenGothic 45-60 fps, `examples/triangle`) comes from a GoldHEN console of unstated FW. Only spike **S1v** on the user's console answers this; nothing may claim 13.52 support before it passes (S1v, docs/GRAPHICS.md section 4).
- Which checks make Roblox's Android client choose Vulkan over GLES (reported Android version, GPU/driver detection, extension checks, server-side flags): UNVERIFIED — `tools/inventory.sh` (S4) greps the user's APK for Vulkan-related strings and entry-point names; no assumption may be encoded before that data.
- Roblox's Vulkan feature requirements on a Liverpool-class GPU (GCN 1.1, GFX7): RADV advertises Vulkan 1.3-class on Liverpool per the orbis-ports CTS record, but Roblox's actual feature usage is unknown until the engine runs.
- Jaguar (SSE4.2, AVX1, BMI1, F16C, MOVBE, POPCNT, LZCNT; no AVX2, BMI2, FMA3) can run the Roblox binary without instruction emulation (S4, `tools/inventory.sh`).
- How guest thread-local storage and the stack-protector canary (x86_64 reads `%fs:0x28`) behave on Orbis threads (S3). Note (measured by orbis-ports, to respect in our threads): Orbis default thread stack is 64 KiB and RADV pipeline compiles want ~72 KB.
- Whether the MIT Android linker and JNI libraries build under OpenOrbis's musl and libc++ (S5).
- Bionic `pthread_cond_t` size (sources disagree: 32 or 48). `pthread_mutex_t` is believed to be 40. Always generate sizes from NDK headers.
- Any Roblox FastFlag name. Prefer the JNI flag interface.

## 8. Repository layout
```
axiom/
├── .github/workflows/build.yml
├── .gitignore
├── README.md
├── PROJECT_SPEC.md          (this file)
├── HANDOFF.md               (current status; see section 10)
├── THIRD_PARTY.md           (license of every borrowed component)
├── Makefile
├── pkg.gp4
├── sce_sys/                 (from the hello_world sample)
├── docs/
│   ├── GRAPHICS.md            (graphics authority: Vulkan pivot, candidate research, pins)
│   ├── SPIKES.md
│   └── handoff/             (archived handoffs, one per stage)
├── tools/
│   ├── inventory.sh         (S4)
│   └── gen_abi.py           (ABI tables from NDK headers)
├── include/
├── src/
│   ├── main.cpp
│   ├── loader/              (ported linker, TLS, relocations)
│   ├── shims/               (bionic, pthread, futex, stdio, abi_tables)
│   ├── gfx/                 (vulkan shim: libvulkan.so forward, android surface translation, anativewindow)
│   ├── android/             (jni vm, classes, asset manager, input)
│   ├── audio/               (OpenSL ES to sceAudioOut)
│   ├── net/
│   └── auth/
├── spikes/                  (standalone S1 to S6 test programs)
└── assets/
```

## 9. Phases
Each phase ends with an acceptance test (AC) and a `HANDOFF.md` update. Do not start a phase until the previous one has passed.

### Phase 0: Scaffolding and CI (do this first)
First confirm repo access (section 2A). Then create and commit to `Axiom`, with `.gitignore` committed before anything else:
- `.gitignore`: build output (`*.o`, `*.elf`, `eboot.bin`, `*.pkg`, `build/`), `*.apk`, `*.xapk`, `*.so`, extracted assets.
- `.github/workflows/build.yml`: see the reference below. Requirements: pinned but overridable toolchain tag; asset discovery at run time with a loud failure that prints the real asset list; defensive `chmod`; a check that `HANDOFF.md` exists; artifact upload.
- `Makefile`, `pkg.gp4`, `sce_sys/`: derive from `samples/hello_world` (compile, `create-fself`, `create-gp4`, package). `pkg.gp4` lists only the app's own files and the standard modules the sample uses.
- `README.md`: purpose, honest status, build steps, FTP layout (`/data/axiom/lib/`, `/data/axiom/assets/`), console requirements, legal and account notice.
- `PROJECT_SPEC.md` (this file), `HANDOFF.md`, `docs/SPIKES.md` (template: question, method, result, decision), `THIRD_PARTY.md`.
- `src/main.cpp`: a hello-world that logs over UDP/stdout and exits cleanly, so CI has something to build.

AC: CI is green and produces an installable package (or, if the pkg step needs a runtime that is missing on the runner, a green `eboot.bin` build plus a documented fix in `HANDOFF.md`).

#### Reference `build.yml` (starting point; adapt after the first run)
```yaml
name: build
on:
  push:
  pull_request:
  workflow_dispatch:
    inputs:
      toolchain_tag:
        description: "OpenOrbis release tag (blank = repo variable OO_TOOLCHAIN_TAG, then default)"
        required: false
        default: ""

env:
  OO_REPO: OpenOrbis/OpenOrbis-PS4-Toolchain
  OO_DEFAULT_TAG: v0.5.4

jobs:
  build:
    runs-on: ubuntu-22.04
    steps:
      - uses: actions/checkout@v4

      - name: Install host dependencies
        run: |
          sudo apt-get update
          sudo apt-get install -y clang lld make python3 unzip curl jq

      - name: Resolve toolchain tag
        run: |
          TAG="${{ github.event.inputs.toolchain_tag }}"
          if [ -z "$TAG" ]; then TAG="${{ vars.OO_TOOLCHAIN_TAG }}"; fi
          if [ -z "$TAG" ]; then TAG="$OO_DEFAULT_TAG"; fi
          echo "OO_TAG=$TAG" >> "$GITHUB_ENV"
          echo "Using OpenOrbis tag: $TAG"

      - name: Download OpenOrbis toolchain (asset discovered at run time)
        env:
          GH_TOKEN: ${{ github.token }}
        run: |
          set -euo pipefail
          gh api "repos/$OO_REPO/releases/tags/$OO_TAG" --jq '.assets[] | "\(.name)\t\(.size)"' | tee assets.txt
          names() { gh api "repos/$OO_REPO/releases/tags/$OO_TAG" --jq '.assets[].name'; }
          ASSET="$(names | grep -Ei 'linux.*\.(tar\.gz|tgz|zip)$' | head -n1 || true)"
          if [ -z "$ASSET" ]; then ASSET="$(names | grep -Ei '\.(tar\.gz|tgz)$' | grep -Eiv 'win|mac|osx' | head -n1 || true)"; fi
          if [ -z "$ASSET" ]; then ASSET="$(names | grep -Ei '\.zip$' | grep -Eiv 'win|mac|osx' | head -n1 || true)"; fi
          if [ -z "$ASSET" ]; then
            echo "::error::No suitable toolchain archive found for $OO_TAG. Assets were:"
            cat assets.txt
            exit 1
          fi
          echo "Selected asset: $ASSET"
          mkdir -p dl toolchain
          gh release download "$OO_TAG" -R "$OO_REPO" -p "$ASSET" -D dl
          case "$ASSET" in
            *.zip) unzip -q "dl/$ASSET" -d toolchain ;;
            *)     tar -xzf "dl/$ASSET" -C toolchain ;;
          esac
          BIN="$(find toolchain -type d -path '*bin/linux' -print -quit)"
          if [ -z "$BIN" ]; then
            echo "::error::bin/linux not found in the archive. Layout:"
            find toolchain -maxdepth 3 -type d
            exit 1
          fi
          ROOT="$(cd "$(dirname "$BIN")/.." && pwd)"
          chmod +x "$ROOT"/bin/linux/* || true
          if [ -f "$ROOT/extra/setup-toolchain.sh" ]; then bash "$ROOT/extra/setup-toolchain.sh" || true; fi
          echo "OO_PS4_TOOLCHAIN=$ROOT" >> "$GITHUB_ENV"
          ls "$ROOT" "$ROOT/samples" || true

      - name: Sanity-check toolchain
        run: |
          test -d "$OO_PS4_TOOLCHAIN/samples/hello_world"
          clang --version
          ld.lld --version

      - name: Require HANDOFF.md
        run: |
          test -f HANDOFF.md
          grep -q '^## Stage' HANDOFF.md

      - name: Build
        run: make -j"$(nproc)"

      # If the pkg step fails for a missing .NET runtime, add actions/setup-dotnet@v4 here
      # with the version the toolchain's pkg tool needs, and record the fix in HANDOFF.md.

      - uses: actions/upload-artifact@v4
        with:
          name: Axiom
          path: |
            build/*.pkg
            build/eboot.bin
          if-no-files-found: error
```
If you have web access, verify the `gh` and action versions and the asset list yourself and correct this file. If not, keep it as is, run it, and read the failure message, which prints the real asset names.

### Phase S: Feasibility spikes (write test programs; the user runs them and reports)
- **S0, console profile**: gather the PS4 firmware version, GoldHEN version, and how the user runs homebrew (installing a `.pkg`, or an ELF-loader payload). Record in `HANDOFF.md`. — ANSWERED 2026-12-21.
- **S1, Piglet probe — SUPERSEDED (was gating)**: results kept (module enumeration, the CE-32957-6 TITLE_ID lesson, attempt-4 first execution: modules load, `eglGetDisplay` → `EGL_NO_DISPLAY` on 13.52). Piglet is dropped; see `docs/GRAPHICS.md`.
- **S1v, Vulkan probe (gating, replaces S1)**: the smallest program that, on FW 13.52: (1) creates a Vulkan instance and device; (2) logs API version, driver, all instance and device extensions, features, limits, presentation formats and memory heaps; (3) clears the screen to four known colors (0x33/0x66/0x99/0xFF gray) and reads the pixels back (offscreen image → host buffer, byte-verified); (4) draws one triangle with a SPIR-V shader; (5) exits cleanly. Reuses `src/axiom_log.h`. TITLE_ID `AXIS00002` (`[A-Z]{4}[0-9]{5}` — CE-32957-6 lesson). Built in CI (`s1v-vulkan` job, artifact `Axiom-S1v`). GO rule: all five steps pass on the console; any failure reports the exact `VkResult` and stops — no fallbacks. Built on the pinned orbis-ports stack (`docs/GRAPHICS.md` §2).
- **S2, RWX**: map executable memory with `sceKernelMmap`, copy in a tiny function, call it.
- **S3, TLS and C++ (gating)**: build a small x86_64 `.so` with the Android NDK using a C++ exception, `thread_local`, a stack-protected function, `pthread_mutex`/`pthread_cond`, and static constructors. Load and run it on Orbis threads. Report the contents of `%fs:0x28` and whether it stays stable. This was gating for Phase 1 regardless of graphics results. — **PASSED on console 2026-12-23 (S3b: canary stable, TLS destructors 2/3/4); gate lifted.**
- **S4, PC-side inventory (no console)**: `tools/inventory.sh` over the extracted APK libraries: DT_NEEDED, undefined dynamic symbols, `gl*` symbols checked against the ES2 function list (flag every ES3-only function), Vulkan-related strings (dlopen targets, `VK_*` extension names, `vk*` function-name strings — Vulkan is dlopen'd so imports alone will not show it), entry-point names (Java_* exports and the known engine-driving natives), and an `objdump` scan for BMI2, AVX2 and FMA3 instructions. Save results in `docs/`.
- **S5, port feasibility**: determine whether `mcpelauncher-linker`, `libjnivm` and `fake-jni` compile under OpenOrbis (musl, libc++, exceptions, RTTI). Decide port versus rewrite and record it.
- **S6, toolchain Linux pkg step**: confirm what the pkg tool needs to run on Ubuntu CI (for example a .NET runtime) and document it. — ANSWERED (Makefile workarounds; note the orbis-porting-kit `make-pkg.sh` carries its own OpenSSL 1.1 resolution).

AC: `docs/SPIKES.md` has results for the current spike set and a written go/no-go decision. If S1v or S3 fail, stop and present options to the user.

### Phase 1: Loader
Port the Android linker (or write a minimal one if S5 says so):
- ELF64 headers, `PT_LOAD`, `PT_DYNAMIC`, `PT_TLS`, `PT_GNU_RELRO`, `PT_GNU_EH_FRAME`.
- Mapping through `sceKernelMmap`, 16 KB aligned.
- Symbol lookup via `DT_GNU_HASH` and `DT_HASH`.
- Relocations: `R_X86_64_RELATIVE`, `GLOB_DAT`, `JUMP_SLOT`, `64`, `IRELATIVE`, `DTPMOD64`, `DTPOFF64`, `TPOFF64`, plus packed relocations (`DT_ANDROID_RELA`, `DT_RELR`).
- `__tls_get_addr` and guest static TLS allocation.
- `dl_iterate_phdr` and `.eh_frame` registration so C++ exceptions unwind through guest code.
- `DT_NEEDED` resolution to built-in shim modules, then `.init_array` / `DT_INIT`.

AC: the S3 test library runs (exception throw/catch and TLS). Then `libroblox.so` loads and all static constructors finish with zero stubs called.

### Phase 2: Bionic compatibility shims
- Generate ABI tables with `tools/gen_abi.py` and `static_assert` against NDK headers: struct sizes and offsets, `sysconf` selectors, errno mapping (Linux to FreeBSD), `O_*`, `MAP_*`, clock IDs, socket constants, `stat`, `sockaddr`, `dirent`.
- `pthread_mutex`, `cond`, `rwlock`, `once`, `key`, `sem`: store a pointer to a native Orbis object inside the Bionic-sized struct, created lazily with an atomic compare-and-swap on first use. Static initializers are all-zero and `*_init` is never called for them.
- `futex`: emulate with a hashed table of wait queues over Orbis mutex/condvar. Do not map it to `sceKernelWaitEqueue`.
- `__errno`, `__system_property_get` (spoof `ro.product.cpu.abi=x86_64`, `ro.build.version.sdk=33`), `__android_log_*`, `mmap`/`mprotect`/`munmap` (16 KB), stdio including `__sF` as an array, `__stack_chk_*`, `__cxa_*`, ctype.
- Tracing: `AXIOM_TRACE=1` logs every libc call made by the guest. Always wrap `abort`, `__stack_chk_fail` and `__android_log_assert`. Install a `std::terminate` handler that prints the thread, `what()` and a backtrace. Send logs over UDP.
- Unresolved imports bind to a trap stub that logs the symbol name. Never bind to null.

AC: Roblox constructors run under trace with no unexpected aborts; the unresolved-symbol list is documented.

### Phase 3: Graphics and window (Vulkan through RADV)
- Bring-up through the pinned orbis-ports stack: RADV (`libvulkan_radeon.a` via the kit's **vkloader** C ABI shim) + a `VK_EXT_headless_surface` whose presents mesa-ps4's `wsi_orbis.c` flips onto `sceVideoOut` (1920x1080 or 1280x720). No EGL, no Piglet, no SDL.
- Implement `ANativeWindow_*` over that swapchain. Buffer semantics follow the WSI (FIFO present mode, `minImageCount` from the surface caps).
- Provide `libvulkan.so` as a shim the guest can `dlopen`: it must SUCCEED (the reverse of the old GLES-era plan, which wanted dlopen to fail), forward every `vk*` entry point to RADV (the vkloader pattern, extended to a loadable module), and translate `VK_KHR_android_surface`/`VK_ANDROID_native_buffer` creation to the PS4 presenter. Guest `VK_KHR_swapchain` operates on translated images.
- GLES leftovers: the engine's `egl*` imports must still bind (an EGL surface shim over the same swapchain is the fallback if the client picks GLES — treat as contingency, not the plan; see section 7 for what S4's inventory says about ES3-only functions).

AC: the S1v clear-and-readback and triangle steps pass through the engine-facing symbol table (vkloader thunks), and a `dlopen("libvulkan.so")` from guest code returns a working instance.

### Phase 4: Android framework layer (act as the Java caller; no ART or dex)
Build a fake JavaVM/JNIEnv with every table entry populated (unimplemented entries log and return safe defaults). Add requirements one at a time as the engine asks:
1. `ClassLoader` / `FindClass` / `GetMethodID` / `Call*Method` families, and fake `Activity`, `Surface`, `Configuration`, `InputDevice`, `KeyEvent`, `MotionEvent` classes.
2. `AAssetManager` over an extracted asset directory (zip support later).
3. `Configuration` with console display metrics, locale and orientation.
4. Call the engine's setters in the section 4 order, then `initializeNativeCode`, then `onSurfaceCreatedNative` and `onSurfaceChangedNative`.
5. Input: `scePad` to `onKeyDownNative` / `onKeyUpNative` first. Gamepad motion and touch later.

AC: the engine reaches its render loop and draws at least one frame.

### Phase 5: Audio, network, controller
OpenSL ES to `sceAudioOut`; BSD sockets with Linux-to-FreeBSD translation over `sceNet` (init, DNS, TLS certificates); full controller mapping.

### Phase 6: Authentication
The user obtains a session cookie by an external method. Axiom injects it as described in section 4, in memory only, never logged. WebView-dependent flows (captcha, communities) are known gaps and non-goals for now.

## 10. Handoff Protocol: write `HANDOFF.md` at EVERY stage
`HANDOFF.md` lives at the repo root and always describes the current state. Update it:
- at the end of every phase and every spike (S0 to S6),
- every time you stop to wait for the user,
- whenever CI turns green or red in a way that changes the plan,
- at the end of every work session, even if the stage is incomplete.

Before overwriting, copy the previous version to `docs/handoff/NN-<stage>.md` (NN is a running two-digit counter). Commit with the message `handoff: <stage>`. Never leave `HANDOFF.md` stale. A new session (or a different model) must be able to continue from it alone.

Required template (keep these exact headings; CI checks for `## Stage`):
```markdown
# HANDOFF

## Stage
<phase or spike id and name> | status: IN PROGRESS | WAITING ON USER | COMPLETE | BLOCKED

## Summary
<at most 10 lines: what was done, what changed since last handoff>

## Repo state
- GitHub account and repo (`Axiom`), branch, last commit hash, CI status (and run link if known)
- Toolchain tag used and the asset name CI selected

## Files created or changed
<list with one-line purpose each>

## Verified vs unverified
| Item | Status (VERIFIED / UNVERIFIED / ASSUMED) | Evidence or how to verify |

## What the user must do next
<exact commands, files to upload and where, the expected output, and exactly what to paste back>

## Results received so far
<spike outputs and logs the user has provided, dated>

## Decisions made
<decision, reason, alternatives rejected>

## Open questions and blockers

## Next stage plan
<first three concrete actions>

## Console profile
<firmware, GoldHEN version, how homebrew is launched, APK version; "unknown" if not yet known>
```

## 11. Working rules
1. Work one phase at a time. Make small commits with clear messages. CI must pass before moving on.
2. Output complete, compilable C++17. No silent `// TODO` in core code. Out-of-scope features get an explicit logging trap.
3. State uncertainty plainly. Do not present section 5 "not confirmed" or section 7 items as facts.
4. Keep `docs/SPIKES.md` current. Every question you could not verify goes there.
5. At the end of each stage, update `HANDOFF.md` (section 10) before doing anything else.
6. Respect licenses. Record each borrowed component's license in `THIRD_PARTY.md`. Never copy GPL code into a non-GPL tree. Ask the user to choose Axiom's license before borrowing GPL code.
7. Never hardcode a release asset name, Docker image name, flag name or filesystem path that is listed as unconfirmed.
8. Start now with Phase 0. Follow section 2A: confirm access to the user's `Axiom` repo, then commit each Phase 0 file there through the GitHub plugin. Only if the plugin is unavailable, output each file in full for the user to commit.

## 12. Non-goals
WebView, passkeys, multi-instance, plugins, ARM, redistributing any Roblox or Sony binaries.
