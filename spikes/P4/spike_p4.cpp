// Axiom P4 - Phase 4 Step 4 bring-up (TITLE_ID AXIS00005).
//
// Loads /data/axiom/lib/libroblox.so through the Phase 1 loader, installs the
// fatal-signal guard (AVX2 gate: a SIGILL is logged with library + offset),
// audits the real CPU features, then runs Roblox's startup under the fake
// JavaVM/JNIEnv in src/android/fake_jni.cpp:
//
//   constructors -> JNI_OnLoad -> NativeSettingsInterface setters ->
//   MainGameActivity natives -> GameActivity.initializeNativeCode ->
//   onStart/onResume/surface/focus -> InitParams -> NativeGLInterface boot.
//
// Every constructor and native call is logged BEFORE it runs. The order below
// is taken from ProsperoBlox's gameactivity_host.c (docs/PRIOR-ART.md), not
// guessed from Cordial logs; it is marked unverified against our exact build
// until the console run shows which call the engine actually wants next.
//
// Everything is logged to /data/axiom/logs/P4.log (the signal handler writes
// to the same file). The probe waits a bounded time and exits cleanly.

#define AXIOM_LOG_MAX_LINES 20000

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <elf.h>

#include "asset_layout.h"
#include "axiom_log.h"
#include "cpu_features.h"
#include "fake_jni.h"
#include "loader.h"
#include "shim.h"
#include "signal_guard.h"

static const char *LIBDIR = "/data/axiom/lib";
static const char *ASSETROOT = "/data/axiom/assets";
static const char *FILESDIR = "/data/axiom/files";
static const char *CACHEDIR = "/data/axiom/cache";

// ---------------------------------------------------------------------------
// Modules
// ---------------------------------------------------------------------------
static axiom::Module *g_loaded[32];
static char g_loaded_names[32][128];
static size_t g_loaded_count = 0;
static char g_loading[8][128];
static size_t g_loading_count = 0;

static bool file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool already_loaded(const char *name)
{
    for (size_t i = 0; i < g_loaded_count; ++i)
        if (strcmp(g_loaded_names[i], name) == 0) return true;
    return false;
}

static bool is_loading(const char *name)
{
    for (size_t i = 0; i < g_loading_count; ++i)
        if (strcmp(g_loading[i], name) == 0) return true;
    return false;
}

static bool read_file(const char *path, unsigned char **out, size_t *out_size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        axiom_log("P4 could not open %s errno=%d (%s)", path, errno, strerror(errno));
        return false;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return false; }
    unsigned char *buf = (unsigned char *)malloc((size_t)n);
    if (!buf) { fclose(f); return false; }
    size_t r = fread(buf, 1, (size_t)n, f);
    fclose(f);
    if (r != (size_t)n) { free(buf); return false; }
    *out = buf;
    *out_size = (size_t)n;
    return true;
}

extern "C" {
extern char __text_start[];
extern char __eh_frame_end[];
}

// The P4 executable itself (not a guest .so) was not in the module table, so
// run 10's fault at 0x42996c logged module=unknown even though it was inside
// this binary. Cover text/rodata from the linker script's start/end symbols.
static void register_main_signal_range()
{
    uintptr_t base = (uintptr_t)__text_start;
    uintptr_t end = (uintptr_t)__eh_frame_end;
    if (!base || end <= base) return;
    axiom::signal_guard_add_module(base, end, "spike_p4.elf");
    axiom_log("P4 signal range spike_p4.elf: %p..%p", (void *)base, (void *)end);
}

static void register_signal_range(axiom::Module *m, const char *name)
{
    const Elf64_Phdr *ph = nullptr;
    uint16_t phnum = 0;
    uintptr_t base = 0;
    size_t tls_modid = 0;
    void *tls_data = nullptr;
    if (!axiom::module_phdr(m, &ph, &phnum, &base, &tls_modid, &tls_data)) return;
    uintptr_t end = base;
    for (uint16_t i = 0; i < phnum; ++i) {
        if (ph[i].p_type != PT_LOAD) continue;
        uintptr_t e = base + (uintptr_t)ph[i].p_vaddr + (uintptr_t)ph[i].p_memsz;
        if (e > end) end = e;
    }
    axiom::signal_guard_add_module(base, end, name);
    axiom_log("P4 signal range %s: %p..%p", name, (void *)base, (void *)end);
}

static axiom::Module *load_one(const char *path, const char *soname);

static bool needed_resolver(const char *soname, void *user)
{
    (void)user;
    if (already_loaded(soname) || is_loading(soname)) return true;
    char path[320];
    snprintf(path, sizeof(path), "%s/%s", LIBDIR, soname);
    if (file_exists(path)) {
        axiom_log("P4 NEEDED %s -> %s (loading)", soname, path);
        return load_one(path, soname) != nullptr;
    }
    if (axiom::shim::provides_soname(soname)) {
        axiom_log("P4 NEEDED %s -> built-in Bionic shim", soname);
        return true;
    }
    axiom_log("P4 NEEDED %s -> MISSING (no file, no shim)", soname);
    return false;
}

static void loader_log(const char *line, void *user)
{
    (void)user;
    axiom_log("%s", line);
}

static axiom::Module *load_one(const char *path, const char *soname)
{
    for (size_t i = 0; i < g_loaded_count; ++i)
        if (strcmp(g_loaded_names[i], soname) == 0) return g_loaded[i];

    unsigned char *data = nullptr;
    size_t size = 0;
    if (!read_file(path, &data, &size)) return nullptr;
    axiom_log("P4 loading %s (%zu bytes)", path, size);

    if (g_loading_count < sizeof(g_loading) / sizeof(g_loading[0]))
        snprintf(g_loading[g_loading_count++], sizeof(g_loading[0]), "%s", soname);

    axiom::LoadOptions opts;
    opts.name = soname;
    opts.resolve_symbol = axiom::shim::resolve_symbol;
    opts.resolve_needed = needed_resolver;
    opts.log = loader_log;
    opts.run_initializers = false;
    opts.protect_relro = false;
    opts.trace_relocations = access("/data/axiom/trace_relocs", F_OK) == 0;

    axiom::Module *m = axiom::load_module(data, size, opts);
    free(data);
    if (g_loading_count) --g_loading_count;

    if (!m) {
        axiom_log("P4 FAILED to load %s", soname);
        return nullptr;
    }
    if (g_loaded_count < sizeof(g_loaded) / sizeof(g_loaded[0])) {
        g_loaded[g_loaded_count] = m;
        snprintf(g_loaded_names[g_loaded_count], sizeof(g_loaded_names[0]), "%s", soname);
        ++g_loaded_count;
        register_signal_range(m, soname);
    }
    return m;
}

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
// Heartbeat on its own descriptor and file: if the process is killed or exits,
// the heartbeat simply stops; if it hangs, the lines keep coming. That tells a
// hang apart from an exit even when nothing else is logged. It also re-checks
// every second that the signal guard still owns its handlers (guest code may
// replace them).
static volatile sig_atomic_t g_hb_stop = 0;
static int g_hb_fd = -1;
static char g_hb_step[160] = "start";
static struct timespec g_hb_step_at;
static pthread_mutex_t g_hb_lock = PTHREAD_MUTEX_INITIALIZER;

// OpenOrbis musl's <time.h> defines Linux clock ids (CLOCK_MONOTONIC=1), but
// the Orbis libkernel ABI uses FreeBSD-style ids (CLOCK_MONOTONIC=4; id 1 is
// process virtual/CPU time). P4 run 5 asked for clock 1 while constructor 2
// was blocked, so tv_sec stayed 0 and the heartbeat printed stuck=0s.
static clockid_t monotonic_clock_id()
{
#if defined(AXIOM_ORBIS)
    return (clockid_t)4;
#else
    return CLOCK_MONOTONIC;
#endif
}
static pthread_t g_hb_thread;

// Orbis libkernel uses FreeBSD signal numbers (SIGBUS=10, SIGUSR1=30), while
// OpenOrbis v0.5.4's musl headers carry Linux numbers (SIGBUS=7, SIGUSR1=10).
// Keep the P4 reads and watchdog sends in the libkernel's ABI.
#if defined(AXIOM_ORBIS)
static const int kGuardSignals[5] = {4, 11, 10, 8, 6};
static const int kSamplerSignal = 30;
#else
static const int kGuardSignals[5] = {SIGILL, SIGSEGV, SIGBUS, SIGFPE, SIGABRT};
static const int kSamplerSignal = SIGUSR1;
#endif
static const char *const kGuardNames[5] = {"SIGILL", "SIGSEGV", "SIGBUS",
                                          "SIGFPE", "SIGABRT"};

static int guard_owned_count()
{
    int n = 0;
    for (int i = 0; i < 5; ++i)
        if (axiom::signal_guard_owns(kGuardSignals[i])) ++n;
    return n;
}

static void hb_step(const char *s)
{
    pthread_mutex_lock(&g_hb_lock);
    snprintf(g_hb_step, sizeof(g_hb_step), "%s", s);
    g_hb_step_at.tv_sec = 0;
    g_hb_step_at.tv_nsec = 0;
    if (clock_gettime(monotonic_clock_id(), &g_hb_step_at) != 0) {
        g_hb_step_at.tv_sec = 0;
        g_hb_step_at.tv_nsec = 0;
    }
    pthread_mutex_unlock(&g_hb_lock);
}

static void *heartbeat_main(void *)
{
    axiom::ThreadAltStackStatus alt;
    axiom::signal_guard_ensure_thread_altstack(&alt);
    for (int t = 1; !g_hb_stop; ++t) {
        for (int k = 0; k < 10 && !g_hb_stop; ++k) usleep(100000);
        if (g_hb_stop) break;
        char step[160];
        struct timespec at;
        pthread_mutex_lock(&g_hb_lock);
        snprintf(step, sizeof(step), "%s", g_hb_step);
        at = g_hb_step_at;
        pthread_mutex_unlock(&g_hb_lock);
        struct timespec now = {0, 0};
        if (clock_gettime(monotonic_clock_id(), &now) != 0) {
            now.tv_sec = 0;
            now.tv_nsec = 0;
        }
        long stuck = (at.tv_sec && now.tv_sec) ? (long)(now.tv_sec - at.tv_sec) : 0;
        if (stuck < 0) stuck = 0;
        char line[400];
        int n = snprintf(line, sizeof(line),
                         "HB %d s alive step=%s stuck=%lds guard=%d/5 samples=%d\n",
                         t, step, stuck, guard_owned_count(),
                         axiom::signal_guard_sample_count());
        if (g_hb_fd >= 0 && n > 0) {
            ssize_t w = write(g_hb_fd, line, (size_t)n);
            (void)w;
            fsync(g_hb_fd);
        }
    }
    return NULL;
}

static void heartbeat_start()
{
    g_hb_fd = open("/data/axiom/logs/P4.heartbeat",
                   O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (pthread_create(&g_hb_thread, NULL, heartbeat_main, NULL) != 0) {
        axiom_log("P4 heartbeat: pthread_create failed - no hang/exit marker");
        g_hb_fd = -1;
        return;
    }
    axiom_log("P4 heartbeat: started (P4.heartbeat, 1 line/s)");
}

static void heartbeat_stop()
{
    g_hb_stop = 1;
    if (g_hb_fd >= 0) {
        pthread_join(g_hb_thread, NULL);
        const char *end = "HB stopped: end of main reached\n";
        ssize_t w = write(g_hb_fd, end, strlen(end));
        (void)w;
        fsync(g_hb_fd);
        close(g_hb_fd);
        g_hb_fd = -1;
    }
}

// Watchdog sampler: while the main thread is stuck (a constructor that never
// returns), a heartbeat alone only says "still stuck". Every 5 s this sends
// SIGUSR1 to the main thread; the guard's sampler handler logs RIP/RSP/RBP, a
// 10-frame rbp walk (each return address as module+offset) and the module +
// offset of the sampled rip with write(2).
static volatile sig_atomic_t g_wd_stop = 0;
static pthread_t g_wd_thread;
static bool g_wd_started = false;
static pthread_t g_wd_target;

static void *watchdog_main(void *)
{
    axiom::ThreadAltStackStatus alt;
    axiom::signal_guard_ensure_thread_altstack(&alt);
    while (!g_wd_stop) {
        for (int k = 0; k < 50 && !g_wd_stop; ++k) usleep(100000);
        if (g_wd_stop) break;
        if (!axiom::signal_guard_sampler_owns()) {
            axiom::signal_guard_note("watchdog: SIGUSR1 sampler was replaced - stopping");
            break;
        }
        pthread_kill(g_wd_target, kSamplerSignal);
    }
    return NULL;
}

static void watchdog_start(pthread_t target)
{
    g_wd_target = target;
    if (!axiom::signal_guard_install_sampler()) {
        axiom_log("P4 watchdog: SIGUSR1 sampler NOT installed - a hang cannot be localized");
        return;
    }
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 256 * 1024);
    if (pthread_create(&g_wd_thread, &a, watchdog_main, NULL) != 0) {
        axiom_log("P4 watchdog: pthread_create failed - no RIP samples");
    } else {
        g_wd_started = true;
        axiom_log("P4 watchdog: every 5 s sends SIGUSR1 to the main thread "
                  "(handler logs RIP/RSP/RBP, a 10-frame rbp walk + module offset)");
    }
    pthread_attr_destroy(&a);
}

static void watchdog_stop()
{
    g_wd_stop = 1;
    if (g_wd_started) {
        pthread_join(g_wd_thread, NULL);
        g_wd_started = false;
    }
}

static void log_stack_limits()
{
    struct rlimit rl;
    if (getrlimit(RLIMIT_STACK, &rl) == 0)
        axiom_log("P4 stack: main thread RLIMIT_STACK soft=%llu hard=%llu",
                  (unsigned long long)rl.rlim_cur, (unsigned long long)rl.rlim_max);
    else
        axiom_log("P4 stack: getrlimit(RLIMIT_STACK) failed errno=%d", errno);
    axiom_log("P4 stack: guest threads created through the shim default to 1 MiB "
              "unless the guest sets an attr (Orbis's own default is 64 KiB); "
              "each thread's real size is in thread start: stack=... size=...");
}

#define NOTE(...) do { \
    char _b[180]; \
    snprintf(_b, sizeof(_b), __VA_ARGS__); \
    hb_step(_b); \
    axiom::signal_guard_note(_b); \
    axiom_log_step(_b); \
} while (0)

static void init_observer(axiom::Module *m, size_t index, size_t count, void *fn,
                          void *user)
{
    (void)user;
    if (!fn) {
        // After the loader fix this cannot happen; failures stay visible.
        NOTE("ctor %s %zu/%zu FAILED (null slot)", axiom::module_name(m),
             index + 1, count);
        return;
    }
    uintptr_t base = axiom::module_base(m);
    char b[180];
    snprintf(b, sizeof(b), "ctor %s %zu/%zu fn=%p %s+0x%llx",
             axiom::module_name(m), index + 1, count, fn,
             axiom::module_name(m),
             (unsigned long long)((uintptr_t)fn - base));
    // Constructors are proven; do not emit one console log line each.  Keep
    // the crash breadcrumb, heartbeat step and signal ring on the current one.
    hb_step(b);
    axiom::signal_guard_note(b);
    axiom_log_breadcrumb(b);
}

static void *exported(axiom::Module *m, const char *name)
{
    void *p = axiom::find_symbol(m, name);
    if (!p) axiom_log("P4: export %s MISSING", name);
    return p;
}

static jstring jstr(const char *s)
{
    return (jstring)axiom::jni::new_string(s);
}

static jobject jobj(const char *cls)
{
    return axiom::jni::new_object(cls);
}

// The guest registers process-wide C++ destructors through __cxa_atexit,
// which the runtime shim forwards to the host exit handler.  On an early
// startup failure (run 22: nativeInitClientSettings -> 1), those destructors
// run for partially initialized singleton state and libroblox crashes at
// libroblox.so+0x2053bb3 (null vtable call at +0xb0).  The probe has already
// flushed and closed its result log, so exit directly without invoking guest
// atexit/destructor handlers.
static void finish_probe(void) __attribute__((noreturn));
static void finish_probe(void)
{
    axiom_log_shutdown();
    _exit(0);
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(void)
{
    axiom_log_init("P4");

    // nativeSetAssetPath expects <assets>/content: the engine logs it, takes
    // its parent and resolves the sibling <assets>/android folder from that
    // parent. AAssetManager's root is <assets> (guest names are "content/...").
    axiom::AssetPaths assets;
    axiom::derive_asset_paths(&assets, ASSETROOT);
    axiom_log("P4 asset root=%s content=%s android=%s",
              assets.root, assets.content, assets.android_dir);
    {
        const char *missing[2] = { nullptr, nullptr };
        int n = axiom::missing_asset_dirs(assets, missing, 2);
        if (n == 0) {
            axiom_log("P4 required asset folders: content and android present");
        } else {
            for (int i = 0; i < n && i < 2; ++i)
                axiom_log("P4 required asset folder MISSING: %s "
                          "(upload the extracted APK assets; not creating it)",
                          missing[i]);
        }
    }

    axiom::shim::set_logger([](const char *line) { axiom_log("%s", line); });
    axiom::shim::set_asset_directory(assets.root);
    axiom::shim::thread_init();
    heartbeat_start();

    mkdir(FILESDIR, 0777);
    mkdir(CACHEDIR, 0777);
    {
        // The APK Java/Kotlin startup copies assets/ssl/cacert.pem to
        // <filesDir>/exe/ssl/cacert.pem; the native engine passes that path to
        // CURLOPT_CAINFO.  Axiom does not run ART/Kotlin, so mirror that copy
        // here before the engine initializes HTTP/TLS.
        char ca_src[512], ca_dst[512], ca_err[1024];
        if (axiom::install_ca_bundle(assets.root, FILESDIR,
                                     ca_src, sizeof(ca_src),
                                     ca_dst, sizeof(ca_dst),
                                     ca_err, sizeof(ca_err))) {
            axiom_log("P4 TLS CA bundle: installed %s -> %s", ca_src, ca_dst);
        } else {
            axiom_log("P4 TLS CA bundle: NOT installed (%s); source=%s dest=%s",
                      ca_err, ca_src, ca_dst);
            if (axiom::ca_error_is_permission_denied(ca_err)) {
                char fix[640];
                axiom::format_ca_fix_command(ca_src, fix, sizeof(fix));
                axiom_log("P4 CA PERMISSION FIX (one-time console command): %s",
                          fix);
            }
        }
    }
    {
        time_t now = time(nullptr);
        char utc[32] = "unknown";
        struct tm tmv;
        if (now != (time_t)-1 && gmtime_r(&now, &tmv))
            strftime(utc, sizeof(utc), "%Y-%m-%dT%H:%M:%SZ", &tmv);
        struct timespec mono;
        if (clock_gettime(CLOCK_MONOTONIC, &mono) == 0)
            axiom_log("P4 time: epoch=%lld utc=%s monotonic=%lld.%09ld",
                      (long long)now, utc, (long long)mono.tv_sec,
                      (long)mono.tv_nsec);
        else
            axiom_log("P4 time: epoch=%lld utc=%s monotonic=unavailable",
                      (long long)now, utc);
    }

    log_stack_limits();
    register_main_signal_range();
    {
        axiom::GuardStatus gs;
        axiom::signal_guard_install("/data/axiom/logs/P4.log", "P4", &gs);
        if (gs.altstack_ok)
            axiom_log("P4 signal guard: alternate stack=ok");
        else
            axiom_log("P4 signal guard: alternate stack=FAILED (sigaltstack errno=%d %s)",
                      gs.altstack_errno, strerror(gs.altstack_errno));
        for (int i = 0; i < gs.count; ++i)
            axiom_log("P4 signal guard %s: sigaction rc=%d handler_ours=%s",
                      kGuardNames[i], gs.install_rc[i],
                      gs.handler_ours[i] ? "yes" : "NO");
        if (file_exists("/data/axiom/signal_selftest")) {
            bool entered = axiom::signal_guard_selftest();
            axiom_log("P4 signal self-test: %s", entered
                          ? "SIGSEGV delivered to the guard and returned"
                          : "NOT delivered (handler missing or not ours)");
        } else {
            axiom_log("P4 signal self-test: off (create /data/axiom/signal_selftest "
                      "to raise one recoverable SIGSEGV)");
        }
    }
    watchdog_start(pthread_self());

    axiom::jni::set_logger([](const char *line) { axiom_log("%s", line); });
    axiom::jni::init();
    axiom::jni::set_asset_directory(assets.root);

    axiom_log("P4 Roblox JNI bring-up - APK 2.750.2046 x86_64 split");
    axiom_log("P4 JNI tables complete: %s", axiom::jni::table_complete() ? "yes" : "NO");

    NOTE("step 0: CPU audit");
    axiom::cpu_features_log([](const char *line) { axiom_log("%s", line); });
    axiom::cpu_features_log_kernel_view([](const char *line) { axiom_log("%s", line); });
    if (!axiom::cpu_avx2_usable())
        axiom_log("P4 AVX2 gate: AVX2 is absent - any AVX2 instruction in the engine "
                  "will SIGILL and the guard will name library+offset");

    NOTE("step 1: load libroblox.so");
    char path[320];
    snprintf(path, sizeof(path), "%s/libroblox.so", LIBDIR);
    if (!file_exists(path)) {
        axiom_log("P4 FATAL: %s is missing - upload the APK libraries first", path);
        axiom_log_result("FAIL", "libroblox.so not found", nullptr);
        finish_probe();
    }
    axiom::Module *rbx = load_one(path, "libroblox.so");
    if (!rbx) {
        axiom_log_result("FAIL", "libroblox.so did not load", nullptr);
        finish_probe();
    }
    axiom_log("P4 loaded modules=%zu unresolved_names=%zu", g_loaded_count,
              axiom::shim::unresolved_count());

    // Step 1b: complete the guest allocator's one-time bootstrap BEFORE any
    // constructor runs.
    //
    // On Android, malloc has already been called many times by the time
    // .init_array constructors execute, so libroblox.so's own jemalloc
    // finishes malloc_init_hard outside every static-init chain. Axiom let
    // the bootstrap start inside constructor 2 (its libc++ exit-registry
    // allocation was the first je_malloc) and run 5 showed that path
    // deadlocking: the sampled main thread sat in the init's loser-wait spin
    // loop at libroblox.so+0x2c826b3 with the guard word at
    // libroblox.so+0x7467700 stuck at 1, because a nested allocation made
    // while the helpers (libroblox.so+0x2c8c7e0/0x2c8cae0/0x2c8cce0) ran
    // could not be served by the bootstrap path. Running one balanced
    // calloc/free pair here starts and finishes the bootstrap with nothing
    // else in flight; the shims it touches (pthread keys, pthread_atfork,
    // __register_atfork) are now allocation-free answers as well
    // (ProsperoBlox cross-check: its shims keep every init-time dependency
    // allocation-free, and its own pthread key table exists precisely
    // because the Orbis pthread-specific storage cannot serve guest code).
    // If the bootstrap still hangs, the watchdog now samples it with a
    // minimal stack and the rbp frame walk names the exact frames.
    NOTE("step 1b: guest allocator prewarm");
    {
        typedef void *(*alloc_fn)(size_t);
        typedef void *(*calloc_fn)(size_t, size_t);
        typedef void (*free_fn)(void *);
        typedef void *(*memalign_fn)(size_t, size_t);
        typedef size_t (*usable_fn)(void *);
        alloc_fn m1 = (alloc_fn)axiom::find_symbol(rbx, "malloc");
        calloc_fn mc = (calloc_fn)axiom::find_symbol(rbx, "calloc");
        free_fn mf = (free_fn)axiom::find_symbol(rbx, "free");
        alloc_fn mr = (alloc_fn)axiom::find_symbol(rbx, "realloc");
        memalign_fn mm = (memalign_fn)axiom::find_symbol(rbx, "posix_memalign");
        memalign_fn ma = (memalign_fn)axiom::find_symbol(rbx, "memalign");
        usable_fn mu = (usable_fn)axiom::find_symbol(rbx, "malloc_usable_size");
        axiom_log("P4 allocator exports: malloc=%d calloc=%d realloc=%d free=%d "
                  "posix_memalign=%d memalign=%d malloc_usable_size=%d",
                  m1 ? 1 : 0, mc ? 1 : 0, mr ? 1 : 0, mf ? 1 : 0, mm ? 1 : 0,
                  ma ? 1 : 0, mu ? 1 : 0);
        if (mc && mf) {
            void *p = mc(1, 16);
            if (p) {
                if (mu) axiom_log("P4 allocator prewarm: calloc(1,16)=%p usable=%zu",
                                  p, mu(p));
                mf(p);
                axiom_log("P4 allocator prewarm: guest allocator bootstrap "
                          "completed before the constructors");
            } else {
                axiom_log("P4 allocator prewarm: guest calloc(1,16) returned NULL");
            }
        } else {
            axiom_log("P4 allocator prewarm: skipped (%s)",
                      mc ? "free export missing" : "calloc export missing");
        }
    }

    NOTE("step 2: run all constructors");
    for (size_t i = 0; i < g_loaded_count; ++i) {
        axiom_log("P4 initializers start %s", g_loaded_names[i]);
        axiom::InitStats st = {0, 0, 0};
        bool ran = axiom::run_initializers(g_loaded[i], init_observer, nullptr,
                                           &st);
        axiom_log("P4 initializers %s: entries=%zu called=%zu skipped=%zu",
                  g_loaded_names[i], st.entries, st.called, st.skipped);
        if (!ran || st.skipped != 0)
            axiom_log("P4 initializers %s FAILED: ran=%d skipped=%zu",
                      g_loaded_names[i], ran ? 1 : 0, st.skipped);
        axiom::protect_relro(g_loaded[i]);
    }

    JNIEnv *env = axiom::jni::env();
    JavaVM *vm = axiom::jni::vm();

    NOTE("step 3: JNI_OnLoad");
    {
        typedef jint (*onload_fn)(JavaVM *, void *);
        onload_fn on = (onload_fn)exported(rbx, "JNI_OnLoad");
        if (on) {
            uintptr_t base = axiom::module_base(rbx);
            NOTE("entering JNI_OnLoad fn=%p libroblox.so+0x%llx", (void *)on,
                 (unsigned long long)((uintptr_t)on - base));
            jint v = on(vm, nullptr);
            NOTE("returned from JNI_OnLoad");
            axiom_log("P4 JNI_OnLoad -> 0x%x", (unsigned)v);
            axiom_log("P4 signal guard after JNI_OnLoad: owns %d/5",
                      guard_owned_count());
        }
    }
    axiom::jni::dump_natives();

    jobject settings = (jobject)axiom::jni::find_class("com/roblox/engine/jni/NativeSettingsInterface");
    jobject gl_cls = (jobject)axiom::jni::find_class("com/roblox/engine/jni/NativeGLInterface");
    jobject input_cls = (jobject)axiom::jni::find_class("com/roblox/engine/jni/NativeInputInterface");
    jobject activity = jobj("com/roblox/client/startup/MainGameActivity");
    jobject asset_mgr = jobj("android/content/res/AssetManager");
    jobject config = jobj("android/content/res/Configuration");
    jobject surface = jobj("android/view/Surface");

    NOTE("step 4: NativeSettingsInterface setters");
    {
        typedef void (*s1_fn)(JNIEnv *, jobject, jstring);
        typedef void (*s2_fn)(JNIEnv *, jobject, jstring, jstring);
        typedef void (*s0_fn)(JNIEnv *, jobject);
        typedef void (*sl_fn)(JNIEnv *, jobject, jstring, jlong);
        typedef void (*obj_fn)(JNIEnv *, jobject, jobject);

        s1_fn s1;
        s2_fn s2;
        s0_fn s0;
        sl_fn sl;
        obj_fn obj;

        if ((s1 = (s1_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeSetExceptionReasonFilename")))
            { NOTE("call nativeSetExceptionReasonFilename"); s1(env, settings, jstr("exception_reason.txt")); }
        if ((s2 = (s2_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeSetBaseUrl")))
            { NOTE("call nativeSetBaseUrl"); s2(env, settings, jstr("https://www.roblox.com"), jstr("https://api.roblox.com")); }
        if ((s1 = (s1_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeSetRobloxChannel")))
            { NOTE("call nativeSetRobloxChannel"); s1(env, settings, jstr("")); }
        if ((s1 = (s1_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeOverrideChannelPlatformName")))
            { NOTE("call nativeOverrideChannelPlatformName"); s1(env, settings, jstr("GoogleAndroidApp")); }
        if ((s1 = (s1_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeSetCacheDirectory")))
            { NOTE("call nativeSetCacheDirectory"); s1(env, settings, jstr(CACHEDIR)); }
        if ((s1 = (s1_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeSetFilesDirectory")))
            { NOTE("call nativeSetFilesDirectory"); s1(env, settings, jstr(FILESDIR)); }
        if ((s1 = (s1_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeSetExternalDirectory")))
            { NOTE("call nativeSetExternalDirectory"); s1(env, settings, jstr(FILESDIR)); }
        if ((s2 = (s2_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeSetBaseDataDirectories")))
            { NOTE("call nativeSetBaseDataDirectories"); s2(env, settings, jstr(FILESDIR), jstr("")); }
        if ((s0 = (s0_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeInitFastLog")))
            { NOTE("call nativeInitFastLog"); s0(env, settings); }
        if ((s1 = (s1_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeSetRobloxVersion")))
            { NOTE("call nativeSetRobloxVersion"); s1(env, settings, jstr("2.750.2046")); }
        if ((sl = (sl_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeSetHttpClientProxy")))
            { NOTE("call nativeSetHttpClientProxy"); sl(env, settings, jstr(""), 0); }
        if ((obj = (obj_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeSettingsInterface_nativeSetDeviceInfo")))
            { NOTE("call nativeSetDeviceInfo"); obj(env, settings, jobj("com/roblox/engine/jni/model/DeviceParams")); }
    }

    NOTE("step 5: MainGameActivity natives");
    {
        typedef void (*s1_fn)(JNIEnv *, jobject, jstring);
        typedef void (*b_fn)(JNIEnv *, jobject, jboolean);
        s1_fn s1;
        b_fn b;
        if ((s1 = (s1_fn)exported(rbx, "Java_com_roblox_client_startup_MainGameActivity_nativeSetAssetPath")))
            { NOTE("call MainGameActivity.nativeSetAssetPath"); s1(env, activity, jstr(assets.content)); }
        if ((b = (b_fn)exported(rbx, "Java_com_roblox_client_startup_MainGameActivity_nativeEnableVersionBFlagCache")))
            { NOTE("call MainGameActivity.nativeEnableVersionBFlagCache"); b(env, activity, 0); }
    }

    NOTE("step 6: GameActivity.initializeNativeCode");
    jlong handle = 0;
    {
        typedef jlong (*init_fn)(JNIEnv *, jobject, jstring, jstring, jstring,
                                 jobject, jbyteArray, jobject);
        init_fn init = (init_fn)exported(rbx, "Java_com_google_androidgamesdk_GameActivity_initializeNativeCode");
        if (init) {
            handle = init(env, activity, jstr(FILESDIR), jstr(FILESDIR), jstr(FILESDIR),
                          asset_mgr, nullptr, config);
            axiom_log("P4 initializeNativeCode -> 0x%llx", (unsigned long long)handle);
        }
    }
    if (!handle) {
        // Continuing without a native handle only pushes the real failure
        // later (run 10 crashed in nativeInitClientSettings). Stop here with
        // a clear result instead of entering lifecycle/InitParams paths that
        // require a valid GameActivity handle.
        NOTE("step 6 failed: GameActivity.initializeNativeCode returned 0 - stopping");
        axiom_log("P4: initializeNativeCode returned 0; lifecycle natives and "
                  "NativeGLInterface boot skipped");
        char kv[192];
        snprintf(kv, sizeof(kv),
                 "initializeNativeCode=0 modules=%zu jni_unimplemented=%zu avx2=%s",
                 g_loaded_count, axiom::jni::unimplemented_count(),
                 axiom::cpu_avx2_usable() ? "yes" : "no");
        axiom_log_result("FAIL", kv,
                         "GameActivity.initializeNativeCode returned 0");
        axiom::jni::dump_summary();
        axiom_log("P4 main: stopped after step 6 (no native handle)");
        watchdog_stop();
        heartbeat_stop();
        axiom::shim::thread_fini();
        finish_probe();
    }

    NOTE("step 7: lifecycle + surface");
    {
        typedef void (*h_fn)(JNIEnv *, jobject, jlong);
        typedef void (*h_obj_fn)(JNIEnv *, jobject, jlong, jobject);
        typedef void (*h_changed_fn)(JNIEnv *, jobject, jlong, jobject, jint, jint, jint);
        typedef void (*h_bool_fn)(JNIEnv *, jobject, jlong, jboolean);

        h_fn on_start = (h_fn)axiom::jni::find_native("onStartNative");
        h_fn on_resume = (h_fn)axiom::jni::find_native("onResumeNative");
        h_obj_fn on_surface = (h_obj_fn)axiom::jni::find_native("onSurfaceCreatedNative");
        h_changed_fn on_changed = (h_changed_fn)axiom::jni::find_native("onSurfaceChangedNative");
        h_bool_fn on_focus = (h_bool_fn)axiom::jni::find_native("onWindowFocusChangedNative");

        if (handle) {
            if (on_start) { NOTE("call onStartNative(%lld)", (long long)handle); on_start(env, activity, handle); }
            if (on_resume) { NOTE("call onResumeNative(%lld)", (long long)handle); on_resume(env, activity, handle); }
            if (on_surface) { NOTE("call onSurfaceCreatedNative(%lld)", (long long)handle); on_surface(env, activity, handle, surface); }
            if (on_changed) {
                NOTE("call onSurfaceChangedNative(%lld, 1920x1080)", (long long)handle);
                on_changed(env, activity, handle, surface, 1, 1920, 1080);
            }
            if (on_focus) { NOTE("call onWindowFocusChangedNative(%lld, true)", (long long)handle); on_focus(env, activity, handle, 1); }
        } else {
            axiom_log("P4: no native handle - lifecycle natives not called");
        }
        axiom::jni::dump_natives();
    }

    NOTE("step 8: InitParams + NativeGLInterface boot");
    {
        typedef void (*v1_fn)(JNIEnv *, jobject, jobject);
        typedef void (*v0_fn)(JNIEnv *, jobject);
        typedef jint (*i3s_fn)(JNIEnv *, jobject, jstring, jstring, jstring);
        typedef void (*f_fn)(JNIEnv *, jobject, jfloat);
        typedef void (*bg_fn)(JNIEnv *, jobject, jboolean, jstring);
        typedef void (*obj2_fn)(JNIEnv *, jobject, jobject, jobject);

        jobject init_params = jobj("com/roblox/engine/jni/autovalue/InitParams");
        jobject start_params = jobj("com/roblox/engine/jni/autovalue/StartAppParams");
        jobject platform_params = jobj("com/roblox/engine/jni/model/PlatformParams");
        jobject empty = axiom::jni::new_list();

        v1_fn set_init = (v1_fn)exported(rbx, "Java_com_roblox_client_startup_MainGameActivity_nativeAppBridgeSetInitParams");
        if (set_init) { NOTE("call MainGameActivity.nativeAppBridgeSetInitParams"); set_init(env, activity, init_params); }

        i3s_fn init_settings = (i3s_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeGLInterface_nativeInitClientSettings");
        jint settings_rc = -1;
        if (init_settings) {
            NOTE("call nativeInitClientSettings");
            settings_rc = init_settings(env, gl_cls, jstr(""), jstr(""), jstr("GoogleAndroidApp"));
            axiom_log("P4 nativeInitClientSettings -> %d", settings_rc);
        }
        if (axiom::jni::flags_failed()) {
            NOTE("step 8 aborted: gameActivity_onFlagsFailed (nativeInitClientSettings -> %d)",
                 (int)settings_rc);
            axiom_log("P4: gameActivity_onFlagsFailed observed (nativeInitClientSettings -> %d); "
                      "skipping nativeSetAppPreviousExitReasons and "
                      "nativePostClientSettingsLoadedInitialization3 because client flags "
                      "did not load",
                      (int)settings_rc);
            char kv[256];
            snprintf(kv, sizeof(kv),
                     "modules=%zu unresolved_names=%zu jni_unimplemented=%zu "
                     "settings_rc=%d flags_failed=yes",
                     g_loaded_count, axiom::shim::unresolved_count(),
                     axiom::jni::unimplemented_count(), (int)settings_rc);
            axiom_log_result("FAIL", kv,
                             "client flag fetch failed; startup aborted before "
                             "post-settings initialization");
            axiom::jni::dump_summary();
            axiom_log("P4 main: stopped after step 8 (client flags failed)");
            watchdog_stop();
            heartbeat_stop();
            axiom::shim::thread_fini();
            finish_probe();
        }
        v1_fn prev_exit = (v1_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeGLInterface_nativeSetAppPreviousExitReasons");
        if (prev_exit) { NOTE("call nativeSetAppPreviousExitReasons"); prev_exit(env, gl_cls, empty); }
        v1_fn post_settings = (v1_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeGLInterface_nativePostClientSettingsLoadedInitialization3");
        if (post_settings) { NOTE("call nativePostClientSettingsLoadedInitialization3"); post_settings(env, gl_cls, empty); }

        v0_fn global_init = (v0_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeGLInterface_nativeGameGlobalInit");
        if (global_init) { NOTE("call nativeGameGlobalInit"); global_init(env, gl_cls); }
        v0_fn adapter_init = (v0_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeGLInterface_nativeUpdateAdapterInit");
        if (adapter_init) { NOTE("call nativeUpdateAdapterInit"); adapter_init(env, gl_cls); }

        v1_fn init_v2 = (v1_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeGLInterface_nativeAppBridgeV2InitWithParams");
        if (init_v2) { NOTE("call nativeAppBridgeV2InitWithParams"); init_v2(env, gl_cls, init_params); }

        f_fn refresh = (f_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeGLInterface_nativePassCurrentDisplayRefreshRate");
        if (refresh) { NOTE("call nativePassCurrentDisplayRefreshRate(60)"); refresh(env, gl_cls, 60.0f); }

        bg_fn set_bg = (bg_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeGLInterface_setTaskSchedulerBackgroundMode");
        if (set_bg) { NOTE("call setTaskSchedulerBackgroundMode(false)"); set_bg(env, gl_cls, 0, jstr("ASMA.start")); }

        v1_fn start_app = (v1_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeGLInterface_nativeAppBridgeV2StartAppWithParams");
        if (start_app) { NOTE("call nativeAppBridgeV2StartAppWithParams"); start_app(env, gl_cls, start_params); }

        v0_fn start_lua = (v0_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeGLInterface_nativeAppBridgeStartLuaAppDM");
        if (start_lua) { NOTE("call nativeAppBridgeStartLuaAppDM"); start_lua(env, gl_cls); }

        obj2_fn update_surface = (obj2_fn)exported(rbx, "Java_com_roblox_engine_jni_NativeGLInterface_nativeAppBridgeV2UpdateSurfaceAppWithPlatformParams");
        if (update_surface) { NOTE("call nativeAppBridgeV2UpdateSurfaceAppWithPlatformParams"); update_surface(env, gl_cls, surface, platform_params); }

        (void)input_cls;
    }

    NOTE("step 9: bounded wait (engine threads may run)");
    for (int i = 0; i < 5; ++i) {
        usleep(1000000);
        axiom_log("P4 wait %d/5 s alive", i + 1);
    }

    char kv[320];
    snprintf(kv, sizeof(kv),
             "modules=%zu unresolved_names=%zu jni_unimplemented=%zu handle=%s avx2=%s",
             g_loaded_count, axiom::shim::unresolved_count(),
             axiom::jni::unimplemented_count(), handle ? "yes" : "no",
             axiom::cpu_avx2_usable() ? "yes" : "no");
    axiom_log_result(handle ? "INCONCLUSIVE" : "FAIL", kv,
                     "bring-up run: send P4.log and the last STEP line");
    axiom::jni::dump_summary();

    axiom_log("P4 main: end of probe reached");
    watchdog_stop();
    heartbeat_stop();
    axiom::shim::thread_fini();
    finish_probe();
}
