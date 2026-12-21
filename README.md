# Axiom

**Axiom** is an experimental, research-only homebrew runtime for jailbroken PS4 consoles (GoldHEN, Orbis OS), built with the [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) (v0.5.4). It aims to load a user-supplied Roblox Android x86_64 build (`libroblox.so` plus companion libraries) through a ported Android linker, Bionic compatibility shims, a fake JavaVM and Sony's Piglet OpenGL ES module — applying the approach of the Linux projects Sober and Cordial to Orbis OS.

## Status: Phase S (feasibility spikes) — S0 answered, S1 gating run pending

Nothing renders yet. Feasibility on PS4 hardware is unproven and playable performance is not promised; the first realistic milestone is the Roblox app shell rendering on screen. Current state: [HANDOFF.md](HANDOFF.md) (always start there in a new session). Open questions and spike results: [docs/SPIKES.md](docs/SPIKES.md). Full plan, phases and working rules: [PROJECT_SPEC.md](PROJECT_SPEC.md).

## What this is / is not

- It is NOT a port of the official PS4 Roblox package.
- It does NOT boot Linux.
- It does NOT distribute any Roblox or Sony binaries: you extract libraries from your own APK on a PC and upload them to your own console by FTP.

## Legal and account notice

- An unofficial client may violate Roblox's Terms of Service and could risk your Roblox account. This is a research project; use it at your own risk.
- Session cookies are credentials. Axiom handles them in memory only and never logs, stores or commits them.
- Not affiliated with, endorsed by or connected to Roblox Corporation or Sony Interactive Entertainment.

## Console requirements

Target console profile (spike S0, user report 2026-12-21; items marked UNVERIFIED are confirmed on the console):

- Jailbroken PS4 Slim (codename Belize) on firmware 13.52.
- GoldHEN; the user-reported version string is "b19" (UNVERIFIED — read the exact string from Settings > GoldHEN and report it back).
- Jailbreak via the browser exploit, semi-untethered: it must be re-run after every full reboot. Nothing in Axiom depends on rest mode or on anything surviving a reboot.
- Homebrew is installed as a `.pkg` (packaged with OpenOrbis LibOrbisPkg): FTP the pkg to `/data/pkg` (GoldHEN's FTP server is believed to be on port 2121 — UNVERIFIED, check your FTP app), then install it from GoldHEN's menu (exact menu path UNVERIFIED — confirm on the console). No payloads or BinLoader are used.
- The console may be kept fully offline from Sony's servers; tests assume FTP over the local LAN only, no internet access.
- Roughly 5 GB of usable app memory.
- FW 13.52 is UNTESTED with OpenOrbis v0.5.4 (the community reference validated FW 9.00 only): stubs, NIDs and module locations must not be assumed; spike S1 reports what it actually finds, verbatim.
- Test programs write only under `/data/axiom/` — no kernel patching, no system files, no rest-mode tests.

## Building (Linux)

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

## Runtime data layout (FTP to console)

- `/data/axiom/logs/` — run logs written by every Axiom binary (`<name>.log`, plus `last_step.txt` crash marker). Fetch these over FTP to see where a test stopped or died; exact paths per program in HANDOFF.md and `spikes/S1/README.md`.
- `/data/axiom/log_target.txt` — optional: put your PC's IP here (`a.b.c.d` or `a.b.c.d:port`, default port 9023) and every Axiom binary also streams its log lines to your listener over UDP while it runs.
- `/data/axiom/lib/` — libraries extracted from the Roblox x86_64 split APK (`libroblox.so` + companions). Never commit them.
- `/data/axiom/assets/` — extracted Roblox assets. Never commit them.

## CI

`.github/workflows/build.yml` runs on every push: it discovers the toolchain release asset at run time (loud failure printing the real asset list if none matches), sanity-checks the archive layout, installs host deps, builds, and uploads `build/eboot.bin` + `build/*.pkg` as artifacts.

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
│   ├── SPIKES.md
│   └── handoff/           (archived handoffs, one per stage)
├── src/main.cpp           (phase 0 bring-up binary)
├── src/axiom_log.h        (shared console logging header: file + UDP + last_step + screen hook)
└── spikes/                (S1–S6 standalone test programs, later phases)
```

## Docs

- [PROJECT_SPEC.md](PROJECT_SPEC.md) — objectives, constraints, phases, working rules, handoff protocol.
- [HANDOFF.md](HANDOFF.md) — current stage, repo state, verified/unverified table, next steps.
- [docs/SPIKES.md](docs/SPIKES.md) — spike S0–S7 question/method/result/decision records.
- [docs/handoff/](docs/handoff/) — archived handoffs.
- [THIRD_PARTY.md](THIRD_PARTY.md) — license inventory; Axiom's own license is GPL-3.0.
