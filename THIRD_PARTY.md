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
| minecraft-linux (`mcpelauncher-linker`, `libjnivm`) | MIT | Planned ports for the loader (Phase 1) and JNI layers, pending S5. | Per PROJECT_SPEC.md; re-verify in repos before porting. |
| fake-jni | MIT (per PROJECT_SPEC.md) | Candidate JNI layer, pending S5. | To verify before use. |
| AOSP bionic | Apache-2.0 | libc behavior and header-layout reference for the generated ABI tables. | Per PROJECT_SPEC.md. |
| AGDK GameActivity | Apache-2.0 | Defines the activity/surface/input contract the engine uses. | Per PROJECT_SPEC.md. |
| SDL-PS4 (OpenOrbis/SDL-PS4, port by znullptr) | UNVERIFIED | Optional graphics bring-up path (Phase 3), per S1. | Check its license before any use. |
| orbisdev/liborbis | UNVERIFIED | Piglet usage reference ( GLES 2.0 + Piglet samples). | Check before use. |
| Moonlight-ps4 | UNVERIFIED | CI/packaging pattern reference only, not a dependency. | Check before borrowing anything. |
| Sober | Closed source | Conceptual reference only. Nothing used, nothing copied. | — |
| Roblox Android APK libraries | Proprietary (Roblox) | NEVER committed or distributed. The user extracts them from their own APK and uploads them to their own console. | — |
| Sony Orbis system modules (`libScePigletv2VSH.sprx`, `libSceShaccVSH.sprx`, `right.sprx`) | Proprietary (Sony) | Loaded from the console at runtime; `right.sprx` and the sample sce_sys icons are copied at build time from the toolchain's hello_world sample, never committed to this repo. | — |

Note on the GPL-derived build files: the Makefile and packaging flow in this
repository are derived from the GPL-3.0 hello_world sample (the build flags
themselves — target triple, `-isysroot`, linker script, fself/paid flags — are
functional constants of the toolchain). Axiom is GPL-3.0, so the derivation is
license-compatible and no rewrite is needed; the flags/structure provenance is
kept documented here for completeness.
