# Axiom

**Axiom** is an experimental, research-only homebrew runtime for jailbroken PS4 consoles (GoldHEN, Orbis OS), built with the [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) (v0.5.4). It aims to load a user-supplied Roblox Android x86_64 build (`libroblox.so` plus companion libraries) through a ported Android linker, Bionic compatibility shims and a fake JavaVM, and to render through **Vulkan via Mesa RADV ported to the PS4** (the orbis-ports stack, pinned in [docs/GRAPHICS.md](docs/GRAPHICS.md)) — applying the approach of the Linux projects Sober and Cordial to Orbis OS.

The original graphics plan — Sony's Piglet OpenGL ES module — is **dropped**: Roblox's official Android minimum spec is OpenGL ES 3.0 (not GLES2), Piglet is ES 2.0-class and failed at display acquisition on this console (spike S1, `docs/SPIKES.md`), and the client ships a Vulkan renderer. The pivot rationale, candidate evaluation and exact third-party pins: **[docs/GRAPHICS.md](docs/GRAPHICS.md)**.

## Status

Phase 2 (Bionic shims) is **VERIFIED / COMPLETE** — batches 1 & 2 landed in `src/shims/` (all 505 non-weak P1 imports resolve, console-verified in P1 run 4; see [docs/PHASE2-SHIMS.md](docs/PHASE2-SHIMS.md)); **S3 TLS/C++ gate PASSED on console (2026-12-23)**; the P1 harness loads the real `libroblox.so` (APK **2.750.2046**) and applies all its relocations on console with 0 strong unresolved symbols; **S1v Vulkan PASSED**; **S4 inventory COMPLETE**; **Phase 4 (fake JavaVM/JNIEnv) IN PROGRESS** — P4 run 2 reached `JNI_OnLoad`, and its silent stop exposed a packed-relocation decoder bug that left all 2378 `.init_array` constructors unrun. That is fixed: run 3 shows 2378/2378 constructor slots filled with no relocation mismatch, constructor 1 completed, and constructor 2 (`libroblox.so+0x1b97b40`) hung with the heartbeat alive for 133 s and no signal or exit line. Run 4's console package crashed before `main` and left the logs untouched: its `alignas(16384)` alternate-stack buffer raised `.bss` alignment, and OpenOrbis `create-fself` omits the gap before `.bss` from the read-write `PT_LOAD` size, so the tail of `.bss` was not mapped. That is fixed (16-byte `.bss`, `ss_sp` aligned by hand) and run 5 confirmed the signal-guard/sampler ABI fixes. Run 6 (artifact `54abc94`, CI run `51568207877`) reached constructor 2 again; its watchdog frames pinned the allocator init failure callback, and static tracing showed the guest's anonymous `mmap(..., MAP_PRIVATE|MAP_ANONYMOUS, 0, 0)` was forwarded to Orbis with `fd=0` while FreeBSD-derived Orbis requires `fd=-1, off=0`. Fixed in `d321c7c` (normalize anonymous arguments, add targeted mmap failure logs, host regression test); CI run `51579864598` is green. Run 7 confirmed the normalization, ran all 2378/2378 constructors, returned from `JNI_OnLoad` (`0x10006`), and reached `MainGameActivity.nativeSetAssetPath`; it then crashed in `boost::filesystem::current_path` with `Invalid argument` because the guest `getcwd` was mapped directly to Orbis's always-failing libc stub and guest `errno` was never updated. Run 8 passed `nativeSetAssetPath` and crashed at `boost::filesystem::status: Function not implemented: "/"` because OpenOrbis `libc.a`'s `lstat` tails to an `ENOSYS` `fstatat` stub. The fix routes `stat`/`lstat`/`fstat` through `sceKernelStat`/`_fstat` with raw kernel-stat translation, implements `statvfs`/`utime`/`utimes`/path helpers without the stubbed host calls, and makes deferred/unimplemented shims log each name once; the full stub/ABI audit is in [docs/STUB-AUDIT.md](docs/STUB-AUDIT.md). Run 9 passed `boost::filesystem::status("/")` and crashed in `boost::filesystem::canonical: No such file or directory: "/data/axiom/android"` because `nativeSetAssetPath` was given `/data/axiom/assets` while `libroblox.so` derives the sibling `android` folder from its parent. The argument is now `/data/axiom/assets/content`, with startup logging of missing required asset folders (never creating them) and a host test; see [docs/PHASE4-JNI.md](docs/PHASE4-JNI.md). Run 10 verified that asset fix and reached `GameActivity.initializeNativeCode`, which returned 0 because `ALooper_forThread()` was NULL on the unprepared thread; the probe then continued and crashed at `0x42996c`, which exact-CI-ELF symbolization resolved to Axiom's `attr_for(NULL)` called from `pthread_create` with a valid NULL attr. The run-10 log's blank fields were a zero-suppression bug in the signal formatter. ALooper, NULL-attr and signal-formatter fixes landed with host tests; the P4 harness now labels its own ELF range and stops after step 6 if `initializeNativeCode` returns 0. Run 11 verified that asset fix and reached `GameActivity.initializeNativeCode` / `[android_main] Create a new NativeEngine:`; it then hit three `__stack_chk_fail - guest stack canary mismatch` lines around `AttachCurrentThread`, `syscall(202) -> ENOSYS`, and a truncated `SIGNAL:` tail. Process-wide guest canary + JNI-attach TLS initialization, thread-start and `__stack_chk_fail` caller module+offset logging with an O_APPEND log, futex syscall 202 with timeouts/bitsets/wake counts, and Orbis clock-id mapping landed with host tests (`b52cec9`, `a8580e1`, `b149f53`, `a63b57b`, `4a2b871`). Run 12 verified those fixes (matching guard, attach path, no `__stack_chk_fail`/futex `ENOSYS`) and reached `Create a new NativeEngine:`, then stopped silently after `GetFieldID ...State.selectionEndI -> slot 2`; it exposed locale `getLocales`/`LocaleList.size` stubs, zeroed `State` fields, and `InputConnection` fallbacks. Task 1 (`e6d21fd`) added per-thread runtime altstacks, real stack-size logs, tid-prefixed JNI/shim lines, exit/abort/signal traces, and FreeBSD signal/`SA_*`/`stack_t` ABI fixes; Task 2 (`019e7bb`) implemented non-null locale defaults (`en-US`), GameTextInput `State` defaults/constructor, and safe `InputConnection` no-ops, with host tests. CI run `52085169033` is green. Run 13 verified those fixes and reached `NativeEngine` initialization, then exhausted a 1 MiB worker stack at `axiom_getspecific(0)` (`spike_p4.elf+0x2c205`); the run also exposed a 64 KiB guest thread created via NULL attr inheriting Orbis's default. Task 1 (`5c09787`) added a bounded per-thread stack-window rbp backtrace, and Task 2 (`088e0e9`, `c6e09ff`, `129688f`) applied the 1 MiB guest default to NULL/uninitialized attrs and propagated guard sizes. Run 14 verified those fixes and the bounded frame walk showed stack exhaustion in Roblox's per-thread JNIEnv wrapper (`libroblox.so+0x20501c2`/`+0x2050268`) because Axiom returned one global `JNIEnv` to every thread; test `f00970d` and fix `e0ea199` now return a per-thread `JNIEnv` with an independent `functions` table. Run 15 verified that per-thread fix (distinct `env=` pointers per thread), passed lifecycle/surface setup and the previously unimplemented locale/theme calls, then stopped at `nativeInitClientSettings` with `HttpError: DnsResolve` because DNS was still deferred. Task 1 (`2a6c853`) now resolves IPv4 through libSceNet with a cache and Bionic `getaddrinfo`/`gethostbyname`; Task 2 (`eb012bb`) translates guest socket/cmsg/option/poll/ioctl ABI to PS4/FreeBSD values; CA bundle install (`a3d1a48`) mirrors the APK's Java copy of `assets/ssl/cacert.pem` into `/data/axiom/files/exe/ssl/cacert.pem` so `CURLOPT_CAINFO` has a real path. Locale/theme and real `ANativeWindow` behavior remain deliberately deferred (no run-15 evidence they block startup; requirements recorded in `HANDOFF.md`). CI run `52254602665` is green on `a3d1a48`; the next step is P4 run 16 (artifact `Axiom` id `18033915653`, console pkg `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` sha256 `eba62c9c8ff20791d5c33c529cf569bd67948fd24ab22df17e2eabccb8f406bd`). Ensure `/data/axiom/assets/ssl/cacert.pem` exists before installing the package. Details in [HANDOFF.md](HANDOFF.md).

A clear-to-readback and a SPIR-V triangle already render through RADV on the target console (spike S1v, 2026-12-23), and the TLS/C++ loader gate is passed (S3/S3b). `src/loader.cpp` is now the reusable guest ELF loader; the P1 harness (`spikes/P1`, `AXIS00004`) loads the user's Roblox libraries from `/data/axiom/lib/`, and the P4 harness (`spikes/P4`, `AXIS00005`) drives the fake JNI bring-up. Playable performance is not promised; the next step is P4 run 16 with the DNS, socket-ABI and CA-path fixes above. Current state: [HANDOFF.md](HANDOFF.md) (always start there in a new session). Open questions and spike results: [docs/SPIKES.md](docs/SPIKES.md). Full plan, phases and working rules: [PROJECT_SPEC.md](PROJECT_SPEC.md).

## What this is / is not

- It is NOT a port of the official PS4 Roblox package.
- It does NOT boot Linux.
- It does NOT distribute any Roblox or Sony binaries: you extract libraries from your own APK on a PC and upload them to your own console by FTP.

## Legal and account notice

- An unofficial client may violate Roblox's Terms of Service and could risk your Roblox account. This is a research project; use it at your own risk. Old APK clients are likely to be refused by Roblox's servers eventually — expect to track updates.
- Session cookies are credentials. Axiom handles them in memory only and never logs, stores or commits them.
- Not affiliated with, endorsed by or connected to Roblox Corporation or Sony Interactive Entertainment.

## Console requirements

Target console profile (spike S0, user report 2026-12-21; items marked UNVERIFIED are confirmed on the console):

- Jailbroken PS4 Slim (codename Belize) on firmware 13.52.
- GoldHEN; the user-reported version string is "b19" (UNVERIFIED — read the exact string from Settings > GoldHEN and report it back).
- Jailbreak via the browser exploit, semi-untethered: it must be re-run after every full reboot. Nothing in Axiom depends on rest mode or on anything surviving a reboot.
- Homebrew is installed as a `.pkg` (packaged with OpenOrbis LibOrbisPkg): FTP the pkg to `/data/pkg` (GoldHEN's FTP server is believed to be on port 2121 — UNVERIFIED, check your FTP app), then install it from GoldHEN's menu. No payloads or BinLoader are used.
- The console may be kept fully offline from Sony's servers; tests assume FTP over the local LAN only, no internet access.
- Roughly 5 GB of usable app memory. CPU is AMD Jaguar (SSE4.2/AVX1/BMI1; no AVX2/BMI2/FMA3 — `tools/inventory.sh` checks the APK for those).
- Test programs write only under `/data/axiom/` — no kernel patching, no system files, no rest-mode tests.

## Graphics path (pivot, 2026-12-22)

RADV on the PS4's GPU (GCN 1.1, Liverpool), via the pinned orbis-ports stack: `orbis-ports/mesa-ps4` (driver, prebuilt bundle release) + `orbis-ports/orbis-compat` (platform overlay on the same OpenOrbis SDK) + `orbis-ports/orbis-porting-kit` (CMake toolchain file + the **vkloader** Vulkan C ABI shim + pkg packaging). Presentation is a `VK_EXT_headless_surface` whose presents flip onto `sceVideoOut`. Licenses: MIT (plus one GPL-3.0-only linker script — Axiom is GPL-3.0). Full audit — licenses, firmware evidence, kernel/payload/network/prebuilt review — in [docs/GRAPHICS.md](docs/GRAPHICS.md); every component is also inventoried in [THIRD_PARTY.md](THIRD_PARTY.md). The guest-facing `libvulkan.so` shim (so the engine's `dlopen("libVulkan.so")` succeeds, with `VK_KHR_android_surface` translated to the PS4 presenter) is Phase 3 work; spike S1v proves the bottom half first.

## Building (Linux)

### Main app + S1/P1 probes (Phase 0 path)

clang and lld are NOT bundled with the OpenOrbis release archive; install them plus make:

```bash
sudo apt-get install clang lld make python3
```

Download the v0.5.4 release asset (`toolchain-llvm-18.tar.gz`, ~152 MB) from the [OpenOrbis releases page](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/tag/v0.5.4) and extract it:

```bash
tar -xzf toolchain-llvm-18.tar.gz
export OO_PS4_TOOLCHAIN=$PWD/OpenOrbis/PS4Toolchain
```

Build and package:

```bash
make -j$(nproc)
```

Outputs: `build/eboot.bin`, `build/IV0000-AXIM00001_00-AXIOMPS400000000.pkg`, plus the
S1 and P1 probe pkgs copied into `build/` (artifact `Axiom` in CI).

Host dependency notes (verified with v0.5.4 on Debian 13; see HANDOFF.md):

- `PkgTool.Core` (LibOrbisPkg) needs `DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1` when the host lacks ICU — the Makefile sets this for every PkgTool call.
- The same tool's bundled crypto shim probes only OpenSSL 1.1/1.0, so hosts with OpenSSL 3 only (Debian 12+, Ubuntu 22.04+) need `libssl.so.1.1` on `LD_LIBRARY_PATH` for the pkg step. CI installs libssl1.1 from a pinned Ubuntu focal pool URL.

### S1v Vulkan probe (separate CMake target, separate CI job)

Built with the orbis-ports toolchain against the pinned orbis-mesa bundle — see [spikes/S1v/README.md](spikes/S1v/README.md) for the full local recipe and [docs/GRAPHICS.md](docs/GRAPHICS.md) for the pins. Short version: the extra host requirements are `cmake ninja-build glslang-tools` (SPIR-V is compiled at build time and embedded), the pinned `orbis-compat` + `orbis-porting-kit` checkouts, and the `orbis-mesa-1a59cc147b54` bundle; then:

```bash
cmake -S spikes/S1v -B build/s1v -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=<kit>/cmake/ps4-openorbis.cmake \
  -DORBIS_KIT_DIR=<kit> -DORBIS_MESA_SRC=$ORBIS_MESA_SRC -DORBIS_MESA_BUILD=$ORBIS_MESA_BUILD
cmake --build build/s1v
```

Outputs `build/s1v/eboot.bin` + `build/s1v/IV0000-AXIS00002_00-VULKANS1V0000000.pkg`. **CI is the primary path**: the `s1v-vulkan` job builds it on every push (artifact `Axiom-S1v`); the Phase 0 `build` job stays untouched.

### S3 TLS/C++ probe (NDK guest + Orbis host, separate CI job)

The host half uses the same OpenOrbis v0.5.4 toolchain; the guest half needs the Android NDK (`r28c` in CI). Full recipe: [spikes/S3/README.md](spikes/S3/README.md). Short version:

```bash
cmake -S spikes/S3 -B build/s3-guest -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=x86_64 -DANDROID_PLATFORM=android-23 -DANDROID_STL=c++_static
cmake --build build/s3-guest
make -C spikes/S3 GUEST_SO="$PWD/build/s3-guest/libaxiom_s3_guest.so"
```

Outputs `spikes/S3/build/IV0000-AXIS00003_00-TLSANDCPP0000000.pkg` (the guest `.so` is embedded, so the pkg is self-contained). CI job `s3-tls`, artifact `Axiom-S3`. S3 run 1 failed (canary zero, TLS destructors); S3b passed on console 2026-12-23.

### P1 Roblox loader harness (Phase 1, built by the root `make`)

`spikes/P1` loads the user's `libroblox.so` and any `DT_NEEDED` companions from `/data/axiom/lib/` on the console, logs every module, NEEDED entry, relocation summary, unresolved symbol and constructor, runs initializers and exits cleanly. It reads the APK libraries at runtime; nothing from the APK is committed.

```bash
make -C spikes/P1        # or just: make
```

Outputs `spikes/P1/build/IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg` (TITLE_ID `AXIS00004`). CI builds it in the `build` job, artifact `Axiom`. Full staging/run notes: [spikes/P1/README.md](spikes/P1/README.md).

### Host shim tests (no toolchain or console needed)

The Bionic compatibility shims, the fake JNI layer and the guest loader build and run on the development host:

```bash
make -C tests run
```

Expected: five host binaries PASS — `coverage: 505/505 P1 imports have a shim` / `RESULT: PASS` (`shims_host_test`), `fake_jni_host_test: PASS (unimplemented=0)`, `loader_host_test: PASS`, `asset_layout_host_test: PASS` (including CA bundle install/replacement/missing-source tests), and `signal_guard_host_test` (`RESULT: PASS`). DNS/socket-ABI tests inject deterministic backends/mock kernel state and need no console or network. The loader test covers `.init_array` accounting and APS2 (Android packed relocation) group decoding. The four weak `ls_rbx_dyninit` names are intentionally not shimmed (they bind to 0). Architecture notes: [docs/PHASE2-SHIMS.md](docs/PHASE2-SHIMS.md); stub/ABI audit: [docs/STUB-AUDIT.md](docs/STUB-AUDIT.md); prior art and licenses: [docs/PRIOR-ART.md](docs/PRIOR-ART.md), [THIRD_PARTY.md](THIRD_PARTY.md).

## Runtime data layout (FTP to console)

- `/data/axiom/logs/` — run logs written by every Axiom binary (`<name>.log`, plus `last_step.txt` crash marker). Fetch these over FTP to see where a test stopped or died; exact paths per program in HANDOFF.md and the spike READMEs.
- `/data/axiom/log_target.txt` — optional: put your PC's IP here (`a.b.c.d` or `a.b.c.d:port`, default port 9023) and every Axiom binary also streams its log lines to your listener over UDP while it runs.
- `/data/axiom/lib/` — libraries extracted from the Roblox x86_64 split APK (`libroblox.so` + companions). Never commit them.
- `/data/axiom/assets/` — extracted Roblox assets. Never commit them. They must be readable by the console app (uid 1): directories `0755` and files `0644`. Termux's app-private source tree is usually `0700`, so stage it first with `tools/stage_assets.sh <extracted-assets-dir> <staging-dir>` and upload the staged tree (or ensure `/data/axiom/assets/ssl` is `0755` and `cacert.pem` is `0644` on the console).

## CI

`.github/workflows/build.yml` runs three jobs on every push:

- **`build`** (main app + S1/P1 probes): discovers the toolchain release asset at run time (loud failure printing the real asset list if none matches), sanity-checks the archive layout, installs host deps, runs `make`, and uploads `build/eboot.bin` + `build/*.pkg` (main app, S1, P1) as artifact `Axiom`.
- **`s1v-vulkan`**: installs the pinned orbis-ports stack (SDK v0.5.4 + orbis-compat overlay built from source + the pinned prebuilt Mesa bundle with its import-list assertion), builds the S1v probe, and uploads it as artifact `Axiom-S1v`.
- **`s3-tls`**: downloads the Android NDK, builds the guest Android x86_64 `.so`, prints its undefined-symbol list, builds the Orbis host probe with v0.5.4, and uploads artifact `Axiom-S3` (pkg + eboot + guest `.so` + `guest-undef.txt`).

## Repository layout

```
axiom/
├── .github/workflows/build.yml
├── .gitignore
├── README.md              (this file)
├── PROJECT_SPEC.md        (full project spec)
├── HANDOFF.md             (current status)
├── THIRD_PARTY.md         (licenses of borrowed components)
├── Makefile               (derived from OpenOrbis samples/hello_world)
├── pkg.gp4                (generated at build time by create-gp4; gitignored)
├── sce_sys/               (README only; binaries copied from toolchain at build time)
├── docs/
│   ├── GRAPHICS.md        (graphics authority: Vulkan pivot research + pins)
│   ├── PHASE2-SHIMS.md    (Bionic shim architecture, ABI translation, batch plan)
│   ├── SPIKES.md          (S0-S7 records)
│   ├── S4-inventory-*.txt (APK inventory report)
│   ├── S4-avx2-dispatch-20261223.md
│   ├── PHASE4-JNI.md       (fake JNI bring-up, .init_array findings, P4 runs)
│   ├── STUB-AUDIT.md       (OpenOrbis host stub/ABI audit and open risks)
│   ├── phase4-jni-inventory.md
│   ├── logs/              (raw console logs banked per run)
│   └── handoff/           (archived handoffs, one per stage)
├── src/
│   ├── main.cpp           (phase 0 bring-up binary)
│   ├── loader.h           (guest ELF loader API - Phase 1)
│   ├── loader.cpp         (mapping, hashes, relocations incl. RELR/APS2, TLS, RELRO)
│   ├── axiom_log.h        (shared console logging header: file + UDP + last_step + screen hook)
│   └── shims/             (Bionic compatibility: registry, libc, pthread, sockets, android, media, GLES/EGL)
├── tests/                 (host shim test: make -C tests run)
├── tools/
│   ├── inventory.sh       (S4: PC-side APK inventory — DT_NEEDED, symbols, Vulkan strings, entry points, BMI2/AVX2/FMA3)
│   ├── dex_methods.py     (stdlib DEX parser used for the Phase 4 JNI inventory)
│   └── bin2c.py           (embed the guest .so in the S3 eboot)
└── spikes/
    ├── S1/                (Piglet probe — SUPERSEDED, results kept)
    ├── S1v/               (Vulkan probe — PASSED on console; CMake + orbis-ports stack)
    ├── S3/                (TLS/C++ probe — PASSED on console (S3b); AXIS00003)
    ├── P1/                (Phase 1 Roblox loader harness; AXIS00004)
    └── P4/                (Phase 4 fake-JNI bring-up harness; AXIS00005)
```

## Docs

- [PROJECT_SPEC.md](PROJECT_SPEC.md) — objectives, constraints, phases, working rules, handoff protocol.
- [docs/GRAPHICS.md](docs/GRAPHICS.md) — the Vulkan pivot: verified Roblox claims, candidate evaluation, exact pins, risk table.
- [docs/PHASE2-SHIMS.md](docs/PHASE2-SHIMS.md) — Bionic shim architecture: guest/host ABI differences, translation strategy, batch plan and honest limits.
- [HANDOFF.md](HANDOFF.md) — current stage, repo state, verified/unverified table, next steps.
- [docs/SPIKES.md](docs/SPIKES.md) — spike S0–S7 question/method/result/decision records (S1 SUPERSEDED, S1v passed, S3/S3b passed).
- [docs/phase4-jni-inventory.md](docs/phase4-jni-inventory.md) — exact JNI signatures from the user's APK (NativeGLInterface, AGDK GameActivity, callbacks) for Phase 4.
- [docs/handoff/](docs/handoff/) — archived handoffs.
- [THIRD_PARTY.md](THIRD_PARTY.md) — license inventory; Axiom's own license is GPL-3.0.
