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
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <elf.h>

#include "axiom_log.h"
#include "cpu_features.h"
#include "fake_jni.h"
#include "loader.h"
#include "shim.h"
#include "signal_guard.h"

static const char *LIBDIR = "/data/axiom/lib";
static const char *ASSETDIR = "/data/axiom/assets";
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
#define NOTE(...) do { \
    char _b[180]; \
    snprintf(_b, sizeof(_b), __VA_ARGS__); \
    axiom::signal_guard_note(_b); \
    axiom_log_step(_b); \
} while (0)

static void init_observer(axiom::Module *m, size_t index, size_t count, void *fn,
                          void *user)
{
    (void)user;
    NOTE("ctor %s %zu/%zu fn=%p", axiom::module_name(m), index + 1, count, fn);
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

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(void)
{
    axiom_log_init("P4");
    axiom::shim::set_logger([](const char *line) { axiom_log("%s", line); });
    axiom::shim::set_asset_directory(ASSETDIR);
    axiom::shim::thread_init();

    mkdir(FILESDIR, 0777);
    mkdir(CACHEDIR, 0777);
    mkdir(ASSETDIR, 0777);

    axiom::signal_guard_install("/data/axiom/logs/P4.log", "P4");
    axiom::jni::set_logger([](const char *line) { axiom_log("%s", line); });
    axiom::jni::init();
    axiom::jni::set_asset_directory(ASSETDIR);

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
        axiom_log_shutdown();
        return 0;
    }
    axiom::Module *rbx = load_one(path, "libroblox.so");
    if (!rbx) {
        axiom_log_result("FAIL", "libroblox.so did not load", nullptr);
        axiom_log_shutdown();
        return 0;
    }
    axiom_log("P4 loaded modules=%zu unresolved_names=%zu", g_loaded_count,
              axiom::shim::unresolved_count());

    NOTE("step 2: run all constructors");
    for (size_t i = 0; i < g_loaded_count; ++i) {
        axiom_log("P4 initializers for %s", g_loaded_names[i]);
        axiom::run_initializers(g_loaded[i], init_observer, nullptr);
        axiom::protect_relro(g_loaded[i]);
    }

    JNIEnv *env = axiom::jni::env();
    JavaVM *vm = axiom::jni::vm();

    NOTE("step 3: JNI_OnLoad");
    {
        typedef jint (*onload_fn)(JavaVM *, void *);
        onload_fn on = (onload_fn)exported(rbx, "JNI_OnLoad");
        if (on) {
            jint v = on(vm, nullptr);
            axiom_log("P4 JNI_OnLoad -> 0x%x", (unsigned)v);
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
            { NOTE("call MainGameActivity.nativeSetAssetPath"); s1(env, activity, jstr(ASSETDIR)); }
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
        if (init_settings) {
            NOTE("call nativeInitClientSettings");
            jint r = init_settings(env, gl_cls, jstr(""), jstr(""), jstr("GoogleAndroidApp"));
            axiom_log("P4 nativeInitClientSettings -> %d", r);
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

    axiom::shim::thread_fini();
    axiom_log_shutdown();
    return 0;
}
