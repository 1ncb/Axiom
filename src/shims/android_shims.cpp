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
struct ALooper;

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
    int wake_read;
    int wake_write;
    LooperEntry entries[64];
};

thread_local ALooper *g_looper = nullptr;
pthread_mutex_t g_looper_lock = PTHREAD_MUTEX_INITIALIZER;

ALooper *looper_create()
{
    ALooper *l = (ALooper *)calloc(1, sizeof(*l));
    if (!l) return nullptr;
    int p[2];
    if (pipe(p) == 0) {
        l->wake_read = p[0];
        l->wake_write = p[1];
        fcntl(l->wake_read, F_SETFL, fcntl(l->wake_read, F_GETFL) | O_NONBLOCK);
    }
    l->refs = 1;
    return l;
}

ALooper *axiom_ALooper_prepare(int)
{
    if (!g_looper) g_looper = looper_create();
    return g_looper;
}
ALooper *axiom_ALooper_forThread() { return g_looper; }
void axiom_ALooper_acquire(ALooper *l) { if (l) ++l->refs; }
void axiom_ALooper_release(ALooper *l)
{
    if (!l) return;
    if (--l->refs == 0) {
        if (l->wake_read >= 0) close(l->wake_read);
        if (l->wake_write >= 0) close(l->wake_write);
        free(l);
    }
}

int axiom_ALooper_addFd(ALooper *l, int fd, int ident, int events, void *callback,
                        void *data)
{
    if (!l) return -1;
    pthread_mutex_lock(&g_looper_lock);
    for (size_t i = 0; i < 64; ++i) {
        if (!l->entries[i].used) {
            l->entries[i] = LooperEntry{fd, ident, events, callback, data, true};
            pthread_mutex_unlock(&g_looper_lock);
            return 1;
        }
    }
    pthread_mutex_unlock(&g_looper_lock);
    detail::logf("ALooper_addFd: table full");
    return -1;
}

int axiom_ALooper_removeFd(ALooper *l, int fd)
{
    if (!l) return 0;
    pthread_mutex_lock(&g_looper_lock);
    for (size_t i = 0; i < 64; ++i) {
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
    if (l && l->wake_write >= 0) {
        char c = 1;
        (void)!write(l->wake_write, &c, 1);
    }
}

int axiom_ALooper_pollOnce(int timeout_ms, int *out_fd, int *out_events, void **out_data)
{
    ALooper *l = g_looper;
    if (!l) return -3;  // ALOOPER_POLL_TIMEOUT

    struct pollfd pfds[65];
    LooperEntry *map[65];
    int n = 0;
    pfds[n] = {l->wake_read, POLLIN, 0};
    map[n++] = nullptr;
    pthread_mutex_lock(&g_looper_lock);
    for (size_t i = 0; i < 64; ++i) {
        if (!l->entries[i].used) continue;
        pfds[n] = {l->entries[i].fd, (short)(l->entries[i].events & 0xf), 0};
        map[n++] = &l->entries[i];
    }
    pthread_mutex_unlock(&g_looper_lock);

    int r = poll(pfds, (nfds_t)n, timeout_ms);
    if (r < 0) return -4;  // ALOOPER_POLL_ERROR
    if (r == 0) return -3;  // ALOOPER_POLL_TIMEOUT
    if (pfds[0].revents & POLLIN) {
        char buf[16];
        while (read(l->wake_read, buf, sizeof(buf)) > 0) {
        }
        return -1;  // ALOOPER_POLL_WAKE
    }
    for (int i = 1; i < n; ++i) {
        if (!pfds[i].revents || !map[i]) continue;
        int events = 0;
        if (pfds[i].revents & POLLIN) events |= 1;
        if (pfds[i].revents & POLLOUT) events |= 2;
        if (pfds[i].revents & POLLERR) events |= 4;
        if (pfds[i].revents & POLLHUP) events |= 8;
        int ident = map[i]->ident;
        int fd = map[i]->fd;
        void *data = map[i]->data;
        int (*cb)(int, int, void *) = (int (*)(int, int, void *))map[i]->callback;
        if (out_fd) *out_fd = fd;
        if (out_events) *out_events = events;
        if (out_data) *out_data = data;
        if (cb) {
            cb(fd, events, data);
            return -2;  // ALOOPER_POLL_CALLBACK
        }
        return ident;
    }
    return -3;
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
