# Phase 2 - Bionic compatibility shims

Status: **batches 1-2 implemented and console-verified** (2026-12-23; P1 run 4
leaves only the four weak dyninit names unresolved). Source of truth for the
shim architecture; the per-batch code lives in `src/shims/`.

## 1. Inputs and method

- Guest: `libroblox.so` from Roblox APK **2.750.2046** (x86_64 split),
  sha256 `606787840e852fcaf8d5707cb1c882246d66036a776ed616841c75f75233343d`.
- `readelf -Ws` on the real library: **594 unique undefined dynamic symbols**
  across 10 `DT_NEEDED` Android libraries (`libandroid, liblog, libOpenMAXAL,
  libmediandk, libGLESv2, libEGL, libOpenSLES, libdl, libm, libc`).
- The P1 console run (2026-12-23) already satisfied **85** of them with the
  probe's private shim table, leaving **509 unresolved**. That 509-name list is
  committed as `tests/p1_unresolved.txt` and is the input for the tables below.
- Weak undefined imports (bind to 0 per ELF): `ZSTD_trace_*`,
  `__cxa_thread_atexit_impl`, `__gcov_*`, `getentropy`, and
  `__start/__stop_ls_rbx_dyninit1/4`. The last four name sections that do not
  exist in this build; 0 is the correct value, not a shim.

The library's `.init_array` is 2,378 **zero** entries. Roblox's real
initialization is driven from its `ls_rbx_dyninit2/3/5/6` sections by its own
runtime, so "reach dyninit" is a runtime/JNI milestone, not something a symbol
table alone can force.

## 2. Categorization of the 509 unresolved imports

Counts are of the P1 list. The appendix has every name.

| Category | Count | ABI strategy |
| --- | ---: | --- |
| libc core (stdio, string, stdlib, time, locale/wchar, dirent, io/stat, signal, process) | 160 | mostly direct; stat/dirent/FILE/signal/flags need translation |
| GLES/EGL | 91 | stub now; Phase 3 (Vulkan/RADV) or EGL contingency |
| libm | 65 | direct (same x86_64 FP ABI); only `sincos*`/`finitef` wrapped |
| android media (`AMedia*`, `AImage*`, format keys) | 41 | format store real; codec/image deferred to Phase 5 |
| android framework (`AAsset*`, `AConfiguration*`, `ALooper*`, `ANativeWindow*`, `AHardwareBuffer*`) | 30 | assets/config/looper real; window/buffer Phase 3 |
| network/sockets | 29 | batch 2: sockaddr + constants translation |
| linux-specific (epoll/eventfd/timerfd/prctl/sched/process) | 24 | emulated on Orbis primitives; process creation refused |
| pthread/sem | 22 | Bionic-size opaque structs -> host side table |
| fortify (`__*_chk`) | 22 | wrappers with bounds checks |
| data symbols (`environ`, `optarg`, `tzname`, `in6addr_*`, ...) | 8 | exported storage |
| zstd/gcov | 6 | no-ops |
| libdl | 5 | registry-backed `dlopen/dlsym/dladdr` |
| dyninit (weak) | 4 | expected 0; no shim |
| android log | 2 | routed to the Axiom log sink |

## 3. Direct mapping vs ABI translation

**Identical ABI, mapped straight to the host** (no wrapper or a trivial one):
string/memory functions, the C math library (x86_64 SysV FP ABI), most of
stdlib's conversions and search/sort, time queries, wide-character conversion,
`opendir/closedir`, `poll`, `select`, `pipe`, `writev`, `_Exit`, `getpid`,
`getuid`, `getcwd`, `readlink`, `access`, `unlink`, `rmdir`, `mkdir`, `rename`,
`remove`, `utime(s)`, `realpath`, `msync`, `mlock`, `posix_fallocate`,
`inet_pton/ntop`, `if_nametoindex`, `gethostname`, `getopt_long`.

**Needs a translation shim** (guest and host disagree):

| Area | Guest (Bionic) | Host (Orbis) | Shim |
| --- | --- | --- | --- |
| errno | Linux numbers | FreeBSD/musl numbers | `errno_to_guest/host` table generated from names |
| `FILE*` | opaque 152-byte object; `__sF[3]`, `stdin` is a macro | different `FILE` | `file_to_host()` maps `__sF` offsets to host streams |
| `struct stat` | 144 bytes, x86_64 offsets | host layout | field-by-field conversion |
| `readdir` | `dirent` 280 bytes, name at 19 | host `dirent` | converted into a thread-local guest dirent |
| `struct statvfs` | 112 bytes | host layout | field conversion |
| `sigaction`/`sigset_t` | 32-byte action, 64-bit set, Linux signal numbers | host layout/numbers | action + mask + number translation |
| `open`/`fcntl` | Linux `O_*` / `F_*` values | FreeBSD/musl values | flag and command translation |
| `ioctl` | Linux request numbers | FreeBSD request numbers | known requests translated; rest deferred |
| clock ids | `CLOCK_MONOTONIC=1` | different | `clock_to_host()` |
| pthread mutex/cond/rwlock/attr | opaque Bionic sizes (40/48/56/56) | host objects | pointer-in-guest-struct side table + CAS |
| `sem_t` | 16 bytes | host `sem_t` | side table |
| `setjmp/longjmp` | 88-byte buffer | host buffer differs | own x86_64 save/restore in the guest buffer |
| `struct addrinfo` | canonname **before** addr | addr before canonname | full list conversion (done) |
| `sockaddr_in/in6/un` | no `sin_len` | FreeBSD has `sin_len` | conversion (done) |
| `struct epoll_event` | packed, 12 bytes | no epoll | repacked in the emulation |
| `struct sysinfo` | Linux layout, 112 bytes | no sysinfo | filled from `sysconf` |
| `struct uname` | 6 x 65 bytes | host layout | filled with a fixed Android identity |

`tools/gen_abi.py` derives the guest side from NDK headers and writes
`src/shims/bionic_abi_gen.h` (83 layout facts and 1,380 constants). Every
structure in `bionic_abi.h` has a `static_assert` against those facts, so a
header change fails the build instead of silently corrupting memory.

## 4. Batch plan

1. **Batch 1 - core (this change).** Framework (`shim.h`, registry, per-symbol
   trap thunks, errno), ABI generator/header, libc/libm/pthread/dl/fortify/
   time/locale/signal/data, Android log + property + configuration + assets +
   looper, media format store, GLES/EGL stubs, host test. **482/509 P1
   imports now resolve.**
2. **Batch 2 - network (done).** sockaddr_in/in6/unix conversion, socket
   option level/name translation, `sendmsg/recvmsg` + `mmsg`, `accept4`.
   Numeric `getaddrinfo/getnameinfo/gai_strerror` are implemented locally;
   DNS (`gethostbyname`, non-numeric getaddrinfo) is deferred to Phase 5
   because the Orbis resolver needs `sceNetGetDnsInfo`, which the OpenOrbis
   stubs do not provide. After it, the only unresolved names in the P1 list are
   the four weak dyninit symbols (expected 0).
3. **Batch 3 - dyninit bring-up.** Not a symbol batch: with the fake JavaVM/
   JNIEnv (Phase 4) call the engine entry points and log which of the newly
   bound imports actually execute. The trap thunks already name the caller.
4. **Batch 4 - platform surfaces.** `ANativeWindow`/`AHardwareBuffer` over the
   Vulkan swapchain (Phase 3), GLES/EGL contingency, `AMediaCodec`/
   `AImageReader` over Phase 5 audio/video.
5. **Batch 5 - ABI hardening.** terminal `termios`, `flock`, remaining ioctl
   requests, full `sysconf` selector table, `timerfd`, errno audit on console.

## 5. Batch 1 implementation map

- `src/shims/shim.h`, `internal.h` - public resolver API and shared helpers.
- `src/shims/shim_registry.cpp` - table aggregation, linear lookup, per-symbol
  x86_64 trap thunks that log the exact unresolved name.
- `src/shims/bionic_abi.h` + `bionic_abi_gen.h` - guest layouts/constants.
- `src/shims/bionic_abi.cpp` - errno, FILE, stat/dirent/sigaction/statvfs,
  clock/flag/socket constant translation, addrinfo conversion.
- `src/shims/libc_shims.cpp` - libc, fortify, data symbols.
- `src/shims/stdio_shims.cpp`, `pthread_shims.cpp`, `dl_shims.cpp`,
  `math_shims.cpp`, `android_shims.cpp`, `media_shims.cpp`,
  `gles_shims.cpp`, `linux_shims.cpp`, `net_shims.cpp`,
  `runtime_shims.cpp`, `setjmp_x86_64.cpp`.
- `tests/shims_host_test.cpp` - builds and runs every shim on the host,
  exercises the registry, translations, pthread/sem, eventfd/epoll, dlopen,
  and reports P1 coverage.
- Wiring: root `Makefile` compiles `src/**/*.cpp`; `spikes/P1` links the same
  shim objects and uses `axiom::shim::resolve_symbol`; CI runs the host test.

## 6. Honest limits

- The generated ABI header here came from the Bionic headers available on the
  development host at API 33, not from NDK r28c itself. Regenerate it in CI
  with `tools/gen_abi.py --ndk ...` before trusting a new NDK.
- errno translation assumes the host reports its own header's errno values;
  on Orbis the FreeBSD kernel numbers are handled by the same name-based table
  but this needs a console check.
- GLES/EGL and media codecs are stubs or deferred, by design; they are the
  later batches above. Socket address translation is implemented (batch 2)
  and console-verified (P1 run 4).
- `setjmp/longjmp` is x86_64-only; the host test takes the abort fallback.

## Appendix - the 509 P1 unresolved names by category

### libc core (160)

`remove`, `mkdir`, `rename`, `system`, `__assert`, `rand`, `feof`, `fseeko`, `ftello`, `fread`, `qsort`, `fseek`, `ftell`, `stat`, `utime`, `lstat`, `getenv`, `closedir`, `close`, `__open_2`, `open`, `read`, `write`, `getcwd`, `readlink`, `rmdir`, `unlink`, `opendir`, `readdir`, `access`, `fstat`, `ftruncate`, `fcntl`, `pread`, `pwrite`, `geteuid`, `fsync`, `getpid`, `utimes`, `time`, `strcspn`, `localtime`, `strspn`, `setvbuf`, `atoi`, `gmtime`, `strftime`, `wmemchr`, `ioctl`, `poll`, `strtoul`, `isspace`, `madvise`, `mlock`, `strtol`, `ferror`, `fgets`, `tolower`, `getentropy`, `gmtime_r`, `sscanf`, `fileno`, `sigaction`, `signal`, `tcgetattr`, `tcsetattr`, `lseek`, `memrchr`, `fdopen`, `strerror_r`, `select`, `strpbrk`, `realpath`, `strtoll`, `localtime_r`, `mktime`, `wcslen`, `sigfillset`, `__gnu_strerror_r`, `strcasecmp`, `strtof`, `strtoull`, `strtod`, `setjmp`, `longjmp`, `atof`, `bsearch`, `clock`, `wmemcmp`, `atoll`, `atol`, `localeconv`, `fscanf`, `raise`, `clearerr`, `strncasecmp`, `puts`, `difftime`, `getppid`, `srand`, `posix_fallocate`, `sigaltstack`, `getpagesize`, `getopt_long`, `getuid`, `uname`, `tzset`, `writev`, `sigemptyset`, `pread64`, `pipe`, `ldiv`, `_Exit`, `statvfs`, `mallinfo`, `msync`, `fgetc`, `ungetc`, `arc4random_buf`, `getc`, `ungetwc`, `getwc`, `fputwc`, `newlocale`, `uselocale`, `vsscanf`, `strftime_l`, `mbsrtowcs`, `freelocale`, `strcoll_l`, `strxfrm_l`, `wcscoll_l`, `wcsxfrm_l`, `iswlower_l`, `iswspace_l`, `iswprint_l`, `iswblank_l`, `iswcntrl_l`, `iswupper_l`, `iswalpha_l`, `iswdigit_l`, `iswpunct_l`, `iswxdigit_l`, `towupper_l`, `towlower_l`, `btowc`, `wctob`, `wcsnrtombs`, `wcrtomb`, `mbsnrtowcs`, `mbrtowc`, `mbtowc`, `__ctype_get_mb_cur_max`, `mbrlen`, `strtoll_l`, `strtoull_l`, `strtold_l`, `strncat`, `fchmod`, `fchown`

### fortify (_chk) (22)

`__memcpy_chk`, `__memset_chk`, `__strlen_chk`, `__strncpy_chk`, `__strncpy_chk2`, `__fread_chk`, `__fwrite_chk`, `__memmove_chk`, `__vsprintf_chk`, `__vsnprintf_chk`, `__strcpy_chk`, `__strcat_chk`, `__write_chk`, `__readlink_chk`, `__strchr_chk`, `__sendto_chk`, `__FD_SET_chk`, `__read_chk`, `__FD_ISSET_chk`, `__pread_chk`, `__FD_CLR_chk`, `__stack_chk_guard`

### libm (65)

`acos`, `acosf`, `asinf`, `tanf`, `atan2f`, `ldexp`, `nextafterf`, `nan`, `frexp`, `modf`, `atan`, `atan2`, `atanf`, `asin`, `cosh`, `sinh`, `tanh`, `tan`, `remquof`, `cbrtf`, `modff`, `scalbn`, `hypotf`, `coshf`, `sinhf`, `tanhf`, `erfcf`, `exp`, `pow`, `fmod`, `log`, `log2`, `log10`, `sin`, `cos`, `frexpf`, `remainderf`, `ldexpf`, `finitef`, `nextafter`, `erff`, `cbrt`, `ilogb`, `expm1`, `sinf`, `sincosf`, `exp2`, `sincos`, `llroundf`, `llroundl`, `exp2f`, `lroundf`, `log10f`, `llround`, `logf`, `powf`, `fmodf`, `log2f`, `expf`, `floorf`, `lround`, `roundl`, `cosf`, `ceilf`, `round`

### pthread/sem (22)

`pthread_create`, `pthread_attr_init`, `pthread_attr_setdetachstate`, `pthread_attr_setstacksize`, `pthread_attr_destroy`, `pthread_mutexattr_init`, `pthread_mutexattr_settype`, `pthread_mutexattr_destroy`, `sem_init`, `sem_destroy`, `sem_wait`, `sem_post`, `pthread_sigmask`, `pthread_getschedparam`, `pthread_attr_setschedparam`, `pthread_condattr_init`, `pthread_condattr_setclock`, `pthread_condattr_destroy`, `pthread_setschedparam`, `pthread_setname_np`, `pthread_getattr_np`, `pthread_attr_getstack`

### libdl (5)

`dladdr`, `dlerror`, `dlopen`, `dlsym`, `dlclose`

### android framework (NDK) (30)

`ALooper_acquire`, `ANativeWindow_release`, `AConfiguration_getScreenSize`, `AAssetManager_fromJava`, `AConfiguration_fromAssetManager`, `ALooper_prepare`, `AAssetManager_open`, `AAsset_getBuffer`, `ALooper_removeFd`, `ANativeWindow_acquire`, `ANativeWindow_getHeight`, `AConfiguration_getLanguage`, `ANativeWindow_fromSurface`, `AConfiguration_delete`, `ANativeWindow_getWidth`, `AConfiguration_getScreenWidthDp`, `AHardwareBuffer_release`, `AAsset_getLength`, `AAsset_close`, `ALooper_forThread`, `AConfiguration_getScreenHeightDp`, `ALooper_release`, `AConfiguration_getCountry`, `AAsset_openFileDescriptor`, `AHardwareBuffer_acquire`, `ALooper_addFd`, `AConfiguration_getNavHidden`, `ALooper_pollOnce`, `ALooper_wake`, `AConfiguration_new`

### android media (NDK) (41)

`AImage_getTimestamp`, `AImageReader_newWithUsage`, `AMediaFormat_setInt32`, `AMediaCodec_createEncoderByType`, `AMediaFormat_getBuffer`, `AMediaCodec_createCodecByName`, `AMediaCodec_getInputBuffer`, `AMediaCodec_getOutputFormat`, `AMediaCodec_dequeueOutputBuffer`, `AMediaCodec_configure`, `AMediaFormat_setString`, `AMediaFormat_getInt32`, `AImage_delete`, `AMediaCodec_dequeueInputBuffer`, `AImage_getHardwareBuffer`, `AMediaCodec_start`, `AMediaCodec_getOutputBuffer`, `AMediaCodec_releaseOutputBuffer`, `AMediaFormat_setBuffer`, `AMediaFormat_setFloat`, `AImageReader_acquireNextImage`, `AMediaFormat_toString`, `AMediaFormat_new`, `AMediaCodec_flush`, `AMediaCodec_createDecoderByType`, `AMediaCodec_queueInputBuffer`, `AImageReader_getWindow`, `AMediaCodec_stop`, `AMediaCodec_delete`, `AMediaFormat_delete`, `AMEDIAFORMAT_KEY_I_FRAME_INTERVAL`, `AMEDIAFORMAT_KEY_HEIGHT`, `AMEDIAFORMAT_KEY_BIT_RATE`, `AMEDIAFORMAT_KEY_SAMPLE_RATE`, `AMEDIAFORMAT_KEY_COLOR_FORMAT`, `AMEDIAFORMAT_KEY_STRIDE`, `AMEDIAFORMAT_KEY_CHANNEL_COUNT`, `AMEDIAFORMAT_KEY_FRAME_RATE`, `AMEDIAFORMAT_KEY_MIME`, `AImageReader_delete`, `AMEDIAFORMAT_KEY_WIDTH`

### android log (2)

`__android_log_assert`, `__android_log_buf_write`

### GLES/EGL (91)

`glBindRenderbuffer`, `glTexParameteri`, `glVertexAttribPointer`, `glDrawArrays`, `glRenderbufferStorage`, `glBindFramebuffer`, `glBufferData`, `glLinkProgram`, `glBlendFuncSeparate`, `glClearDepthf`, `glGetActiveUniform`, `glGetShaderiv`, `glClearStencil`, `glFramebufferTexture2D`, `glGenFramebuffers`, `glGetIntegerv`, `glViewport`, `glDeleteProgram`, `glDisableVertexAttribArray`, `glAttachShader`, `glEnableVertexAttribArray`, `glGetError`, `glShaderSource`, `glCopyTexSubImage2D`, `glBindTexture`, `glUniform1i`, `glCompressedTexImage2D`, `glEnable`, `glGetString`, `glCreateProgram`, `glBindBuffer`, `glColorMask`, `glGenerateMipmap`, `glBufferSubData`, `glCompileShader`, `glScissor`, `glGenRenderbuffers`, `glTexImage2D`, `glDeleteFramebuffers`, `glBindAttribLocation`, `glTexParameterfv`, `glActiveTexture`, `glGenBuffers`, `glGetProgramiv`, `glGetUniformLocation`, `glTexSubImage2D`, `glCreateShader`, `glDeleteTextures`, `glReleaseShaderCompiler`, `glGenTextures`, `glBlendFunc`, `glDepthFunc`, `glDrawElements`, `glReadPixels`, `glDeleteShader`, `glCompressedTexSubImage2D`, `glDepthMask`, `glDeleteBuffers`, `glDisable`, `glPixelStorei`, `glStencilFunc`, `glUseProgram`, `glDeleteRenderbuffers`, `glStencilMask`, `glCheckFramebufferStatus`, `glPolygonOffset`, `glClearColor`, `glTexParameterf`, `glClear`, `glCullFace`, `glFramebufferRenderbuffer`, `glStencilOp`, `eglCreateContext`, `eglDestroyContext`, `eglGetProcAddress`, `eglCreateWindowSurface`, `eglGetConfigAttrib`, `eglSwapBuffers`, `eglDestroySurface`, `eglGetDisplay`, `eglGetError`, `eglChooseConfig`, `eglQuerySurface`, `eglGetCurrentContext`, `eglCreatePbufferSurface`, `eglMakeCurrent`, `eglTerminate`, `eglInitialize`, `eglSwapInterval`, `glGetProgramInfoLog`, `glGetShaderInfoLog`

### network/sockets (29)

`gethostbyname`, `getsockname`, `getsockopt`, `setsockopt`, `freeaddrinfo`, `gai_strerror`, `getaddrinfo`, `getnameinfo`, `accept`, `bind`, `connect`, `listen`, `socket`, `shutdown`, `__cmsg_nxthdr`, `getpeername`, `recvfrom`, `recvmmsg`, `sendmmsg`, `sendto`, `socketpair`, `inet_pton`, `inet_ntop`, `accept4`, `if_nametoindex`, `sendmsg`, `recvmsg`, `gethostname`, `if_indextoname`

### linux-specific (24)

`setpriority`, `eventfd`, `prctl`, `epoll_create1`, `epoll_ctl`, `epoll_wait`, `timerfd_create`, `timerfd_settime`, `gettid`, `sched_get_priority_max`, `sched_setscheduler`, `fork`, `waitpid`, `execv`, `execve`, `sched_getscheduler`, `sched_getparam`, `getpriority`, `ptrace`, `sched_get_priority_min`, `epoll_create`, `sched_getcpu`, `sysinfo`, `mremap`

### data symbols (8)

`in6addr_any`, `optarg`, `optind`, `tzname`, `daylight`, `timezone`, `environ`, `in6addr_loopback`

### zstd/gcov (6)

`ZSTD_trace_compress_end`, `ZSTD_trace_compress_begin`, `ZSTD_trace_decompress_begin`, `ZSTD_trace_decompress_end`, `__gcov_dump`, `__gcov_flush`

### dyninit (weak, expected 0) (4)

`__start_ls_rbx_dyninit1`, `__stop_ls_rbx_dyninit1`, `__start_ls_rbx_dyninit4`, `__stop_ls_rbx_dyninit4`

