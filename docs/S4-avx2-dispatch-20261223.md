# S4 follow-up - are the AVX2 clusters guarded by CPU dispatch?

Date: 2026-12-23. Target: `libroblox.so` from the user's APK
(sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`,
121,905,560 bytes, stripped, no `.symtab`). Host-side analysis only - no console.

## Answer

**Not proven.** The binary contains AVX2 code, a working AVX2 CPU-feature check
and a WebRTC AVX2 kill switch, but none of the AVX2 code is *locally* guarded by
`cpuid`: no AVX2 function contains `cpuid`/`xgetbv`, none is a direct or 2-hop
callee of a `cpuid` function, and none of the AVX2 clusters reads the AVX2
feature flag globals. 47 of 187 AVX2 functions are address-taken (possible
function-pointer dispatch), but that alone does not prove the pointer is
selected by CPU features. The Jaguar risk therefore stays **open**: treat AVX2
as unsafe until a console run proves the guarded path is taken (or until
emulation exists).

## Method

1. Function starts from `.eh_frame_hdr` (232,634 FDEs; the binary has no
   `.symtab`), so every instruction is attributed to an FDE range.
2. `llvm-objdump -d --no-show-raw-insn` over the whole file, streamed through a
   parser that classifies AVX2 with the exact two-pass matcher from
   `tools/inventory.sh` (S4), records `cpuid`, `xgetbv`, direct call/jump
   edges, and groups hits into 64 KiB regions.
3. `cpuid` sites cross-checked by scanning `.text` for the `0f a2` opcode and
   disassembling each candidate window: **121 confirmed** `cpuid` (the same
   number the parser found), 17 `xgetbv`.
4. Address-taken analysis: `.rela.dyn` is `SHT_ANDROID_RELA` (APS2 packed), so
   the packed stream was decoded (grouped SLEB128 deltas, format documented by
   lld/bionic). 593,911 `R_X86_64_RELATIVE` + 65 `GLOB_DAT` + 22 `R_X86_64_64`
   relocations; 392,353 targets land in executable sections.

## Numbers

- AVX2 instructions: **22,529** in **187 functions**, across **37** 64 KiB
  regions (clusters).
- `cpuid`: 121 in 41 functions. `xgetbv`: 17.
- AVX2 functions with `cpuid` in the same function: **0**.
- AVX2 functions with `cpuid` in a direct caller: **0**.
- AVX2 functions with `cpuid` in a 2-hop caller: **0**.
- AVX2 functions whose address is materialised by a relocation: **47/187**.
- References to the AVX2 feature globals (below) inside any AVX2 cluster: **0**.

### The S4 count is a lower bound

S4 reported 15,453 AVX2 in `libroblox.so`; the same matcher applied faithfully
gives 22,529. Cause: pass (b) of the matcher greps for the full mnemonic
alternation but its second `grep -oE` extraction lists only
`vpadd|vpsub|vpmul|vpcmpgt|vpcmpeq|vpavg|vpabs|vpsll|vpsrl|vpsra|vpand|vpor|vpxor|vpalignr|vpshufb|vptest`
- it drops `vpunpck|vpack*|vphadd|vphsub|vpsign|vpblendvb|vpermil|vround|vextract|vinsert`,
which the first grep accepts. Example in region 0x3190000: faithful matcher
3,276 hits, S4 matcher 2,596 (680 lost, e.g. `vpaddd`, `vpsubw`, `vpunpckldq`,
`vpackssdw`). **Fix in `tools/inventory.sh` before quoting AVX2 counts again.**

## CPU-feature detection found in the binary

One detection routine at `0x20862c7` (inside the FDE next to
`Java_com_roblox_engine_jni_NativeGLInterface_nativeGameGlobalInit`) does:

- `cpuid` leaf 0 -> max leaf, then leaf 1;
- stores `ecx` bit 9 (SSE) at `0x7503268`, bit 19 (SSE2) at `0x750326c`;
- checks `OSXSAVE` (`ecx & 0x1c000000`), runs `xgetbv`, checks XMM/YMM state
  (`eax & 0x6`), sets an AVX flag at `0x7503270`;
- `cpuid` leaf 7 -> `ebx` bit 5 (**AVX2**) stored at `0x7503274`;
- also stores leaf-1 bits at `0x750327c`/`0x7503280`.

So AVX2 detection exists and the result is a global. The AVX2 clusters do not
read it, and it is not read in the clusters' address range at all.

`WebRTC-Agc2SimdAvx2KillSwitch` (plus the Neon/SSE2 variants) is present, so
WebRTC's AGC2 SIMD path has a runtime switch. That is evidence for *some*
dispatch, not for every cluster.

## Per-cluster overview

`avx2` = AVX2 instructions in the 64 KiB region, `fns` = AVX2 functions,
`guard` = functions with cpuid in same/caller/2-hop (all zero).

```
cluster     avx2  fns  guard
28b0000     751    7  0/0/0
28c0000     381    6  0/0/0
28e0000      46    2  0/0/0
2930000     572    3  0/0/0
29e0000    1605    2  0/0/0
29f0000    1540    1  0/0/0
2a00000     503    4  0/0/0
2a10000     750    1  0/0/0
2a20000     598    1  0/0/0
2a30000     699    1  0/0/0
2a40000     667    1  0/0/0
2a50000     645    2  0/0/0
2a60000     720    1  0/0/0
2a70000     633    1  0/0/0
2a80000     730    1  0/0/0
2a90000     600    1  0/0/0
2aa0000     593    1  0/0/0
2ab0000      92    4  0/0/0
2ac0000     473    2  0/0/0
2c60000      22    1  0/0/0
2c70000    1862    1  0/0/0
3090000     923   50  0/0/0
3180000     378    5  0/0/0
3190000    3276    3  0/0/0
31a0000    1337   24  0/0/0
31b0000     507   27  0/0/0
3250000      90    4  0/0/0
3fd0000     135    7  0/0/0
3fe0000      81    8  0/0/0
3ff0000     144    1  0/0/0
4000000      64    5  0/0/0
4010000      64    4  0/0/0
4020000      16    3  0/0/0
4030000     103    9  0/0/0
4050000     136    3  0/0/0
4060000      56    1  0/0/0
41a0000     737    2  0/0/0
```

## What would settle it

- A console probe that runs the detected AVX2 feature check and then calls one
  AVX2 function behind a SIGILL handler, logging whether SIGILL fires (Jaguar
  has no AVX2) - S3's loader work makes this possible.
- Or intercept/emulate AVX2 (Cordial's `libbadcpu` does not cover it).
