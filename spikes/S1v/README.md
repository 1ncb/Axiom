# S1v — Vulkan probe (gating, supersedes the S1 Piglet probe)

**What it is.** The smallest program that proves the RADV graphics path on
this console (FW 13.52 + GoldHEN), per the pivot brief. Graphics plan and
pinned third-party stack: [docs/GRAPHICS.md](../../docs/GRAPHICS.md). Spike
record (question/method/result/decision): [docs/SPIKES.md](../../docs/SPIKES.md).

**The five steps** (go rule: ALL pass, else the exact `VkResult` is reported
and the probe stops — no fallbacks):

1. create a Vulkan **instance and device**;
2. log API version, driver, **all instance and device extensions**, features,
   limits, presentation formats and **memory heaps**;
3. clear the screen to **four known colors** (0x33/0x66/0x99/0xFF gray, ~1.5 s
   each) and **read the pixels back** (offscreen 256x256 render, copy to a
   host-visible buffer, byte-verify ±1);
4. draw **one triangle with a SPIR-V shader** (red/green/blue on dark blue,
   held ~8 s);
5. **exit cleanly** (return 0 — the console-proven Axiom pattern; see the
   note in `spike_s1v.c` about CE-34878-0 on other consoles).

On-screen verdict: a final full-screen **GREEN** frame (~2 s) means PASS,
**RED** means FAIL. The details live in the log. Log channels (all standard):
`/data/axiom/logs/S1v.log` (fsynced per line), UDP to the address in
`/data/axiom/log_target.txt` if present, `last_step.txt` breadcrumb, one
`=== AXIOM RESULT: S1v ===` block. This probe's log cap is 600 lines (the
extension/limit dumps are the point).

**Build identity** (pinned, docs/GRAPHICS.md §2): mesa-ps4 `1a59cc147b54`
(bundle `orbis-mesa-1a59cc147b54`) · orbis-porting-kit `213b0c38` ·
orbis-compat `6922a7b6` · OpenOrbis SDK v0.5.4. The probe prints these pins
in its first log lines so a stale package can be identified from the log.

## CI

`.github/workflows/build.yml` has a dedicated `s1v-vulkan` job (Phase 0's
`build` job is untouched). It produces artifact **`Axiom-S1v`** containing
`eboot.bin` and `IV0000-AXIS00002_00-VULKANS1V0000000.pkg`.

## Local build (Linux, optional — CI is the primary path)

One-time setup, following [docs/GRAPHICS.md](../../docs/GRAPHICS.md) pins:

```bash
# 1. the OpenOrbis SDK v0.5.4 (same asset as the Phase 0 build)
gh release download v0.5.4 -R OpenOrbis/OpenOrbis-PS4-Toolchain -p 'toolchain-llvm-18.tar.gz' -D /tmp/dl
mkdir -p ~/.local/opt/openorbis && tar -xzf /tmp/dl/toolchain-llvm-18.tar.gz -C /tmp/x
cp -a "$(dirname "$(find /tmp/x -name link.x -print -quit)")"/. ~/.local/opt/openorbis/
export OO_PS4_TOOLCHAIN=~/.local/opt/openorbis

# 2. host tools
sudo apt-get install -y clang lld llvm cmake ninja-build glslang-tools python3

# 3. the pinned checkouts next to each other
git clone https://github.com/orbis-ports/orbis-compat   && git -C orbis-compat   checkout 6922a7b6f4291a28edd239f1a4db50ed7aa00359
git clone https://github.com/orbis-ports/orbis-porting-kit && git -C orbis-porting-kit checkout 213b0c38ff25ea7ca402c8844a6494086d0f1cae
export ORBIS_COMPAT_DIR=$PWD/orbis-compat
export ORBIS_KIT_DIR=$PWD/orbis-porting-kit
# build the overlay archive (the kit's toolchain file wants build/liborbis-compat.a)
( cd "$ORBIS_COMPAT_DIR" && ./build.sh )

# 4. the pinned Mesa bundle (prebuilt; do NOT build Mesa yourself)
gh release download orbis-mesa-1a59cc147b54 -R orbis-ports/mesa-ps4 -p 'orbis-mesa-*.tar.gz' -D /tmp/dl
mkdir -p /tmp/mesa && tar -xzf /tmp/dl/orbis-mesa-*.tar.gz -C /tmp/mesa
export ORBIS_MESA_SRC="$(dirname "$(find /tmp/mesa -name manifest.txt -print -quit)")"
export ORBIS_MESA_BUILD="$ORBIS_MESA_SRC/build-orbis"

# 5. build the probe
cd /path/to/Axiom
cmake -S spikes/S1v -B build/s1v -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ORBIS_KIT_DIR/cmake/ps4-openorbis.cmake" \
  -DORBIS_KIT_DIR="$ORBIS_KIT_DIR" \
  -DORBIS_MESA_SRC="$ORBIS_MESA_SRC" \
  -DORBIS_MESA_BUILD="$ORBIS_MESA_BUILD"
cmake --build build/s1v
```

Outputs `build/s1v/eboot.bin` and `build/s1v/IV0000-AXIS00002_00-VULKANS1V0000000.pkg`.
The pkg step (`make-pkg.sh`) self-resolves the OpenSSL 1.1 that PkgTool.Core
needs, or set `PS4_PKGTOOL_OPENSSL_LIB=<dir with libssl.so.1.1>`.

## Install and run on the console

See **HANDOFF.md → "What the user must do next"** (it is kept current there;
short version: FTP the pkg to `/data/pkg` in binary mode, install from
GoldHEN's menu, launch "Axiom S1v Vulkan Probe", watch the four gray flashes
→ triangle → green/red verdict frame, then fetch
`/data/axiom/logs/S1v.log` (+ `last_step.txt` if it died) and paste back the
`=== AXIOM RESULT: S1v ===` block and what you saw on screen).
