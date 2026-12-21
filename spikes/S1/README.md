# Spike S1 — Piglet probe (gating)

Standalone test program for `docs/SPIKES.md` S1 (PROJECT_SPEC.md section 7).
It answers, from a real console:

1. Which module paths exist (`/system/common/lib/`, the app sandbox
   `<sandboxword>/common/lib/`, `/app0/sce_module/`) and whether Piglet
   (`libScePigletv2VSH.sprx`), Precompiled Shaders (`libScePrecompiledShaders.sprx`)
   and Shacc (`libSceShaccVSH.sprx`) can be loaded from them.
2. What Piglet reports: `GL_VERSION`, `GL_VENDOR`, `GL_RENDERER`,
   `GL_SHADING_LANGUAGE_VERSION`, `GL_EXTENSIONS`, `GL_MAX_TEXTURE_SIZE`.
3. Whether Piglet compiles **runtime GLSL** — one GLSL ES 1.00 pair and one
   `#version 300 es` pair through `glShaderSource`/`glCompileShader`
   (the toolchain sample never does this; it only uses precompiled blobs).
4. Whether an ES3-class context can be created
   (`EGL_CONTEXT_CLIENT_VERSION = 3`).
5. Whether the precompiled `glShaderBinary` path works
   (`texmap/v_2.vert` + `texmap/f_2.frag` from `scePrecompiledShaderEntries`,
   exactly like `samples/piglet`).
6. Rasterization proof: clear to four gray values (0x33, 0x66, 0x99, 0xFF),
   `glReadPixels` the center pixel back and compare. Each value is also shown
   fullscreen for ~1.5 s, so you can see progress even without logs.

The program then cleans up and **returns from `main()`** (which also answers
the phase-0 question of whether returning exits cleanly under GoldHEN).

## How the log comes back

The probe writes every line to three channels:

- **stdout** (same as the toolchain samples),
- **UDP datagrams** to `255.255.255.255:9023` (LAN broadcast — no console IP
  needed; override by editing `AXIOM_S1_LOG_IP` in `spike_s1.cpp` and
  rebuilding),
- **log file** `/data/axiom/spike_s1.log`.

UDP broadcast and the `/data` write are unverified on Orbis — the final
`summary:` line reports how many datagrams were sent and whether the file
opened, so even a failed channel is useful data.

## What you need

Option A (recommended, no local toolchain): the CI artifact. The GitHub
Actions build uploads both packages (main app `IV0000-AXIM00001_00-...pkg`
and the probe `IV0000-AXIM00S01_00-SPIKES1000000000.pkg`) in the `Axiom`
artifact zip of the latest green run.

Option B: build locally on Linux (clang, lld, OpenOrbis toolchain extracted):

```sh
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
make -C spikes/S1          # produces spikes/S1/build/IV0000-AXIM00S01_00-*.pkg
```

## Running it on the PS4

1. On a PC on the same LAN, start a UDP listener on port 9023, for example:
   - `nc -kulw2 9023 | tee s1-capture.txt` (traditional netcat), or
   - `nc -ku -l 9023 | tee s1-capture.txt` (OpenBSD netcat), or
   - `socat -u udp-recv:9023 - | tee s1-capture.txt`
   If none of these work, skip it — the log file below is the fallback.
2. Install the probe package (`IV0000-AXIM00S01_00-SPIKES1000000000.pkg`) the
   same way you install homebrew pkgs.
3. Launch the "Axiom S1 Piglet Probe" bubble from the dashboard.
4. Watch the screen: it should go gray in four steps (dark -> light). It then
   exits by itself and the console should return to the dashboard.
5. Collect the results:
   - whatever the `nc` listener captured,
   - the file `/data/axiom/spike_s1.log` (via the FTP homebrew you normally
     use),
   - plus what you saw on screen (colors? did it exit back to dashboard?).
6. Also report (this is S0, asked since phase 0): firmware version, GoldHEN
   version, and how you launched homebrew (installed `.pkg` vs ELF loader).

## What to paste back

Paste the full text output (capture or log file), or at minimum:
- the lines from `==== Axiom S1 Piglet probe ====` to the final
  `[S1] channels: ...` line,
- the one-line `[S1] RESULT: ...` summary,
- whether the four gray screens appeared and whether the app returned to the
  dashboard by itself.

If nothing could be captured at all, say exactly that — a fully silent run is
itself an S1 result (all three channels failed) and we will add another
channel before continuing.

## Do NOT continue past this spike

S1 is gating per PROJECT_SPEC.md section 9: no loader/JNI work starts before
the S1 result is recorded and a go/no-go decision for the graphics path is
written into `docs/SPIKES.md`.
