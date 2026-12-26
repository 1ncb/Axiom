# HANDOFF

## Stage
Phase 4: fake JavaVM/JNIEnv bring-up | status: **WAITING FOR CONSOLE RUN 10 (CI artifact ready)**

## Summary
P4 run 9 (supplied `~/P4.log` and `~/P4.heartbeat`) confirmed the run-8
file/path shim fixes: all `2378/2378` constructors ran, `JNI_OnLoad`
returned `0x10006`, the signal guard and `NativeSettingsInterface` setters
ran, and `MainGameActivity.nativeSetAssetPath` logged
`setAssetFolder /data/axiom/assets`. The next line was:

```
RBXCRASH: UnhandledException (N5boost10filesystem16filesystem_errorE
boost::filesystem::canonical: No such file or directory: "/data/axiom/android")
```

Root cause (verified by guest disassembly, APK layout and prior art):
- `libroblox.so` `NativeSettingsInterface`/`MainGameActivity`
  `nativeSetAssetPath` (`0x2d25329` -> internal `0x219839e`) logs
  `setAssetFolder %s` (`0x4cb2a7`), then derives the sibling `android` folder
  from the **parent** of the supplied path: parent helper `0x207570e`
  (slash scan `0x2075762`, substring `0x2075830`), literal `"android"` at
  `0xa5b482`, append via `0x20754d8` (`path::operator/=`), canonicalize via
  `0x21994e0`/`0x219971b`. With `/data/axiom/assets`, the parent is
  `/data/axiom`, so it canonicalizes `/data/axiom/android`, which does not
  exist. `/data/axiom/assets/android` and `/data/axiom/assets/content` both
  exist in the APK and on the console (user FTP report).
- Passing `/data/axiom/assets/content` makes the parent `/data/axiom/assets`
  and the sibling `/data/axiom/assets/android`, matching the APK layout
  (`assets/content/...` and `assets/android/...`) and ProsperoBlox's
  `nativeSetAssetPath(<assets>/content)` in `docs/PRIOR-ART.md`.
- Other directory setters were checked in disassembly:
  `nativeSetCacheDirectory` (`0x207363e`), `nativeSetFilesDirectory`
  (`0x20736f1`), `nativeSetExternalDirectory` (`0x2d07b31`), and
  `nativeSetBaseDataDirectories` (`0x212d0c1`) only copy their jstring
  arguments into globals; none derives a sibling path. No equivalent mistake.

Fix landed in `ef00931`:
- `src/asset_layout.h` - derive `<assets>`, `<assets>/content`,
  `<assets>/android`; detect missing required folders without creating them.
- `spikes/P4/spike_p4.cpp` - AAssetManager root for the libandroid shim and
  fake JNI stays `/data/axiom/assets`; `MainGameActivity.nativeSetAssetPath`
  now receives `/data/axiom/assets/content`; removed the unconditional
  `mkdir("/data/axiom/assets")`. Startup logs the three paths and logs
  `P4 required asset folder MISSING: <path>` for each missing required
  folder (never creates folders to silence an error).
- `tests/asset_layout_host_test.cpp` + `tests/Makefile` - host test covers the
  `/content` path's parent/sibling derivation, missing-folder reporting, and
  that the check creates no directories. `make -C tests run` passes all four
  binaries.
- `getProcessTimestamp` and `Class.getClassLoader` still log unimplemented;
  run 9 continued through all setters to `nativeSetAssetPath`, so there is no
  evidence either blocked. Left unchanged.

## Repo state
- GitHub repo: `1ncb/Axiom`, branch `main`.
- Code fix commit: `ef00931` (`fix(phase4): pass <assets>/content to
  nativeSetAssetPath and check asset folders`). Docs/handoff follow on top.
- Local host tests: `make -C tests run` PASS (shims, fake JNI, loader,
  asset layout; registry 620 symbols, coverage 505/505 P1 imports).
- Local OpenOrbis P4 ELF compiles and links (P4 `spike_p4.elf`); packaging
  with `create-fself` must run on the x86_64 Linux CI runner (local Termux
  aarch64 cannot execute the bundled Linux binary).
- CI: **GREEN** - run `51992083851` on code commit `ef00931`; all jobs
  `build`, `s1v-vulkan`, `s3-tls` succeeded. Build job host tests ran all
  four binaries, including `asset_layout_host_test: PASS`.
- Artifact `Axiom` (build job), artifact id `17928979076`,
  zip SHA256 `1767c9de7577a90397c686819aef678e20703e6128f4e61f6e1f5fd17622e894`
  (24,534,026 bytes), downloaded and inspected:
  - `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes), sha256
    `adbd788bf2929cb53ec78d1fa201ca889b938699e245330b179709e8c577c89a`.
  - `build/eboot.bin` (935,776 bytes), sha256
    `37ce176fd7cb6d9aaf8455bdaf8500dcd7ca7a070a40ddea3588638a7636a806`
    (main app, unchanged; the P4 eboot is embedded in the P4 pkg).
  - Previous run-9 pkg was `aaaf933f...832691`; do not reuse it.

## Files created or changed
- 2026-12-26 - `src/asset_layout.h` - new asset path derivation and
  missing-folder check (no directory creation).
- 2026-12-26 - `spikes/P4/spike_p4.cpp` - pass `<assets>/content` to
  `nativeSetAssetPath`; keep AAssetManager root at `<assets>`; startup path
  and missing-folder logs; remove unconditional assets `mkdir`.
- 2026-12-26 - `tests/asset_layout_host_test.cpp`, `tests/Makefile`,
  `.gitignore` - host test for layout/missing-folder behavior.
- 2026-12-26 - `docs/PHASE4-JNI.md` - run 9 record, disassembly evidence,
  fix and CI artifact.
- 2026-12-26 - `docs/handoff/24-phase4-run8-status.md` - archived prior
  handoff.
- 2026-12-26 - `README.md` - status for run 9 fix and run 10 pending.
- 2026-12-26 - `HANDOFF.md` - this rewrite.

## Verified vs unverified
| Item | Status | Evidence or how to verify |
| --- | --- | --- |
| Run 9 log shows 2378/2378 ctors, JNI_OnLoad 0x10006, setters, `setAssetFolder /data/axiom/assets`, then canonical `/data/axiom/android` missing | **VERIFIED** | Supplied `~/P4.log` and `~/P4.heartbeat` read completely. |
| `nativeSetAssetPath` derives sibling `android` from parent and canonicalizes it | **VERIFIED (static)** | Guest disassembly `0x2d25329` -> `0x219839e`, `0x4cb2a7` log, `0x207570e` parent helper, `0xa5b482` `"android"`, `0x20754d8` append, `0x21994e0`/`0x219971b` canonicalize. |
| APK assets layout is sibling `content/` and `android/` under `assets/` | **VERIFIED (local APK)** | `roblox_x86_64.apk` entries: `assets/content/...` and `assets/android/...`; console FTP report says `/data/axiom/assets/content` and `/data/axiom/assets/android` exist. |
| Other directory setters do not derive sibling paths | **VERIFIED (static)** | Disassembly of `0x207363e`, `0x20736f1`, `0x2d07b31`, `0x212d0c1`: only copy input strings to globals. |
| `nativeSetAssetPath(<assets>/content)` fixes the sibling path locally | **VERIFIED locally** | `asset_layout_host_test` checks parent/sibling computation; local OpenOrbis P4 ELF links. Console verification **UNVERIFIED until run 10**. |
| Startup missing-folder logging and no folder creation | **VERIFIED locally** | Host test confirms check reports missing `content`/`android` and does not create them; P4 removes assets `mkdir`. Console log not yet observed. |
| CI run 51992083851 green + artifact inspected | **VERIFIED** | `gh run view` all jobs success; artifact downloaded, hashes above. |
| `getProcessTimestamp` / `Class.getClassLoader` matter for run 9 | **No evidence** | Both unimplemented log lines appear but run continues through setters; unchanged. |
| `PlatformParams.assetFolderPath` value | **OPEN** | Currently `/data/axiom/assets` (g_asset_dir); not exercised yet in run 9. Revisit if run 10 shows the engine expecting `/content`. |
| AVX2 dispatch is safe | **UNVERIFIED - gate open** | `docs/S4-avx2-dispatch-20261223.md`; gate remains open. |
| Host-side fake_jni `stat` layout | **OPEN RISK** | `src/android/fake_jni.cpp` calls OpenOrbis libc `stat` directly; not changed in this batch (see `docs/STUB-AUDIT.md`). |

## What the user must do next
1. Download/use the `Axiom` artifact from green CI run `51992083851`
   (artifact id `17928979076`) and install
   `IV0000-AXIS00005_00-JNIBRINGUP000000.pkg` (6,619,136 bytes; sha256
   `adbd788bf2929cb53ec78d1fa201ca889b938699e245330b179709e8c577c89a`)
   from `/data/pkg` as before. Do not reuse the run-9 pkg.
2. Keep `/data/axiom/lib/` and `/data/axiom/assets/` unchanged
   (`assets/content` and `assets/android` already present); `/data/axiom/files`
   and `/data/axiom/cache` already exist.
3. Install and run P4; wait ~30 s if it looks stuck, then send back
   `/data/axiom/logs/P4.log`, `/data/axiom/logs/P4.heartbeat`, and
   `/data/axiom/logs/last_step.txt` (include any retry files, naming which
   run produced which file). Also report whether the console closed normally,
   froze, or showed a CE error, and confirm the pkg hash if convenient.
4. In the new log, first check startup lines:
   `P4 asset root=/data/axiom/assets content=/data/axiom/assets/content
   android=/data/axiom/assets/android` and either
   `P4 required asset folders: content and android present` or one
   `P4 required asset folder MISSING: ...` line per missing folder. Then check
   `setAssetFolder /data/axiom/assets/content` and that no
   `canonical ... /data/axiom/android` crash appears; report the next
   crash/step.

Expected in run 10: P4 should progress past `setAssetFolder`/canonical and
into the next `GameActivity.initializeNativeCode` or startup action. New
failure classes to watch: missing-path/canonical errors in other asset paths,
`getProcessTimestamp`/`Class.getClassLoader` if the engine later requires
them, `PlatformParams.assetFolderPath`, or a new `RBXCRASH`/`SIGNAL`.

## Open questions
- Does `PlatformParams.assetFolderPath` need `<assets>/content` rather than
  the current `<assets>` root? Will be decided by run-10 evidence.
- Does `boost::filesystem::canonical` on `/data/axiom/assets/android` pass
  with the Orbis path shims, and what does the engine open next?
- Do `getProcessTimestamp` and `Class.getClassLoader` return values ever
  matter, or are they harmless defaults? No evidence they blocked run 9.
- Are any remaining guest symlink/directory operations hit in run 10?
- Should host-side `src/android/fake_jni.cpp` `stat`/directory calls be
  routed through shims after run 10?
- AVX2 dispatch remains unproven; gate open.

## Next stage plan
1. Read run-10 `P4.log`/`P4.heartbeat`/`last_step.txt`; match the package to
   the CI artifact and confirm startup asset path logs, `setAssetFolder
   /data/axiom/assets/content`, and that canonical `/data/axiom/android`
   no longer crashes.
2. Inspect any new crash line, `RBXCRASH`, `SIGNAL`, or first-time shim log;
   map it to the next concrete shim/native blocker. Check whether
   `PlatformParams.assetFolderPath` or `getProcessTimestamp`/
   `Class.getClassLoader` now matter.
3. Continue Phase 4 through remaining native startup; keep the AVX2 gate
   open until console evidence or emulation justifies lifting it.

## Console profile
Firmware: 13.52 (PS4 Slim, codename Belize) | GoldHEN: "b19" (UNVERIFIED - exact
string pending) | Launch method: browser exploit, semi-untethered; homebrew as
.pkg installed from /data/pkg via GoldHEN's menu | Graphics: RADV Vulkan
1.3.359 proven on this console (S1v, 2026-12-23) | Roblox APK: **2.750.2046**
(x86_64 split; `libroblox.so` sha256
`606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`)
