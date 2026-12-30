# Axiom agent working habits

These rules are mandatory for every session working in this repository.
`PROJECT_SPEC.md` has the full project protocol; this file records the
practical habits learned during Phase 4.

## Start of session
1. `git pull --rebase` (or `git pull`), then check `git status --porcelain=v1`.
   Never overwrite or revert existing user/untracked work.
2. Read `HANDOFF.md`, `docs/STUB-AUDIT.md`, and `docs/PRIOR-ART.md` first.
   Older handoffs live in `docs/handoff/` and stay there as history.
3. Use the run files the user actually supplied (`~/P4.log`,
   `~/P4.heartbeat`, and `last_step.txt` if sent). Repo-root copies such as
   `P4.log` are stale unless the user says otherwise; compare hashes/line
   counts before drawing conclusions.
4. Record the exact guest binary hash used for any static analysis.

## Reading and evidence
1. Grep logs and docs for the target lines/symbols; do not dump whole files
   into the conversation. For a large run log, filter by `net:`, `dns:`,
   `setsockopt`, `connect`, `STEP:`, `FAIL`, `errno=`, etc.
2. Disassemble only the address window around the call site or branch in
   question. Use symbol/offset context and exact guest-base arithmetic; do
   not read the entire `.text`.
3. Keep three categories separate in notes and `HANDOFF.md`:
   - **console-observed facts** (quote log line + line number),
   - **static facts** (address, instruction, ELF hash, ABI source),
   - **inference / next test** (what the next run must prove).
   Never present an inference as a console result.
4. Verify guest ABI numbers from the actual PS4/FreeBSD kernel headers or
   pinned prior-art overlays, not just OpenOrbis's Linux-shaped headers.
   Record the source and license in `docs/PRIOR-ART.md` / `THIRD_PARTY.md`.
   Never fake success for an unsupported option or syscall: return the real
   failure errno and log it.
5. Check truth before changing policy: TLS certificate verification must
   stay enabled. If a file is missing/EACCES, diagnose and fail loudly; do
   not skip checks or fabricate data.

## Logging
1. Logs are for actionable evidence: start, completion counts, concrete
   failures, errno, bounded safe arguments. Never log cookies, tokens,
   payloads, raw headers, or control characters.
2. Per-call logs must be bounded (fixed-size names/fields, line caps,
   truncation) and preserve guest errno across success and failure.
3. High-frequency proven loops (for example 2,378 constructors) must not
   emit one line per item. Log a phase start, final called/skipped counts,
   and failures only; update `last_step.txt` (and heartbeat/signal ring) on
   each item so a crash still points at the exact constructor/offset.
4. Prefer quiet breadcrumb helpers (`axiom_log_breadcrumb`) over
   `axiom_log_step` for noisy inner loops. `last_step.txt` is the crash
   locator; the console log should stay readable.
5. Never test or debug by writing outside `/data/axiom/` on console/device.

## Code and tests
1. Make small, focused commits, one concern each; commit after each task.
2. Add host regression coverage alongside fixes (`make -C tests run`).
   Tests must pass on host; separate host-verified from console-verified.
3. Match existing C++17/shim style and patterns. No silent TODOs; use an
   explicit logged trap for out-of-scope behavior.
4. Keep changes narrow to the logged/static cause. Do not speculate-fix
   downstream failures before the current console evidence.
5. Build/verify the Orbis target when changing `spikes/P4`/headers, not just
   host tests, before handing off.

## Git, CI, artifacts
1. Never commit `ci-artifacts/`, `build/`, guest binaries (`*.so`, APK,
   `libroblox.so`), raw private logs, cookies, tokens, or diagnostics with
   secrets. Check `git status` before every commit.
2. Push commits to `main`, watch the GitHub Actions run for the final
   commit, and record the green run link/id and exact artifact ids/sizes/
   sha256 hashes in `HANDOFF.md`.
3. Archive the previous `HANDOFF.md` into `docs/handoff/NN-<stage>.md`
   before overwriting it. Keep all required `HANDOFF.md` sections
   (`## Stage` is CI-checked); no artificial length limit, old history stays
   in `docs/handoff/`.
4. When stopping, report the fresh CI artifact id/path, the exact `.pkg`
   name + sha256, the matching `spike_p4.elf` sha256 for symbolization, and
   the exact files the user must send back from the console run. State that
   build artifacts are not files to send back.
