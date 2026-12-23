# P1 - Roblox loader harness (Phase 1)

**What it is.** Loads `libroblox.so` from the Roblox APK **2.750.2046** (x86_64
split) through the console-validated loader in `src/loader.cpp`. It resolves
`DT_NEEDED` entries against `/data/axiom/lib/`, logs every module, NEEDED entry,
relocation summary, unresolved symbol and `.init_array` constructor call, runs
the initializers in dependency order and exits cleanly.

## What the user must stage

On the PS4, under `/data/axiom/`:

- `/data/axiom/lib/` - all `.so` libraries extracted from the APK x86_64 split
  (`libroblox.so` and companions). Android system libraries
  (`libandroid.so`, `libc.so`, `libEGL.so`, ...) are expected to be absent;
  they are treated as Orbis/built-in shims.
- `/data/axiom/assets/` - the APK assets (listed in the log; not used yet).

Nothing from the APK is committed to this repository.

## What it logs

`/data/axiom/logs/P1.log` (cap 6000 lines) plus `last_step.txt`:

- every file in the lib/assets directories,
- each module as it loads (size, mapping, dynsym count, PT_TLS, NEEDED),
- relocation totals per module and per type (`RELATIVE`, `GLOB_DAT`,
  `JUMP_SLOT`, `64`, `DTPMOD64`, `DTPOFF64`, `IRELATIVE`), including Android
  packed RELA (`APS2`) decoding,
- every unique unresolved symbol (and a final indexed list with hit counts),
- one `STEP: init <module> <i>/<N> fn=...` line per `.init_array` constructor
  (this is also the crash breadcrumb).

Full per-relocation tracing: create `/data/axiom/trace_relocs` before launch
(very verbose, off by default).

## Verdict

`PASS` = no unresolved symbols; `INCONCLUSIVE` = the library loaded but some
imports bound to the trap stub; `FAIL` = loading failed. A crash inside a
constructor shows the last `STEP: init ...` line in `last_step.txt`.

## Run Results (2026-12-23, console)

- **Run 1:** INCONCLUSIVE - `libroblox.so` mapped and relocations applied (593,998 APS2 + 560 PLT); 509 unresolved imports. Raw log: `docs/logs/P1-run1-20261223.log`.
- **Run 2:** 51 unresolved (27 expected + 24 core restored). Raw log: `docs/logs/P1-run2-20261223.log`.
- **Run 3:** 27 unresolved (23 socket entry points + 4 weak dyninit). Raw log: `docs/logs/P1-run3-20261223.log`.
- **Run 4 (Console PASS):** **4 unresolved** (only the four weak `__start/__stop_ls_rbx_dyninit1/4` symbols, which correctly bind to 0). All 505 non-weak P1 imports—including all socket entry points and Bionic shims—successfully resolved. Raw log: `docs/logs/P1-run4-20261223.log`.

.init_array holds 2,378 **NULL** entries; Roblox's real initialization is driven at runtime from its `ls_rbx_dyninit*` sections, which is the objective of Phase 4 (fake JNI/JavaVM bring-up).

## Build

CI builds it in the `build` job through the root Makefile (`spike-P1`), and it
lands in artifact **`Axiom`** alongside the main app. Locally:

```bash
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
make -C spikes/P1
```

Output: `spikes/P1/build/IV0000-AXIS00004_00-ROBLOXLOAD000000.pkg`
(TITLE_ID `AXIS00004`).
