# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING ON USER** (P4 run 4)

## Summary
Run 3 is classified: it is a **hang** inside constructor 2,
`libroblox.so+0x1b97b40`, not a crash and not an exit. The APS2 relocation fix
worked (593998 decoded = header count, no MISMATCH, 2378/2378 constructor slots
non-null, real `fn=` addresses), and constructor 1 completed. Constructor 2 is a
guard-protected static initializer that registers a destructor in libc++'s exit
registry and walks the `pb_defaults` chain; the chain terminates, so the hang is
in the registry/allocator/mutex path, not in the chain walk. No signal, no exit
line, heartbeat alive for 133 s.

Run 4 adds a watchdog sampler: every 5 s it sends `SIGUSR1` to the main thread
and the handler logs RIP/RSP/RBP + module offset, so the next run names the
exact instruction instead of guessing. `sigaltstack`'s errno is now logged, the
alternate stack is 16 KiB aligned, and `SA_ONSTACK` is only requested when it was
installed. The heartbeat also records how long the current step has been stuck.

## Repo state
- GitHub account and repo: 1ncb/Axiom, branch `main`
- Commits: `d45b686` (loader APS2 fix + host test), `f74c766` (test tags for old
  glibc), `41aafc6` (run-2 handoff), `6331c90` (README), and this run-3 commit.
- CI: **GREEN** - run `51446541109` on `395912b`; jobs `build` (includes the
  OpenOrbis v0.5.4 P4 cross-build and the host shim tests), `s1v-vulkan` and
  `s3-tls` all success. The commit that records this line is docs-only.
- Toolchain: OpenOrbis SDK v0.5.4 (P4 cross-builds); Android NDK r28c for
  guest-side ABI facts.

## Files created or changed
- 2026-12-23 - `src/signal_guard.{h,cpp}` - added the SIGUSR1 watchdog sampler
  (logs RIP/RSP/RBP + module offset and the breadcrumb ring); `GuardStatus` now
  carries the `sigaltstack` errno; the alternate stack is 16 KiB aligned and
  `SA_ONSTACK` is only set when it was installed.
- 2026-12-23 - `spikes/P4/spike_p4.cpp` - starts the watchdog thread, logs the
  main thread's `RLIMIT_STACK` and the shim's thread-stack default, reports the
  `sigaltstack` errno, and the heartbeat now includes `stuck=<s>` and
  `samples=<n>`.
- 2026-12-23 - `docs/PHASE4-JNI.md` - run-3 classification and the static look
  at constructor 2.
- 2026-12-23 - `docs/handoff/18-phase4-run3-ctor-hang.md` - the previous handoff,
  archived.
- 2026-12-23 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| The supplied files are from run 3 | **VERIFIED** | real `fn=` constructor addresses (not `fn=0`); heartbeat's last step names the same constructor as the last log line |
| Relocations applied without MISMATCH | **VERIFIED (console log)** | `DT_ANDROID_RELA: 593998 relocations decoded (header count 593998)`; no `MISMATCH` line; type counts sum consistently |
| All 2378 `.init_array` slots are non-null | **VERIFIED (console log)** | `DT_INIT_ARRAY ... entries=2378 non-null=2378` |
| Constructors started running | **VERIFIED (console log)** | `ctor libroblox.so 1/2378` completed, `ctor libroblox.so 2/2378` logged |
| Stop is a hang in constructor 2 | **VERIFIED (console log)** | `HB 133 s alive step=ctor libroblox.so 2/2378 ... guard=5/5`; no `SIGNAL:` block, no exit/abort line |
| Constructor 2 never returned | **VERIFIED (console log)** | no later ctor line, no result block, heartbeat repeats ctor 2 |
| Constructor 2 is a guard-protected static init | **VERIFIED (static, PC)** | `0x1b97b40` = `jmp 0x1b97d20`; `0x1b97d20` = guard `0x74ab378` acquire / body `0x300db73` / release |
| `pb_defaults` chain walk terminates | **VERIFIED (PC, real library)** | simulated the loop on the file data: 1 iteration |
| The hang is in the registry/allocator/mutex path | **INFERENCE** | the guard body's only work is `0x1b97d75` (registry lock/push/unlock) plus the terminating chain walk; not pinned to an instruction |
| Whether the futex wait path was reached | **UNKNOWN** | no `syscall(...) -> ENOSYS` line; it needs contention or guard re-entry, neither proven |
| Alternate signal stack installed | **NO (console log)** | still `alternate stack=FAILED`; run 4 reports the errno |
| Exact hung RIP | **UNKNOWN** | run 4's watchdog sampler answers it |
| Whether the JNI bring-up works | **UNVERIFIED** | JNI_OnLoad is not reached until the constructors finish |
| AVX2 is behind CPUID dispatch | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md` |
| JNI table fully populated | **VERIFIED (host)** | `tests/fake_jni_host_test.cpp`: PASS |

## What the user must do next
1. Download the `Axiom` artifact from the CI run of this push and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` from `/data/pkg` as before.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged.
3. Run P4, let it sit at least ~30 s if it looks stuck, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat` and
   `/data/axiom/logs/last_step.txt`.
4. Tell me whether the console closed normally, froze, or showed a CE error.

Expected now: ctor lines, then `SAMPLE:` lines every 5 s while stuck, with
`SAMPLE: module=libroblox.so offset=0x...` and `SAMPLE: rip=0x...`. That names
the exact instruction. If `samples=` in the heartbeat stays 0, the main thread
never took SIGUSR1 and the log will say so.

## Results received so far
- 2026-12-23 - P1 run 4 (console): PASS (previous stage).
- 2026-12-23 - host tests: `make -C tests run` - shims PASS, fake JNI PASS,
  loader PASS (including the APS2 test C).
- 2026-12-23 - P4 run 2 (console): guard all 5 ours, alt stack FAILED;
  constructors 2378/0/2378; entered JNI_OnLoad at `+0x204e853`; no SIGNAL,
  exit, abort, sigaction or JNI line; heartbeat 0 bytes.
- 2026-12-23 - P4 run 3 (console): guard 5/5, alt stack FAILED; relocations
  593998 = header, no MISMATCH; 2378/2378 slots; ctor 1 done, ctor 2 entered at
  `libroblox.so+0x1b97b40` and hung; heartbeat 133 s, no SIGNAL/exit/JNI line.
  Logs at `/data/data/com.termux/files/home/P4.log` and `P4.heartbeat`, not
  committed.

## Decisions made
- Run 3 is a hang, not a crash: the 133 s heartbeat and the absent SIGNAL block
  say so; do not call it an exit.
- Do not guess the hung instruction: sample RIP with a watchdog instead.
- Do not implement futex merely because it is missing: this run shows no
  evidence it was reached. It stays an open question.
- Do not add JNI methods before JNI_OnLoad returns.
- Do not claim AVX2 dispatch; the gate stays open.

## Open questions and blockers
- Where exactly constructor 2 hangs (run 4's `SAMPLE:` lines answer it).
- Why `sigaltstack` fails on Orbis (run 4 logs the errno).
- Whether the futex path is needed for the libc++ guard/mutex.
- Whether the dyninit sections are used by the engine at runtime.
- AVX2 dispatch still unproven (gate open).
- S5 port-vs-rewrite still open (own JNI now, FalsoJNI fallback).
- Exact GoldHEN version string (user item).

## Next stage plan
1. Read run 4's `SAMPLE:` block and map the RIP to the exact instruction.
2. If it is a guard/mutex futex wait, implement the futex shim (hashed wait
   queues over Orbis mutex/condvar) and re-run.
3. If it is the allocator, instrument the allocation path instead.
4. Only after the constructors finish, continue with JNI_OnLoad.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan 1.3.359
proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046** (x86_64
split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
