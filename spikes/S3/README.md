# S3 - TLS and C++ probe

**What it is.** The gating spike that asks whether an NDK-built Android
x86_64 shared object can run on Orbis threads: `%fs:0x28` stack canary,
`thread_local` init/destruction, C++ exceptions (`.eh_frame` unwinding),
bionic-sized `pthread_mutex_t`/`pthread_cond_t`, and `.init_array` static
constructors. Record: [docs/SPIKES.md](../../docs/SPIKES.md) S3.

**Shape.** Two halves:

- `guest_s3.cpp` - the Android library. Built by the NDK (x86_64,
  `c++_static`, the same shape as `libroblox.so`: S4 found no
  `libc++_shared.so` in its DT_NEEDED list).
- `spike_s3.cpp` - the Orbis host. A minimal ELF loader maps the guest image,
  applies relocations (RELATIVE, GLOB_DAT, JUMP_SLOT, 64, DTPMOD64, DTPOFF64),
  implements `__tls_get_addr` + `__cxa_thread_atexit_impl` for general-dynamic
  TLS, resolves the guest's undefined libc symbols against shims (bionic
  pthread structs are translated through a side table), reports the guest
  module through a `dl_iterate_phdr` shim so the guest's own libunwind can find
  its `.eh_frame`, runs `.init_array`, then runs the tests on the main thread
  and on two Orbis pthreads.

The guest `.so` is embedded into the eboot (`tools/bin2c.py`), so the `.pkg`
is self-contained - one file to install.

## What the probe reports

- the `%fs:0x28` value on the main thread and each worker (non-zero, stable,
  equal to the host's slot value);
- per-thread `thread_local` counters (must be independent) and how many
  `thread_local` destructors ran (2 after the two workers, 3 after the
  exception worker, 4 after the main thread);
- mutex-protected counter after 2 x 5000 locked increments (must be 10000);
- condvar ping-pong between two threads (200 rounds, 2 s timeout each wait);
- throw/catch result on the main thread and on a worker thread;
- the `.init_array` value (`0x53433354`);
- how many guest imports were unresolved (trap stubs) and how many were
  actually called.

Verdict `PASS` needs every check. `INCONCLUSIVE` means every check passed but
some guest import was unresolved. `FAIL` is a real failure. The result block
is at the end of `/data/axiom/logs/S3.log`.

## CI

`.github/workflows/build.yml` has a dedicated `s3-tls` job (the Phase 0
`build` and `s1v-vulkan` jobs are untouched). It downloads the NDK, builds the
guest `.so`, prints its undefined-symbol list, builds the host with
OpenOrbis v0.5.4, and uploads artifact **`Axiom-S3`** with
`IV0000-AXIS00003_00-TLSANDCPP0000000.pkg`, `eboot.bin`, the guest `.so` and
`guest-undef.txt`.

## Local build (Linux, optional)

```bash
# toolchain (same as the Phase 0 build)
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
# NDK (r28c or any r2x with the CMake toolchain file)
export NDK=/path/to/android-ndk-r28c
cmake -S spikes/S3 -B build/s3-guest -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=x86_64 -DANDROID_PLATFORM=android-21 -DANDROID_STL=c++_static
cmake --build build/s3-guest
make -C spikes/S3 GUEST_SO="$PWD/build/s3-guest/libaxiom_s3_guest.so"
```

## Install and run on the console

See **HANDOFF.md -> "What the user must do next"** (kept current there; short
version: FTP the `.pkg` to `/data/pkg` in binary mode, install from GoldHEN's
menu, launch "Axiom S3 TLS C++ Probe", wait for it to exit by itself, then
fetch `/data/axiom/logs/S3.log` and paste back the `=== AXIOM RESULT: S3 ===`
block plus `last_step.txt` if it died).

## Do NOT continue past this spike

S3 is gating for Phase 1 (PROJECT_SPEC.md section 9): the loader design
depends on these results.
