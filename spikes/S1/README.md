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

## Revision note (attempt 5, 2026-12-22)

Attempt 4 was the first console execution: everything up to display
acquisition works (Piglet + PrecompiledShaders load from
`/<sandboxword>/common/lib/`, config accepted), but `eglGetDisplay` returned
`EGL_NO_DISPLAY` and the probe stopped. The run also revealed two logging
defects, now fixed: expected misses (directories that may not exist, modules
that may be absent) are logged verbatim but can no longer be reported as the
run's "first error" (they are marked `(optional path; probed, not required)`
or logged through the soft channel), and every EGL failure now carries its
`eglGetError` code.

Step 6 now walks a **prerequisite ladder** before giving up — one
`eglGetDisplay` attempt per variant, every result logged verbatim, first
success continues into the unchanged sample flow:

- A — baseline (exactly the sample flow of attempt 4)
- B — `sceSysmoduleLoadModuleInternal(PRECOMPILED_SHADERS)` (0x80000064), the
  system's own route for the shader stack
- C — `sceSysmoduleLoadModuleInternal(VIDEO_OUT)` (0x80000022)
- D — load `libSceGLSlimClientVSH.sprx` from the sandbox lib dir
- E — load `libSceGnmDriver.sprx` from the sandbox lib dir
- F — reconfigure Piglet without `ORBIS_PGL_FLAGS_USE_FLEXIBLE_MEMORY`

If all six fail, the result block carries the ladder summary and the last
`eglGetError` — that code is the decision input, so paste it back verbatim.

## How the log comes back

All output goes through the shared header `src/axiom_log.h` (project logging
rules). Channels:

- **log file** `/data/axiom/logs/S1.log` — every line, flushed + fsynced. The
  exact FTP path is printed at program start. This is the primary channel.
- **crash marker** `/data/axiom/logs/last_step.txt` — rewritten at every step
  with the current step name, so a crash tells you exactly where it died.
- **UDP** — every line is also sent to the address in
  `/data/axiom/log_target.txt` if that file exists (format `a.b.c.d` or
  `a.b.c.d:port`, default port 9023). Upload the file over FTP before the run
  to use this; without it, UDP stays off.
- **on-screen text** — the current step name and the final result block are
  drawn on screen (bitmap font over the probe's own EGL surface) from the
  moment the GL context is up; before that, steps live only in the file.
- **stdout** (same as the toolchain samples).

All channels fail soft: the closing `axiom_log: done. lines=... file=... udp=...`
line reports what actually worked. Only `/data/axiom/` is written.

## What you need

Option A (recommended, no local toolchain): the CI artifact. The GitHub
Actions build uploads both packages (main app `IV0000-AXIM00001_00-...pkg`
and the probe `IV0000-AXIS00001_00-SPIKES1000000000.pkg`) in the `Axiom`
artifact zip of the latest green run. (The probe's TITLE_ID is `AXIS00001`
since attempt 3: PS4 BGFT rejects pkg content ids whose title segment breaks
the `[A-Z]{4}[0-9]{5}` TITLE_ID shape with CE-32957-6.)

Option B: build locally on Linux (clang, lld, OpenOrbis toolchain extracted):

```sh
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
make -C spikes/S1          # produces spikes/S1/build/IV0000-AXIS00001_00-*.pkg
```

## Running it on the PS4

1. (Optional, for live UDP capture) put your PC's IP into
   `/data/axiom/log_target.txt` over FTP (e.g. `192.168.1.50:9023`) and start
   a listener: `nc -ku -l 9023 | tee s1-capture.txt` or
   `socat -u udp-recv:9023 - | tee s1-capture.txt`. Skip if inconvenient —
   the log file is the primary channel.
2. Install the probe package (`IV0000-AXIS00001_00-SPIKES1000000000.pkg`) the
   way you install homebrew pkgs (for this console: FTP to `/data/pkg`, then
   install from GoldHEN's menu — see HANDOFF.md). If the installer refuses,
   note the exact error text and the pkg file size.
3. Launch the "Axiom S1 Piglet Probe" bubble from the dashboard.
4. Watch the screen: step names appear as text once the GL context is up
   (`2 DIR ENUM` ... `13 SUMMARY`), the display flashes gray four times
   (dark -> light) during the readback step, and the run ends with an
   `=== AXIOM RESULT: S1 ===` screen held for several seconds. It then exits
   by itself and the console should return to the dashboard. Note: if no
   ladder attempt produces a display, nothing is drawn and the probe quits
   after logging the six attempts — that can look like attempt 4's quick
   silent exit, but the log now says exactly which variants failed and with
   which EGL error codes.
5. Collect the results:
   - whatever the `nc` listener captured (if UDP was enabled),
   - the file `/data/axiom/logs/S1.log` (via FTP; also grab
     `/data/axiom/logs/last_step.txt` if the app died mid-run),
   - plus what you saw on screen (step text? gray flashes? result screen?
     did it exit back to dashboard?).
6. Also report: the exact GoldHEN version string (Settings > GoldHEN) and,
   if the installer refused the pkg, the exact error text and the pkg file
   size on disk.

## What to paste back

Paste, in order of usefulness:
- the whole `=== AXIOM RESULT: S1 ===` ... `=== END ===` block from the log
  file (or the nc capture),
- the full log `/data/axiom/logs/S1.log` if anything looks off, and
  `/data/axiom/logs/last_step.txt` if the app crashed mid-run,
- what you saw on screen (step text? four gray flashes? result screen?
  clean exit to dashboard?),
- if the pkg refused to install: the exact installer error text and the pkg
  file size.

If nothing could be captured at all, say exactly that — a fully silent run is
itself an S1 result (no channel worked) and we will add another channel
before continuing.

## Do NOT continue past this spike

S1 is gating per PROJECT_SPEC.md section 9: no loader/JNI work starts before
the S1 result is recorded and a go/no-go decision for the graphics path is
written into `docs/SPIKES.md`.
