# Axiom

**Axiom** is an experimental, research-only homebrew runtime for jailbroken PS4 consoles (GoldHEN, Orbis OS), built with the [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) (v0.5.4). It aims to load a user-supplied Roblox Android x86_64 build (`libroblox.so` plus companion libraries) through a ported Android linker, Bionic compatibility shims and a fake JavaVM, and to render through **Vulkan via Mesa RADV ported to the PS4** (the orbis-ports stack, pinned in [docs/GRAPHICS.md](docs/GRAPHICS.md)) — applying the approach of the Linux projects Sober and Cordial to Orbis OS.

The original graphics plan — Sony's Piglet OpenGL ES module — is **dropped**: Roblox's official Android minimum spec is OpenGL ES 3.0 (not GLES2), Piglet is ES 2.0-class and failed at display acquisition on this console (spike S1, `docs/SPIKES.md`), and the client ships a Vulkan renderer. The pivot rationale, candidate evaluation and exact third-party pins: **[docs/GRAPHICS.md](docs/GRAPHICS.md)**.

## Status: Phase S (feasibility spikes) — **S1v Vulkan probe PASSED on console (2026-12-23): RADV proven on FW 13.52**; **S4 APK inventory COMPLETE**; remaining gate: **S3 (TLS/C++)** - pkg `AXIS00003` authored, waiting for a console run

A clear-to-readback and a SPIR-V triangle already render through RADV on the target console (spike S1v, 2026-12-23 — the graphics path is proven; nothing else is yet). Playable performance is not promised; the next realistic milestone is the Roblox app shell rendering on screen, which needs the Android loader (Phase 1, gated by spike S3). Current state: [HANDOFF.md](HANDOFF.md) (always start there in a new session). Open questions and spike results: [docs/SPIKES.md](docs/SPIKES.md). Full plan, phases and working rules: [PROJECT_SPEC.md](PROJECT_SPEC.md).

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

### Main app + S1 Piglet probe (Phase 0 path, unchanged)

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

Outputs: `build/eboot.bin` and `build/IV0000-AXIM00001_00-AXIOMPS400000000.pkg`.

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
  -DANDROID_ABI=x86_64 -DANDROID_PLATFORM=android-21 -DANDROID_STL=c++_static
cmake --build build/s3-guest
make -C spikes/S3 GUEST_SO="$PWD/build/s3-guest/libaxiom_s3_guest.so"
```

Outputs `spikes/S3/build/IV0000-AXIS00003_00-TLSANDCPP0000000.pkg` (the guest `.so` is embedded, so the pkg is self-contained). CI job `s3-tls`, artifact `Axiom-S3`.

## Runtime data layout (FTP to console)

- `/data/axiom/logs/` — run logs written by every Axiom binary (`<name>.log`, plus `last_step.txt` crash marker). Fetch these over FTP to see where a test stopped or died; exact paths per program in HANDOFF.md and the spike READMEs.
- `/data/axiom/log_target.txt` — optional: put your PC's IP here (`a.b.c.d` or `a.b.c.d:port`, default port 9023) and every Axiom binary also streams its log lines to your listener over UDP while it runs.
- `/data/axiom/lib/` — libraries extracted from the Roblox x86_64 split APK (`libroblox.so` + companions). Never commit them.
- `/data/axiom/assets/` — extracted Roblox assets. Never commit them.

## CI

`.github/workflows/build.yml` runs three jobs on every push:

- **`build`** (Phase 0, unchanged): discovers the toolchain release asset at run time (loud failure printing the real asset list if none matches), sanity-checks the archive layout, installs host deps, runs `make`, and uploads `build/eboot.bin` + `build/*.pkg` as artifact `Axiom`.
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
│   ├── SPIKES.md
│   └── handoff/           (archived handoffs, one per stage)
├── src/main.cpp           (phase 0 bring-up binary)
├── src/axiom_log.h        (shared console logging header: file + UDP + last_step + screen hook)
├── tools/
│   ├── inventory.sh       (S4: PC-side APK inventory — DT_NEEDED, symbols, Vulkan strings, entry points, BMI2/AVX2/FMA3)
│   ├── dex_methods.py     (stdlib DEX parser used for the Phase 4 JNI inventory)
│   └── bin2c.py           (embed the guest .so in the S3 eboot)
└── spikes/
    ├── S1/                (Piglet probe — SUPERSEDED, results kept)
    ├── S1v/               (Vulkan probe — PASSED on console; CMake + orbis-ports stack)
    └── S3/                (TLS/C++ probe — NDK guest .so + Orbis host loader; AXIS00003)
```

## Docs

- [PROJECT_SPEC.md](PROJECT_SPEC.md) — objectives, constraints, phases, working rules, handoff protocol.
- [docs/GRAPHICS.md](docs/GRAPHICS.md) — the Vulkan pivot: verified Roblox claims, candidate evaluation, exact pins, risk table.
- [HANDOFF.md](HANDOFF.md) — current stage, repo state, verified/unverified table, next steps.
- [docs/SPIKES.md](docs/SPIKES.md) — spike S0–S7 question/method/result/decision records (S1 SUPERSEDED, S1v passed, S3 pending).
- [docs/phase4-jni-inventory.md](docs/phase4-jni-inventory.md) — exact JNI signatures from the user's APK (NativeGLInterface, AGDK GameActivity, callbacks) for Phase 4.
- [docs/handoff/](docs/handoff/) — archived handoffs.
- [THIRD_PARTY.md](THIRD_PARTY.md) — license inventory; Axiom's own license is GPL-3.0.
