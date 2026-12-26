// Axiom - Bionic media (libmediandk) shims (Phase 2).
//
// AMediaFormat is a real, small key/value store because it is cheap and the
// engine uses it for capability probing.  AMediaCodec/AImageReader are
// deferred: they need sceAudioOut/video decoding (Phase 5), so they bind to
// logging failures instead of pretending to work.
#include "internal.h"

#include <stdlib.h>
#include <sys/types.h>
#include <unistd.h>
#include <string.h>

namespace axiom {
namespace shim {

namespace {

// ======================================================================
// AMediaFormat
// ======================================================================
enum FormatType { FMT_NONE, FMT_INT, FMT_FLOAT, FMT_STRING, FMT_BUFFER };

struct FormatEntry {
    char *key;
    FormatType type;
    int32_t i32;
    float f32;
    char *str;
    void *buf;
    size_t buf_size;
};

struct AMediaFormat {
    FormatEntry entries[64];
    size_t count;
};

FormatEntry *find_entry(AMediaFormat *f, const char *key)
{
    if (!f || !key) return nullptr;
    for (size_t i = 0; i < f->count; ++i)
        if (strcmp(f->entries[i].key, key) == 0) return &f->entries[i];
    return nullptr;
}

FormatEntry *find_or_add(AMediaFormat *f, const char *key)
{
    FormatEntry *e = find_entry(f, key);
    if (e || !f || !key || f->count >= 64) return e;
    e = &f->entries[f->count++];
    memset(e, 0, sizeof(*e));
    e->key = strdup(key);
    return e;
}

AMediaFormat *axiom_AMediaFormat_new() { return (AMediaFormat *)calloc(1, sizeof(AMediaFormat)); }

void axiom_AMediaFormat_delete(AMediaFormat *f)
{
    if (!f) return;
    for (size_t i = 0; i < f->count; ++i) {
        free(f->entries[i].key);
        free(f->entries[i].str);
        free(f->entries[i].buf);
    }
    free(f);
}

void axiom_AMediaFormat_setInt32(AMediaFormat *f, const char *key, int32_t v)
{
    FormatEntry *e = find_or_add(f, key);
    if (!e) return;
    e->type = FMT_INT;
    e->i32 = v;
}

int axiom_AMediaFormat_getInt32(AMediaFormat *f, const char *key, int32_t *out)
{
    FormatEntry *e = find_entry(f, key);
    if (!e || e->type != FMT_INT) return 0;
    if (out) *out = e->i32;
    return 1;
}

void axiom_AMediaFormat_setFloat(AMediaFormat *f, const char *key, float v)
{
    FormatEntry *e = find_or_add(f, key);
    if (!e) return;
    e->type = FMT_FLOAT;
    e->f32 = v;
}

void axiom_AMediaFormat_setString(AMediaFormat *f, const char *key, const char *v)
{
    FormatEntry *e = find_or_add(f, key);
    if (!e) return;
    e->type = FMT_STRING;
    free(e->str);
    e->str = v ? strdup(v) : nullptr;
}

void axiom_AMediaFormat_setBuffer(AMediaFormat *f, const char *key, const void *data,
                                  size_t size)
{
    FormatEntry *e = find_or_add(f, key);
    if (!e) return;
    e->type = FMT_BUFFER;
    free(e->buf);
    e->buf = malloc(size ? size : 1);
    if (e->buf && data) memcpy(e->buf, data, size);
    e->buf_size = size;
}

void axiom_AMediaFormat_getBuffer(AMediaFormat *f, const char *key, void **data,
                                  size_t *size)
{
    FormatEntry *e = find_entry(f, key);
    if (!e || e->type != FMT_BUFFER) {
        if (data) *data = nullptr;
        if (size) *size = 0;
        return;
    }
    if (data) *data = e->buf;
    if (size) *size = e->buf_size;
}

char *axiom_AMediaFormat_toString(AMediaFormat *f)
{
    char buf[2048];
    size_t off = 0;
    off += (size_t)snprintf(buf + off, sizeof(buf) - off, "AMediaFormat{");
    if (f) {
        for (size_t i = 0; i < f->count && off < sizeof(buf); ++i) {
            FormatEntry &e = f->entries[i];
            const char *t = e.type == FMT_INT ? "i32" : e.type == FMT_FLOAT ? "f32"
                            : e.type == FMT_STRING ? "str" : "buf";
            off += (size_t)snprintf(buf + off, sizeof(buf) - off, "%s%s(%s)",
                                   i ? ", " : "", e.key ? e.key : "?", t);
        }
    }
    snprintf(buf + off, sizeof(buf) - off, "}");
    return strdup(buf);
}

// ======================================================================
// AMediaCodec / AImageReader - deferred
// ======================================================================
struct AMediaCodec {
    int unused;
};

int axiom_media_deferred_status(const char *what)
{
    char key[96];
    snprintf(key, sizeof(key), "media:%s", what ? what : "?");
    if (detail::log_once(key))
        detail::logf("%s: media stack deferred to Phase 5", what);
    return 3;  // AMEDIA_ERROR_UNSUPPORTED
}

AMediaCodec *axiom_AMediaCodec_create(const char *what, const char *name)
{
    if (detail::log_once("AMediaCodec_create"))
        detail::logf("AMediaCodec %s(%s): deferred to Phase 5", what,
                     name ? name : "");
    return nullptr;
}

AMediaFormat *axiom_AMediaCodec_getOutputFormat(AMediaCodec *) { return nullptr; }
void *axiom_AMediaCodec_getInputBuffer(AMediaCodec *, size_t, size_t *) { return nullptr; }
void *axiom_AMediaCodec_getOutputBuffer(AMediaCodec *, size_t, size_t *) { return nullptr; }
ssize_t axiom_AMediaCodec_dequeueInputBuffer(AMediaCodec *, int64_t) { return -1; }
ssize_t axiom_AMediaCodec_dequeueOutputBuffer(AMediaCodec *, void *, int64_t) { return -1; }
int axiom_AMediaCodec_configure(AMediaCodec *, AMediaFormat *, void *, void *, int)
{
    return axiom_media_deferred_status("AMediaCodec_configure");
}
int axiom_AMediaCodec_start(AMediaCodec *) { return axiom_media_deferred_status("AMediaCodec_start"); }
int axiom_AMediaCodec_stop(AMediaCodec *) { return axiom_media_deferred_status("AMediaCodec_stop"); }
int axiom_AMediaCodec_flush(AMediaCodec *) { return axiom_media_deferred_status("AMediaCodec_flush"); }
int axiom_AMediaCodec_queueInputBuffer(AMediaCodec *, size_t, off_t, size_t, uint64_t, uint32_t)
{
    return axiom_media_deferred_status("AMediaCodec_queueInputBuffer");
}
int axiom_AMediaCodec_releaseOutputBuffer(AMediaCodec *, size_t, int)
{
    return axiom_media_deferred_status("AMediaCodec_releaseOutputBuffer");
}
void axiom_AMediaCodec_delete(AMediaCodec *c) { free(c); }

struct AImageReader {
    int unused;
};

int axiom_AImageReader_newWithUsage(int, int, int, int, void *, AImageReader **out)
{
    if (detail::log_once("AImageReader_newWithUsage"))
        detail::logf("AImageReader_newWithUsage: deferred to Phase 5");
    if (out) *out = nullptr;
    return 3;
}
void *axiom_AImageReader_getWindow(AImageReader *) { return nullptr; }
int axiom_AImageReader_acquireNextImage(AImageReader *, void **image)
{
    if (image) *image = nullptr;
    return 3;
}
void axiom_AImageReader_delete(AImageReader *) {}
int32_t axiom_AImage_getTimestamp(void *) { return 0; }
void *axiom_AImage_getHardwareBuffer(void *) { return nullptr; }
void axiom_AImage_delete(void *) {}

// ======================================================================
// Format key data symbols (Bionic: const char* values)
// ======================================================================
const char *const kKeyMime = "mime";
const char *const kKeyWidth = "width";
const char *const kKeyHeight = "height";
const char *const kKeyBitRate = "bitrate";
const char *const kKeySampleRate = "sample-rate";
const char *const kKeyChannelCount = "channel-count";
const char *const kKeyFrameRate = "frame-rate";
const char *const kKeyIFrameInterval = "i-frame-interval";
const char *const kKeyColorFormat = "color-format";
const char *const kKeyStride = "stride";

const Symbol kMediaSymbols[] = {
    AXIOM_SHIM("AMediaFormat_new", axiom_AMediaFormat_new),
    AXIOM_SHIM("AMediaFormat_delete", axiom_AMediaFormat_delete),
    AXIOM_SHIM("AMediaFormat_setInt32", axiom_AMediaFormat_setInt32),
    AXIOM_SHIM("AMediaFormat_getInt32", axiom_AMediaFormat_getInt32),
    AXIOM_SHIM("AMediaFormat_setFloat", axiom_AMediaFormat_setFloat),
    AXIOM_SHIM("AMediaFormat_setString", axiom_AMediaFormat_setString),
    AXIOM_SHIM("AMediaFormat_setBuffer", axiom_AMediaFormat_setBuffer),
    AXIOM_SHIM("AMediaFormat_getBuffer", axiom_AMediaFormat_getBuffer),
    AXIOM_SHIM("AMediaFormat_toString", axiom_AMediaFormat_toString),

    AXIOM_SHIM("AMediaCodec_createEncoderByType",
               +[](const char *n) { return axiom_AMediaCodec_create("createEncoderByType", n); }),
    AXIOM_SHIM("AMediaCodec_createDecoderByType",
               +[](const char *n) { return axiom_AMediaCodec_create("createDecoderByType", n); }),
    AXIOM_SHIM("AMediaCodec_createCodecByName",
               +[](const char *n) { return axiom_AMediaCodec_create("createCodecByName", n); }),
    AXIOM_SHIM("AMediaCodec_getInputBuffer", axiom_AMediaCodec_getInputBuffer),
    AXIOM_SHIM("AMediaCodec_getOutputBuffer", axiom_AMediaCodec_getOutputBuffer),
    AXIOM_SHIM("AMediaCodec_getOutputFormat", axiom_AMediaCodec_getOutputFormat),
    AXIOM_SHIM("AMediaCodec_dequeueInputBuffer", axiom_AMediaCodec_dequeueInputBuffer),
    AXIOM_SHIM("AMediaCodec_dequeueOutputBuffer", axiom_AMediaCodec_dequeueOutputBuffer),
    AXIOM_SHIM("AMediaCodec_configure", axiom_AMediaCodec_configure),
    AXIOM_SHIM("AMediaCodec_start", axiom_AMediaCodec_start),
    AXIOM_SHIM("AMediaCodec_stop", axiom_AMediaCodec_stop),
    AXIOM_SHIM("AMediaCodec_flush", axiom_AMediaCodec_flush),
    AXIOM_SHIM("AMediaCodec_queueInputBuffer", axiom_AMediaCodec_queueInputBuffer),
    AXIOM_SHIM("AMediaCodec_releaseOutputBuffer", axiom_AMediaCodec_releaseOutputBuffer),
    AXIOM_SHIM("AMediaCodec_delete", axiom_AMediaCodec_delete),

    AXIOM_SHIM("AImageReader_newWithUsage", axiom_AImageReader_newWithUsage),
    AXIOM_SHIM("AImageReader_getWindow", axiom_AImageReader_getWindow),
    AXIOM_SHIM("AImageReader_acquireNextImage", axiom_AImageReader_acquireNextImage),
    AXIOM_SHIM("AImageReader_delete", axiom_AImageReader_delete),
    AXIOM_SHIM("AImage_getTimestamp", axiom_AImage_getTimestamp),
    AXIOM_SHIM("AImage_getHardwareBuffer", axiom_AImage_getHardwareBuffer),
    AXIOM_SHIM("AImage_delete", axiom_AImage_delete),

    {"AMEDIAFORMAT_KEY_MIME", (void *)&kKeyMime},
    {"AMEDIAFORMAT_KEY_WIDTH", (void *)&kKeyWidth},
    {"AMEDIAFORMAT_KEY_HEIGHT", (void *)&kKeyHeight},
    {"AMEDIAFORMAT_KEY_BIT_RATE", (void *)&kKeyBitRate},
    {"AMEDIAFORMAT_KEY_SAMPLE_RATE", (void *)&kKeySampleRate},
    {"AMEDIAFORMAT_KEY_CHANNEL_COUNT", (void *)&kKeyChannelCount},
    {"AMEDIAFORMAT_KEY_FRAME_RATE", (void *)&kKeyFrameRate},
    {"AMEDIAFORMAT_KEY_I_FRAME_INTERVAL", (void *)&kKeyIFrameInterval},
    {"AMEDIAFORMAT_KEY_COLOR_FORMAT", (void *)&kKeyColorFormat},
    {"AMEDIAFORMAT_KEY_STRIDE", (void *)&kKeyStride},
};

}  // namespace

const Symbol *media_symbols() { return kMediaSymbols; }
size_t media_symbol_count()
{
    return sizeof(kMediaSymbols) / sizeof(kMediaSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
