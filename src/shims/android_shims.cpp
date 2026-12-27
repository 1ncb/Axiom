// Axiom - Android NDK/libandroid shims (Phase 2).
//
// What works in batch 1:
//   * __android_log_* -> the Axiom log sink,
//   * __system_property_get with a fixed Android identity,
//   * AConfiguration (values only, no system config),
//   * AAssetManager/AAsset over /data/axiom/assets,
//   * ALooper over poll() with fd callbacks,
//   * getauxval for the few values the guest asks for.
// What is deliberately deferred (batches 2-4, logged):
//   * ANativeWindow / AHardwareBuffer (graphics, Phase 3),
//   * AMediaCodec / AImageReader (media, later).
#include "internal.h"

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <unistd.h>

namespace axiom {
namespace shim {

namespace {

char g_asset_dir[256] = "/data/axiom/assets";

// ======================================================================
// logging / properties
// ======================================================================
int axiom_android_log_write(int, const char *tag, const char *text)
{
    detail::logf("[android_log] %s: %s", tag ? tag : "?", text ? text : "");
    return 0;
}

int axiom_android_log_print(int, const char *tag, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    detail::logf("[android_log] %s: %s", tag ? tag : "?", buf);
    return 0;
}

int axiom_android_log_buf_write(int, int, const char *tag, const char *text)
{
    detail::logf("[android_log] %s: %s", tag ? tag : "?", text ? text : "");
    return 0;
}

void axiom_android_log_assert(const char *cond, const char *tag, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    detail::logf("FATAL: __android_log_assert(%s) %s: %s", cond ? cond : "?",
                 tag ? tag : "?", buf);
    detail::logf("FATAL: __android_log_assert -> abort() (SIGABRT follows)");
    abort();
}

void axiom_android_set_abort_message(const char *msg)
{
    detail::logf("android_set_abort_message: %s", msg ? msg : "(null)");
}

void axiom_openlog(const char *ident, int option, int facility)
{
    (void)option;
    (void)facility;
    detail::logf("[openlog] %s", ident ? ident : "");
}
void axiom_closelog() {}
void axiom_syslog(int prio, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    detail::logf("[syslog %d] %s", prio, buf);
}

struct Property {
    const char *name;
    const char *value;
};

const Property kProperties[] = {
    {"ro.product.cpu.abi", "x86_64"},
    {"ro.product.cpu.abilist", "x86_64"},
    {"ro.build.version.sdk", "33"},
    {"ro.build.version.release", "13"},
    {"ro.build.version.codename", "REL"},
    {"ro.build.type", "user"},
    {"ro.product.model", "PS4"},
    {"ro.product.brand", "PlayStation"},
    {"ro.product.manufacturer", "Sony"},
    {"ro.product.device", "PS4"},
    {"ro.product.name", "PS4"},
    {"ro.hardware", "x86_64"},
    {"ro.secure", "1"},
    {"ro.debuggable", "0"},
    {"ro.config.low_ram", "false"},
    {"ro.product.locale", "en-US"},
    {"ro.product.locale.language", "en"},
    {"ro.product.locale.region", "US"},
};

int axiom_system_property_get(const char *name, char *value)
{
    if (!name) return 0;
    for (size_t i = 0; i < sizeof(kProperties) / sizeof(kProperties[0]); ++i) {
        if (strcmp(name, kProperties[i].name) == 0) {
            size_t n = strlen(kProperties[i].value);
            if (value) {
                memcpy(value, kProperties[i].value, n + 1);
            }
            return (int)n;
        }
    }
    char key[160];
    snprintf(key, sizeof(key), "prop:%s", name);
    if (detail::log_once(key))
        detail::logf("__system_property_get(%s): not found", name);
    if (value) value[0] = '\0';
    return 0;
}

unsigned long axiom_getauxval(unsigned long type)
{
#ifdef AT_PAGESZ
    if (type == AT_PAGESZ) return (unsigned long)sysconf(_SC_PAGESIZE);
#endif
#ifdef AT_UID
    if (type == AT_UID) return (unsigned long)getuid();
#endif
#ifdef AT_EUID
    if (type == AT_EUID) return (unsigned long)geteuid();
#endif
#ifdef AT_GID
    if (type == AT_GID) return (unsigned long)getgid();
#endif
#ifdef AT_EGID
    if (type == AT_EGID) return (unsigned long)getegid();
#endif
#ifdef AT_HWCAP
    if (type == AT_HWCAP) return 0;
#endif
    char key[64];
    snprintf(key, sizeof(key), "getauxval:%lu", type);
    if (detail::log_once(key))
        detail::logf("getauxval(%lu) -> 0", type);
    return 0;
}

// ======================================================================
// AConfiguration
// ======================================================================
struct AConfiguration {
    int screen_size;
    int screen_long;
    int screen_width_dp;
    int screen_height_dp;
    int orientation;
    int nav_hidden;
    char language[4];
    char country[4];
};

AConfiguration g_config = {2, 2, 1280, 720, 1, 0, "en", "US"};

void *axiom_AConfiguration_new() { return &g_config; }
void *axiom_AConfiguration_fromAssetManager(void *mgr)
{
    (void)mgr;
    return &g_config;
}
void axiom_AConfiguration_delete(void *c) { (void)c; }
int axiom_AConfiguration_getScreenSize(void *c) { return ((AConfiguration *)c)->screen_size; }
int axiom_AConfiguration_getScreenLong(void *c) { return ((AConfiguration *)c)->screen_long; }
int axiom_AConfiguration_getScreenWidthDp(void *c)
{
    return ((AConfiguration *)c)->screen_width_dp;
}
int axiom_AConfiguration_getScreenHeightDp(void *c)
{
    return ((AConfiguration *)c)->screen_height_dp;
}
int axiom_AConfiguration_getNavHidden(void *c) { return ((AConfiguration *)c)->nav_hidden; }
const char *axiom_AConfiguration_getLanguage(void *c)
{
    return ((AConfiguration *)c)->language;
}
const char *axiom_AConfiguration_getCountry(void *c)
{
    return ((AConfiguration *)c)->country;
}

// ======================================================================
// AAssetManager / AAsset
// ======================================================================
struct AAssetManager {
    char root[256];
};

struct AAsset {
    FILE *fp;
    long length;
    unsigned char *buffer;
    int mode;
};

AAssetManager g_asset_manager;

AAssetManager *axiom_AAssetManager_fromJava(void *, void *)
{
    snprintf(g_asset_manager.root, sizeof(g_asset_manager.root), "%s", g_asset_dir);
    return &g_asset_manager;
}

AAsset *axiom_AAssetManager_open(AAssetManager *mgr, const char *filename, int mode)
{
    if (!mgr || !filename) return nullptr;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", mgr->root, filename);
    FILE *f = fopen(path, "rb");
    if (!f) {
        detail::logf("AAssetManager_open(%s) failed", path);
        return nullptr;
    }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    AAsset *a = (AAsset *)calloc(1, sizeof(*a));
    if (!a) {
        fclose(f);
        return nullptr;
    }
    a->fp = f;
    a->length = len;
    a->mode = mode;
    return a;
}

const void *axiom_AAsset_getBuffer(AAsset *a)
{
    if (!a) return nullptr;
    if (!a->buffer) {
        if (a->length < 0) return nullptr;
        a->buffer = (unsigned char *)malloc((size_t)a->length + 1);
        if (!a->buffer) return nullptr;
        fseek(a->fp, 0, SEEK_SET);
        size_t n = fread(a->buffer, 1, (size_t)a->length, a->fp);
        a->buffer[n] = 0;
        a->length = (long)n;
    }
    return a->buffer;
}

long axiom_AAsset_getLength(AAsset *a) { return a ? a->length : 0; }

void axiom_AAsset_close(AAsset *a)
{
    if (!a) return;
    if (a->fp) fclose(a->fp);
    free(a->buffer);
    free(a);
}

int axiom_AAsset_openFileDescriptor(AAsset *a, off_t *start, off_t *length)
{
    if (!a) return -1;
    if (start) *start = 0;
    if (length) *length = a->length;
    return dup(fileno(a->fp));
}

// ======================================================================
// ALooper
// ======================================================================
// Android's ALooper is per-thread: ALooper_prepare() binds a looper to the
// calling thread (and opts into its event loop), ALooper_forThread() returns
// it.  A thread that never prepared one (the console main thread before
// GameActivity starts, for instance) still needs a usable looper: returning
// NULL made GameActivity.initializeNativeCode bail out with "Unable to
// retrieve native ALooper".  As ProsperoBlox does, the first prepared looper
// is the shared fallback returned to unprepared threads.
struct ALooper;

constexpr int kMaxLooperEntries = 64;

enum {
    kLooperPollWake = -1,
    kLooperPollCallback = -2,
    kLooperPollTimeout = -3,
    kLooperPollError = -4,
};

// Android NDK <android/looper.h> event bits.  They are not Linux POLL*
// constants: OUTPUT is bit 1 (2), while POLLOUT is 4, so they must be
// translated in both directions.
enum {
    kLooperEventInput = 1 << 0,
    kLooperEventOutput = 1 << 1,
    kLooperEventError = 1 << 2,
    kLooperEventHangup = 1 << 3,
    kLooperEventInvalid = 1 << 4,
};

struct LooperEntry {
    int fd;
    int ident;
    int events;
    void *callback;
    void *data;
    bool used;
};

struct ALooper {
    int refs;
    bool shared;
    int wake_read;
    int wake_write;
    LooperEntry entries[kMaxLooperEntries];
};

thread_local ALooper *g_looper = nullptr;
pthread_mutex_t g_looper_lock = PTHREAD_MUTEX_INITIALIZER;
ALooper *g_shared_looper = nullptr;
bool g_shared_taken = false;

ALooper *looper_create(bool shared)
{
    ALooper *l = (ALooper *)calloc(1, sizeof(*l));
    if (!l) return nullptr;
    l->wake_read = -1;
    l->wake_write = -1;
    int p[2];
    if (pipe(p) == 0) {
        l->wake_read = p[0];
        l->wake_write = p[1];
        // Both ends non-blocking: wake must never stall the caller, and the
        // poller drains until EAGAIN.
        fcntl(l->wake_read, F_SETFL, fcntl(l->wake_read, F_GETFL) | O_NONBLOCK);
        fcntl(l->wake_write, F_SETFL, fcntl(l->wake_write, F_GETFL) | O_NONBLOCK);
    }
    l->refs = 1;
    l->shared = shared;
    return l;
}

// Caller holds g_looper_lock.
ALooper *looper_shared_locked()
{
    if (!g_shared_looper) g_shared_looper = looper_create(true);
    return g_shared_looper;
}

ALooper *looper_current()
{
    if (g_looper) return g_looper;
    pthread_mutex_lock(&g_looper_lock);
    ALooper *l = looper_shared_locked();
    pthread_mutex_unlock(&g_looper_lock);
    return l;
}

void looper_signal_wake(ALooper *l)
{
    if (!l || l->wake_write < 0) return;
    char c = 1;
    ssize_t n = write(l->wake_write, &c, 1);
    (void)n;
}

short looper_events_to_poll(int events)
{
    short p = 0;
    if (events & kLooperEventInput) p |= POLLIN;
    if (events & kLooperEventOutput) p |= POLLOUT;
    if (events & kLooperEventError) p |= POLLERR;
    if (events & kLooperEventHangup) p |= POLLHUP;
    if (events & kLooperEventInvalid) p |= POLLNVAL;
    return p;
}

int looper_poll_to_events(short revents)
{
    int e = 0;
    if (revents & POLLIN) e |= kLooperEventInput;
    if (revents & POLLOUT) e |= kLooperEventOutput;
    if (revents & POLLERR) e |= kLooperEventError;
    if (revents & POLLHUP) e |= kLooperEventHangup;
    if (revents & POLLNVAL) e |= kLooperEventInvalid;
    return e;
}

ALooper *axiom_ALooper_prepare(int)
{
    if (g_looper) return g_looper;
    pthread_mutex_lock(&g_looper_lock);
    ALooper *shared = looper_shared_locked();
    ALooper *l = nullptr;
    if (shared && !g_shared_taken) {
        g_shared_taken = true;
        l = shared;
    } else {
        l = looper_create(false);
    }
    pthread_mutex_unlock(&g_looper_lock);
    if (!l) l = shared;
    g_looper = l;
    return l;
}

ALooper *axiom_ALooper_forThread()
{
    if (g_looper) return g_looper;
    pthread_mutex_lock(&g_looper_lock);
    ALooper *l = looper_shared_locked();
    pthread_mutex_unlock(&g_looper_lock);
    return l;
}

// Loopers live for the thread/process lifetime (there is no thread-local
// destructor to release the thread's reference).  Keep the reference count
// for balanced acquire/release without allowing release to free a looper
// another thread or the owning thread can still reach.
void axiom_ALooper_acquire(ALooper *l)
{
    if (l) __atomic_add_fetch(&l->refs, 1, __ATOMIC_RELAXED);
}

void axiom_ALooper_release(ALooper *l)
{
    if (!l || l->shared) return;
    int cur = __atomic_load_n(&l->refs, __ATOMIC_RELAXED);
    while (cur > 1) {
        if (__atomic_compare_exchange_n(&l->refs, &cur, cur - 1, false,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            return;
    }
}

int axiom_ALooper_addFd(ALooper *l, int fd, int ident, int events, void *callback,
                        void *data)
{
    if (!l) l = looper_current();
    if (!l) return -1;
    int rc = -1;
    pthread_mutex_lock(&g_looper_lock);
    int slot = -1;
    for (int i = 0; i < kMaxLooperEntries; ++i) {
        if (l->entries[i].used && l->entries[i].fd == fd) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (int i = 0; i < kMaxLooperEntries; ++i) {
            if (!l->entries[i].used) {
                slot = i;
                break;
            }
        }
    }
    if (slot >= 0) {
        l->entries[slot] = LooperEntry{fd, ident, events, callback, data, true};
        rc = 1;
    }
    pthread_mutex_unlock(&g_looper_lock);
    if (rc == 1) {
        // Wake a poller that already built its fd set.
        looper_signal_wake(l);
    } else {
        detail::logf("ALooper_addFd: table full");
    }
    return rc;
}

int axiom_ALooper_removeFd(ALooper *l, int fd)
{
    if (!l) l = looper_current();
    if (!l) return 0;
    pthread_mutex_lock(&g_looper_lock);
    for (int i = 0; i < kMaxLooperEntries; ++i) {
        if (l->entries[i].used && l->entries[i].fd == fd) {
            l->entries[i].used = false;
            pthread_mutex_unlock(&g_looper_lock);
            return 1;
        }
    }
    pthread_mutex_unlock(&g_looper_lock);
    return 0;
}

void axiom_ALooper_wake(ALooper *l)
{
    if (!l) l = looper_current();
    looper_signal_wake(l);
}

int axiom_ALooper_pollOnce(int timeout_ms, int *out_fd, int *out_events,
                           void **out_data)
{
    ALooper *l = looper_current();
    if (!l) return kLooperPollTimeout;

    struct pollfd pfds[kMaxLooperEntries + 1];
    int fds[kMaxLooperEntries + 1];
    int n = 0;
    int wake_index = -1;
    if (l->wake_read >= 0) {
        wake_index = n;
        pfds[n].fd = l->wake_read;
        pfds[n].events = POLLIN;
        pfds[n].revents = 0;
        fds[n] = -1;
        ++n;
    }
    pthread_mutex_lock(&g_looper_lock);
    for (int i = 0; i < kMaxLooperEntries; ++i) {
        if (!l->entries[i].used) continue;
        pfds[n].fd = l->entries[i].fd;
        pfds[n].events = looper_events_to_poll(l->entries[i].events);
        pfds[n].revents = 0;
        fds[n] = l->entries[i].fd;
        ++n;
    }
    pthread_mutex_unlock(&g_looper_lock);

    int r;
    do {
        r = poll(pfds, (nfds_t)n, timeout_ms);
    } while (r < 0 && errno == EINTR);
    if (r < 0) return kLooperPollError;
    if (r == 0) return kLooperPollTimeout;

    bool woke = false;
    if (wake_index >= 0 && (pfds[wake_index].revents & POLLIN)) {
        char buf[64];
        while (read(l->wake_read, buf, sizeof(buf)) > 0) {
        }
        woke = true;
    }

    for (int i = 0; i < n; ++i) {
        if (i == wake_index) continue;
        if (!pfds[i].revents) continue;
        int fd = fds[i];
        int events = looper_poll_to_events(pfds[i].revents);
        int ident = 0;
        void *callback = nullptr;
        void *data = nullptr;
        bool found = false;
        pthread_mutex_lock(&g_looper_lock);
        for (int k = 0; k < kMaxLooperEntries; ++k) {
            if (l->entries[k].used && l->entries[k].fd == fd) {
                ident = l->entries[k].ident;
                callback = l->entries[k].callback;
                data = l->entries[k].data;
                found = true;
                break;
            }
        }
        pthread_mutex_unlock(&g_looper_lock);
        if (!found) continue;

        if (callback) {
            int (*cb)(int, int, void *) = (int (*)(int, int, void *))callback;
            if (cb(fd, events, data) == 0) axiom_ALooper_removeFd(l, fd);
            return kLooperPollCallback;
        }
        if (out_fd) *out_fd = fd;
        if (out_events) *out_events = events;
        if (out_data) *out_data = data;
        return ident;
    }

    if (woke) return kLooperPollWake;
    return kLooperPollTimeout;
}

int axiom_ALooper_pollAll(int timeout_ms, int *out_fd, int *out_events,
                          void **out_data)
{
    int r;
    while ((r = axiom_ALooper_pollOnce(timeout_ms, out_fd, out_events, out_data)) ==
           kLooperPollCallback) {
    }
    return r;
}

// ======================================================================
// ANativeWindow / AHardwareBuffer - deferred to the graphics phase
// ======================================================================
struct ANativeWindow {
    int width;
    int height;
};

ANativeWindow g_fake_window = {1280, 720};

void *axiom_ANativeWindow_fromSurface(void *, void *)
{
    if (detail::log_once("ANativeWindow_fromSurface"))
        detail::logf("ANativeWindow_fromSurface: graphics layer not up yet");
    return &g_fake_window;
}
void axiom_ANativeWindow_acquire(ANativeWindow *) {}
void axiom_ANativeWindow_release(ANativeWindow *) {}
int axiom_ANativeWindow_getWidth(ANativeWindow *w) { return w ? w->width : 0; }
int axiom_ANativeWindow_getHeight(ANativeWindow *w) { return w ? w->height : 0; }

void axiom_AHardwareBuffer_acquire(void *) {}
void axiom_AHardwareBuffer_release(void *) {}

const Symbol kAndroidSymbols[] = {
    AXIOM_SHIM("__android_log_write", axiom_android_log_write),
    AXIOM_SHIM("__android_log_print", axiom_android_log_print),
    AXIOM_SHIM("__android_log_buf_write", axiom_android_log_buf_write),
    AXIOM_SHIM("__android_log_assert", axiom_android_log_assert),
    AXIOM_SHIM("__system_property_get", axiom_system_property_get),
    AXIOM_SHIM("getauxval", axiom_getauxval),
    AXIOM_SHIM("android_set_abort_message", axiom_android_set_abort_message),
    AXIOM_SHIM("openlog", axiom_openlog),
    AXIOM_SHIM("closelog", axiom_closelog),
    AXIOM_SHIM("syslog", axiom_syslog),

    AXIOM_SHIM("AConfiguration_new", axiom_AConfiguration_new),
    AXIOM_SHIM("AConfiguration_fromAssetManager", axiom_AConfiguration_fromAssetManager),
    AXIOM_SHIM("AConfiguration_delete", axiom_AConfiguration_delete),
    AXIOM_SHIM("AConfiguration_getScreenSize", axiom_AConfiguration_getScreenSize),
    AXIOM_SHIM("AConfiguration_getScreenLong", axiom_AConfiguration_getScreenLong),
    AXIOM_SHIM("AConfiguration_getScreenWidthDp", axiom_AConfiguration_getScreenWidthDp),
    AXIOM_SHIM("AConfiguration_getScreenHeightDp", axiom_AConfiguration_getScreenHeightDp),
    AXIOM_SHIM("AConfiguration_getNavHidden", axiom_AConfiguration_getNavHidden),
    AXIOM_SHIM("AConfiguration_getLanguage", axiom_AConfiguration_getLanguage),
    AXIOM_SHIM("AConfiguration_getCountry", axiom_AConfiguration_getCountry),

    AXIOM_SHIM("AAssetManager_fromJava", axiom_AAssetManager_fromJava),
    AXIOM_SHIM("AAssetManager_open", axiom_AAssetManager_open),
    AXIOM_SHIM("AAsset_getBuffer", axiom_AAsset_getBuffer),
    AXIOM_SHIM("AAsset_getLength", axiom_AAsset_getLength),
    AXIOM_SHIM("AAsset_close", axiom_AAsset_close),
    AXIOM_SHIM("AAsset_openFileDescriptor", axiom_AAsset_openFileDescriptor),

    AXIOM_SHIM("ALooper_prepare", axiom_ALooper_prepare),
    AXIOM_SHIM("ALooper_forThread", axiom_ALooper_forThread),
    AXIOM_SHIM("ALooper_acquire", axiom_ALooper_acquire),
    AXIOM_SHIM("ALooper_release", axiom_ALooper_release),
    AXIOM_SHIM("ALooper_addFd", axiom_ALooper_addFd),
    AXIOM_SHIM("ALooper_removeFd", axiom_ALooper_removeFd),
    AXIOM_SHIM("ALooper_wake", axiom_ALooper_wake),
    AXIOM_SHIM("ALooper_pollOnce", axiom_ALooper_pollOnce),
    AXIOM_SHIM("ALooper_pollAll", axiom_ALooper_pollAll),

    AXIOM_SHIM("ANativeWindow_fromSurface", axiom_ANativeWindow_fromSurface),
    AXIOM_SHIM("ANativeWindow_acquire", axiom_ANativeWindow_acquire),
    AXIOM_SHIM("ANativeWindow_release", axiom_ANativeWindow_release),
    AXIOM_SHIM("ANativeWindow_getWidth", axiom_ANativeWindow_getWidth),
    AXIOM_SHIM("ANativeWindow_getHeight", axiom_ANativeWindow_getHeight),
    AXIOM_SHIM("AHardwareBuffer_acquire", axiom_AHardwareBuffer_acquire),
    AXIOM_SHIM("AHardwareBuffer_release", axiom_AHardwareBuffer_release),
};

}  // namespace

void set_asset_directory(const char *path)
{
    if (path) snprintf(g_asset_dir, sizeof(g_asset_dir), "%s", path);
}

const Symbol *android_symbols() { return kAndroidSymbols; }
size_t android_symbol_count()
{
    return sizeof(kAndroidSymbols) / sizeof(kAndroidSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
