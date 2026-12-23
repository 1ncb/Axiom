# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING ON USER** (P4 run 3)

## Summary
P4 run 2 is classified as far as its two files allow: the signal guard was
installed for all five signals (alternate stack FAILED), 2378 constructors were
skipped, then `JNI_OnLoad` was entered at `libroblox.so+0x204e853`. There is no
`SIGNAL:` block, no `exit`/`abort` shim line, no guest `sigaction` line and no
`JNI:` line, and the heartbeat file is 0 bytes - so the files do not say whether
the process exited, was killed or hung, or where.

Reading the user's own `libroblox.so` explained the zero constructors: its
`.init_array` is zero in the file but is filled by 2378 `R_X86_64_RELATIVE`
packed relocations at load time. The loader's APS2 decoder applied a group's
offset/addend deltas once per group instead of once per relocation, so nearly
all of them were mis-applied. That is fixed, with a host regression test. A
console run is needed to see whether constructors now run and `JNI_OnLoad`
returns.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Commits: `d45b686` (loader APS2 fix + host test), `8d1ecbc` (docs
  correction), `f74c766` (test tags for old glibc), and this handoff commit.
- CI: **GREEN** - run `51440652069` on `f74c766`; jobs `build` (includes the
  OpenOrbis v0.5.4 P4 cross-build), `s1v-vulkan` and `s3-tls` all success.
  The first run of the fix, `51440330598` on `8d1ecbc`, failed in `build`
  because Ubuntu's `<elf.h>` does not define `DT_ANDROID_RELA`; `f74c766` adds
  the fallback defines to the host test.
- Toolchain: OpenOrbis SDK v0.5.4 (P4 cross-builds); Android NDK r28c for
  guest-side ABI facts.

## Files created or changed
- 2026-12-23 - `src/loader.cpp` - `apply_android_rela`: grouped offset and
  addend deltas are now added per relocation (bionic semantics), not once per
  group; logs a MISMATCH if the applied count differs from the header count.
- 2026-12-23 - `tests/loader_host_test.cpp` - test C encodes an APS2 group of
  five `GLOB_DAT` relocations and requires every `.init_array` slot to be
  filled and run once. It FAILs on the old decoder and PASSes on the fixed one.
- 2026-12-23 - `docs/PHASE4-JNI.md` - corrected the `.init_array` section,
  added the run-2 classification and the JavaVM table replacement.
- 2026-12-23 - `docs/handoff/17-phase4-run2-packed-relocations.md` - the
  previous handoff, archived.
- 2026-12-23 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| The supplied files are from run 2 | **VERIFIED** | `P4.log` has per-signal guard lines and `entries=2378 called=0 skipped=2378`; the old build logged 2378 `fn=0` lines instead |
| Guard installed for all 5 signals | **VERIFIED (console log)** | `P4 signal guard SIGILL/SIGSEGV/SIGBUS/SIGFPE/SIGABRT: sigaction rc=0 handler_ours=yes` |
| Alternate signal stack installed | **NO (console log)** | `P4 signal guard: alternate stack=FAILED` |
| Stop happened right after entering JNI_OnLoad | **VERIFIED (console log)** | last line `STEP: entering JNI_OnLoad fn=0x2097fa853 libroblox.so+0x204e853`; no later line, no result block |
| No caught signal, no shim-logged exit/abort | **VERIFIED (console log)** | no `SIGNAL:`, no `exit(...)`, `_exit`, `abort()`, `pthread_exit` line |
| Whether it hung, exited or was killed | **UNKNOWN** | heartbeat file is 0 bytes, so it did not distinguish them |
| Why the heartbeat is empty | **UNKNOWN** | the thread started (log line 2); the file exists but has no line. Possible: process lifetime under 1 s after start, the thread never ran, or the file was truncated after the fact. Not proven |
| `.init_array` is filled by packed relocations | **VERIFIED (PC, real library)** | sha256 `6067...343d`; `readelf -r` shows 2378 `R_X86_64_RELATIVE` at `[0x7367940,0x736c390)`, 3 at `.fini_array`, 869 in the dyninit sections; an independent decoder matches readelf on all 593998 relocations (offset and addend) |
| `DT_INIT` / `DT_PREINIT_ARRAY` present | **NO (PC)** | `readelf -d` lists neither; the 5-byte `.init` is never invoked |
| No engine code reads those ranges | **VERIFIED (PC)** | full `objdump -d` scan: no RIP-relative operand targets them |
| APS2 decoder was wrong | **VERIFIED (host test)** | test C fails on `HEAD~2` loader, passes on the fixed one |
| JNI_OnLoad replaces `vm->functions` | **VERIFIED (static, PC)** | at `0x204f285` it writes Roblox's own table (`0x7ac1590`) into the JavaVM, so the run-2 GetEnv/Attach logging cannot fire afterwards |
| First possible logged JNI action is `FindClass(.../LoggingProtocol)` | **VERIFIED (static)** | call at `0x204e8a8`; no `JNI:` line in the run-2 log |
| The relocation fix makes JNI_OnLoad return | **UNVERIFIED** | needs P4 run 3 |
| AVX2 is behind CPUID dispatch | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md` |
| JNI table fully populated | **VERIFIED (host)** | `tests/fake_jni_host_test.cpp`: PASS |

## What the user must do next
1. Download the `Axiom` artifact from the CI run of this push and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` from `/data/pkg` as before.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged.
3. Run P4, then send back **both** `/data/axiom/logs/P4.log` and
   `/data/axiom/logs/P4.heartbeat`, plus `/data/axiom/logs/last_step.txt`.
4. Tell me whether the console closed normally, froze, or showed a CE error.

Expected now: `P4 initializers libroblox.so: entries=2378 called=2378
skipped=0` with `ctor libroblox.so N/2378 fn=...` lines, then the JNI lines and
either `returned from JNI_OnLoad`, an `exit`/`abort` line, a `SIGNAL:` block, or
only heartbeat lines (hang).

## Results received so far
- 2026-12-23 - P1 run 4 (console): PASS (previous stage).
- 2026-12-23 - host tests: `make -C tests run` - shims PASS, fake JNI PASS,
  loader PASS (including the new APS2 test C).
- 2026-12-23 - P4 run 2 (console): guard all 5 ours, alt stack FAILED;
  constructors 2378/0/2378; entered JNI_OnLoad at `+0x204e853`; no SIGNAL,
  exit, abort, sigaction or JNI line; heartbeat 0 bytes. Log at
  `/data/data/com.termux/files/home/P4.log`, not committed.

## Decisions made
- The empty `.init_array` was a loader bug, not a property of the library:
  fix the decoder, do not special-case the library.
- Do not claim the JNI_OnLoad stop is solved until run 3 shows it.
- Do not add AVX2 emulation or lift the AVX2 gate from this run.
- If run 3 still stops silently, add a watchdog timer that logs RIP/RSP
  periodically instead of guessing (the heartbeat gave no data).

## Open questions and blockers
- Why `JNI_OnLoad` never returned: still needs run 3.
- Why the heartbeat file is empty - not explained by the code as written.
- Alternate signal stack fails on Orbis, so a stack-overflow fault cannot be
  logged reliably.
- Whether the dyninit sections are used by the engine at runtime (they are
  filled by 869 relocations, but no code reads them directly).
- AVX2 dispatch still unproven (gate open).
- S5 port-vs-rewrite still open (own JNI now, FalsoJNI fallback).
- Exact GoldHEN version string (user item).

## Next stage plan
1. Read run 3's `P4.log` + `P4.heartbeat`; check `called=2378`.
2. If `JNI_OnLoad` returns, continue with the `NativeSettingsInterface`
   setters in the logged order.
3. If it still stops silently, add the periodic watchdog (SIGALRM, RIP/RSP +
   module offset) and re-run.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359
proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046** (x86_64
split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
