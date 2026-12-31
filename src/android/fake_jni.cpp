// Axiom - fake JavaVM / JNIEnv. See fake_jni.h.
//
// The whole JNINativeInterface table is populated. Classes are records, objects
// carry fields, strings/arrays/byte buffers are real memory. Anything the
// engine asks for that has no answer is logged with its class, method name and
// signature and returns a documented default; /data/axiom/jni_strict turns
// that into a trap (caught by the signal guard with library + offset).

#include "fake_jni.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#if !defined(AXIOM_ORBIS)
#include <sys/syscall.h>
#endif

extern "C" void axiom_shim_thread_init_for_jni(void) __attribute__((weak));

// AttachCurrentThread can switch the thread's stack canary to the guest canary
// (see runtime_shims.cpp); keep its own prologue/epilogue free of a host
// stack-protector check for the same reason.
#if defined(__clang__) || defined(__GNUC__)
#define AXIOM_JNI_NO_STACK_PROTECTOR __attribute__((no_stack_protector))
#else
#define AXIOM_JNI_NO_STACK_PROTECTOR
#endif

namespace axiom {
namespace jni {

namespace {

// ---------------------------------------------------------------------------
// logging
// ---------------------------------------------------------------------------
void (*g_logger)(const char *) = nullptr;
unsigned g_unimplemented = 0;
size_t g_bootstrap_requests = 0;
int g_flags_failed = 0;

long jni_tid()
{
#if defined(AXIOM_ORBIS)
    return (long)(uintptr_t)pthread_self();
#elif defined(SYS_gettid)
    return (long)syscall(SYS_gettid);
#else
    return (long)(uintptr_t)pthread_self();
#endif
}

void slog(const char *fmt, ...)
{
    char body[1024];
    char line[1088];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    body[sizeof(body) - 1] = 0;
    snprintf(line, sizeof(line), "[tid=%ld] %s", jni_tid(), body);
    if (g_logger) g_logger(line);
    else {
        fputs(line, stdout);
        fputc('\n', stdout);
    }
}

bool strict_mode()
{
    static int cached = -1;
    if (cached < 0) cached = access("/data/axiom/jni_strict", F_OK) == 0 ? 1 : 0;
    return cached == 1;
}

void unimplemented(const char *what, const char *cls, const char *name,
                   const char *sig)
{
    ++g_unimplemented;
    slog("JNI: UNIMPLEMENTED %s %s.%s%s", what, cls ? cls : "?", name ? name : "?",
         sig ? sig : "");
    if (strict_mode()) {
        slog("JNI: strict mode (/data/axiom/jni_strict) - stopping");
        __builtin_trap();
    }
}

// ---------------------------------------------------------------------------
// object model
// ---------------------------------------------------------------------------
constexpr uint32_t kObjMagic = 0x4a4f424au;   // "JOBJ"
constexpr uint32_t kClassMagic = 0x434c4153u; // "CLAS"
constexpr uint32_t kMethodMagic = 0x4d455448u;// "METH"
constexpr uint32_t kFieldMagic = 0x464c4421u; // "FLD!"
constexpr int kMaxClasses = 2048;
constexpr int kMaxMethods = 32768;
constexpr int kMaxFields = 8192;
constexpr int kMaxObjectFields = 32;

JNINativeInterface g_native_table;
JNIInvokeInterface g_invoke_table;
_JavaVM g_vm_obj;

// Android gives each thread its own JNIEnv; JavaVM is process-wide. Roblox
// replaces env->functions with a per-thread wrapper table and saves the
// previous table in a per-thread slot, so one shared JNIEnv would make another
// thread save a wrapper table as the original and recurse in its wrappers.
pthread_key_t g_env_key;
bool g_env_key_ok = false;
_JNIEnv g_env_fallback;

void env_key_destroy(void *p) { free(p); }

_JNIEnv *thread_env()
{
    if (!g_env_key_ok) {
        g_env_fallback.functions = &g_native_table;
        return &g_env_fallback;
    }
    _JNIEnv *e = (_JNIEnv *)pthread_getspecific(g_env_key);
    if (!e) {
        e = (_JNIEnv *)calloc(1, sizeof(_JNIEnv));
        if (!e) {
            g_env_fallback.functions = &g_native_table;
            return &g_env_fallback;
        }
        e->functions = &g_native_table;
        if (pthread_setspecific(g_env_key, e) != 0) {
            free(e);
            g_env_fallback.functions = &g_native_table;
            return &g_env_fallback;
        }
    }
    return e;
}

struct ClassInfo;
struct MethodInfo;
struct FieldInfo;

enum Kind {
    K_OBJECT = 0,
    K_STRING,
    K_ARRAY,
    K_BUFFER,
    K_LIST,
    K_MAP,
    K_ITERATOR,
    K_ENTRY,
    K_STREAM,
};

struct Object {
    uint32_t magic;
    int kind;
    ClassInfo *cls;
    jvalue fields[kMaxObjectFields];
    char *str;          // string / StringBuilder text / File path
    jchar *utf16;
    jsize utf16_len;
    void *data;         // array / buffer / stream bytes
    jsize len;
    int elem_size;
    jobject *objs;      // object array / list / map keys
    jobject *vals;      // map values
    jsize cap;
    jlong capacity;     // direct buffer
    jlong position;
};

struct MethodInfo {
    uint32_t magic;
    ClassInfo *cls;
    char *name;
    char *sig;
    void *native_fn;    // RegisterNatives
    bool is_static;
    unsigned hits;
};

struct FieldInfo {
    uint32_t magic;
    ClassInfo *cls;
    char *name;
    char *sig;
    int slot;
    bool is_static;
    jvalue static_value;
};

struct ClassInfo {
    uint32_t magic;
    char name[192];
    ClassInfo *super;
    MethodInfo *methods[96];
    int nmethods;
    FieldInfo *fields[96];
    int nfields;
};

ClassInfo g_classes[kMaxClasses];
int g_class_count = 0;
MethodInfo g_methods[kMaxMethods];
int g_method_count = 0;
FieldInfo g_fields[kMaxFields];
int g_field_count = 0;
Object *g_objects[4096];
int g_object_count = 0;

char g_asset_dir[400] = "/data/axiom/assets";

bool as_class_ptr(const void *p, ClassInfo **out)
{
    if (!p) return false;
    const ClassInfo *c = (const ClassInfo *)p;
    if (c->magic != kClassMagic) return false;
    *out = const_cast<ClassInfo *>(c);
    return true;
}

Object *as_object(jobject o)
{
    if (!o) return nullptr;
    Object *ob = (Object *)o;
    return ob->magic == kObjMagic ? ob : nullptr;
}

MethodInfo *as_method(jmethodID id)
{
    if (!id) return nullptr;
    MethodInfo *m = (MethodInfo *)id;
    return m->magic == kMethodMagic ? m : nullptr;
}

FieldInfo *as_field(jfieldID id)
{
    if (!id) return nullptr;
    FieldInfo *f = (FieldInfo *)id;
    return f->magic == kFieldMagic ? f : nullptr;
}

ClassInfo *class_get(const char *name);

ClassInfo *class_default_super(const char *name)
{
    static const struct { const char *cls, *sup; } map[] = {
        { "java/lang/String", "java/lang/Object" },
        { "java/lang/Class", "java/lang/Object" },
        { "java/lang/ClassLoader", "java/lang/Object" },
        { "java/lang/StringBuilder", "java/lang/Object" },
        { "java/lang/Thread", "java/lang/Object" },
        { "java/lang/Throwable", "java/lang/Object" },
        { "java/lang/Exception", "java/lang/Throwable" },
        { "java/lang/RuntimeException", "java/lang/Exception" },
        { "java/util/ArrayList", "java/lang/Object" },
        { "java/util/HashMap", "java/lang/Object" },
        { "java/util/Iterator", "java/lang/Object" },
        { "java/util/Map$Entry", "java/lang/Object" },
        { "java/io/File", "java/lang/Object" },
        { "java/io/InputStream", "java/lang/Object" },
        { "java/nio/ByteBuffer", "java/lang/Object" },
        { "java/nio/FloatBuffer", "java/lang/Object" },
        { "java/nio/IntBuffer", "java/lang/Object" },
        { "android/content/Context", "java/lang/Object" },
        { "android/content/ContextWrapper", "android/content/Context" },
        { "android/app/Activity", "android/content/ContextWrapper" },
        { "android/app/Application", "android/content/ContextWrapper" },
        { "android/app/Service", "android/content/ContextWrapper" },
        { "android/view/ContextThemeWrapper", "android/content/ContextWrapper" },
        { "android/view/Surface", "java/lang/Object" },
        { "android/view/SurfaceHolder", "java/lang/Object" },
        { "android/view/View", "java/lang/Object" },
        { "android/view/KeyEvent", "java/lang/Object" },
        { "android/view/MotionEvent", "java/lang/Object" },
        { "android/view/InputEvent", "java/lang/Object" },
        { "android/view/InputDevice", "java/lang/Object" },
        { "android/content/res/AssetManager", "java/lang/Object" },
        { "android/content/res/Resources", "java/lang/Object" },
        { "android/content/res/Configuration", "java/lang/Object" },
        { "android/content/pm/PackageManager", "java/lang/Object" },
        { "android/content/pm/ApplicationInfo", "java/lang/Object" },
        { "android/content/pm/PackageInfo", "java/lang/Object" },
        { "android/app/ActivityThread", "java/lang/Object" },
        { "android/os/Looper", "java/lang/Object" },
        { "android/os/Handler", "java/lang/Object" },
        { "android/os/Message", "java/lang/Object" },
        { "android/os/Bundle", "java/lang/Object" },
        { "android/os/Process", "java/lang/Object" },
        { "android/os/SystemClock", "java/lang/Object" },
        { "android/util/DisplayMetrics", "java/lang/Object" },
        { "android/util/Log", "java/lang/Object" },
        { "android/graphics/SurfaceTexture", "java/lang/Object" },
        { "android/hardware/input/InputManager", "java/lang/Object" },
        { "com/google/androidgamesdk/GameActivity", "android/app/Activity" },
        { "com/roblox/client/startup/MainGameActivity", "com/google/androidgamesdk/GameActivity" },
        { "com/roblox/client/startup/NativeHelper", "java/lang/Object" },
        { "com/roblox/engine/jni/NativeGLInterface", "java/lang/Object" },
        { "com/roblox/engine/jni/NativeGLJavaInterface", "java/lang/Object" },
        { "com/roblox/engine/jni/NativeInputInterface", "java/lang/Object" },
        { "com/roblox/engine/jni/NativeSettingsInterface", "java/lang/Object" },
        { "com/roblox/engine/jni/NativeUserJavaInterface", "java/lang/Object" },
        { "com/roblox/engine/jni/model/DeviceParams", "java/lang/Object" },
        { "com/roblox/engine/jni/model/DeviceStaticParams", "java/lang/Object" },
        { "com/roblox/engine/jni/model/PlatformParams", "java/lang/Object" },
        { "com/roblox/engine/jni/autovalue/InitParams", "java/lang/Object" },
        { "com/roblox/engine/jni/autovalue/StartAppParams", "java/lang/Object" },
        { "com/roblox/engine/jni/autovalue/StartGameParams", "java/lang/Object" },
    };
    if (strcmp(name, "java/lang/Object") == 0) return nullptr;
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); ++i)
        if (strcmp(map[i].cls, name) == 0) return class_get(map[i].sup);
    // Android framework default: everything under android/ eventually is Object.
    return class_get("java/lang/Object");
}

ClassInfo *class_get(const char *name)
{
    if (!name) name = "java/lang/Object";
    for (int i = 0; i < g_class_count; ++i)
        if (strcmp(g_classes[i].name, name) == 0) return &g_classes[i];
    if (g_class_count >= kMaxClasses) {
        slog("JNI: class table full (%d), reusing java/lang/Object for %s",
             kMaxClasses, name);
        return &g_classes[0];
    }
    ClassInfo *c = &g_classes[g_class_count++];
    memset(c, 0, sizeof(*c));
    c->magic = kClassMagic;
    snprintf(c->name, sizeof(c->name), "%s", name);
    c->super = class_default_super(name);
    return c;
}

MethodInfo *method_get(ClassInfo *c, const char *name, const char *sig, bool is_static)
{
    if (!c || !name) return nullptr;
    for (int i = 0; i < c->nmethods; ++i) {
        MethodInfo *m = c->methods[i];
        if (m->is_static == is_static && strcmp(m->name, name) == 0 &&
            strcmp(m->sig, sig ? sig : "") == 0)
            return m;
    }
    if (g_method_count >= kMaxMethods) return nullptr;
    MethodInfo *m = &g_methods[g_method_count++];
    memset(m, 0, sizeof(*m));
    m->magic = kMethodMagic;
    m->cls = c;
    m->name = strdup(name);
    m->sig = strdup(sig ? sig : "");
    m->is_static = is_static;
    if (c->nmethods < (int)(sizeof(c->methods) / sizeof(c->methods[0])))
        c->methods[c->nmethods++] = m;
    return m;
}

FieldInfo *field_get(ClassInfo *c, const char *name, const char *sig, bool is_static)
{
    if (!c || !name) return nullptr;
    for (int i = 0; i < c->nfields; ++i) {
        FieldInfo *f = c->fields[i];
        if (f->is_static == is_static && strcmp(f->name, name) == 0) return f;
    }
    if (g_field_count >= kMaxFields) return nullptr;
    FieldInfo *f = &g_fields[g_field_count++];
    memset(f, 0, sizeof(*f));
    f->magic = kFieldMagic;
    f->cls = c;
    f->name = strdup(name);
    f->sig = strdup(sig ? sig : "");
    f->is_static = is_static;
    f->slot = c->nfields;
    if (c->nfields < (int)(sizeof(c->fields) / sizeof(c->fields[0])))
        c->fields[c->nfields++] = f;
    return f;
}

Object *object_new(ClassInfo *c, Kind kind)
{
    Object *o = (Object *)calloc(1, sizeof(Object));
    if (!o) return nullptr;
    o->magic = kObjMagic;
    if (kind == K_OBJECT && c) {
        if (!strcmp(c->name, "java/util/ArrayList")) kind = K_LIST;
        else if (!strcmp(c->name, "java/util/HashMap")) kind = K_MAP;
        else if (!strcmp(c->name, "java/lang/String")) kind = K_STRING;
    }
    o->kind = kind;
    o->cls = c;
    if (g_object_count < (int)(sizeof(g_objects) / sizeof(g_objects[0])))
        g_objects[g_object_count++] = o;
    return o;
}

jclass class_handle(ClassInfo *c) { return (jclass)c; }

jvalue val_i(jint v) { jvalue x; memset(&x, 0, sizeof(x)); x.i = v; return x; }
jvalue val_j(jlong v) { jvalue x; memset(&x, 0, sizeof(x)); x.j = v; return x; }
jvalue val_z(jboolean v) { jvalue x; memset(&x, 0, sizeof(x)); x.z = v; return x; }
jvalue val_f(jfloat v) { jvalue x; memset(&x, 0, sizeof(x)); x.f = v; return x; }
jvalue val_l(jobject v) { jvalue x; memset(&x, 0, sizeof(x)); x.l = v; return x; }

jvalue zero_for_sig(const char *sig)
{
    jvalue v;
    memset(&v, 0, sizeof(v));
    if (!sig) return v;
    const char *r = strchr(sig, ')');
    if (r) ++r; else r = sig;
    switch (*r) {
    case 'F': v.f = 0.0f; break;
    case 'D': v.d = 0.0; break;
    default: v.j = 0; break;
    }
    return v;
}

jobject new_string_impl(const char *s)
{
    Object *o = object_new(class_get("java/lang/String"), K_STRING);
    if (!o) return nullptr;
    o->str = strdup(s ? s : "");
    return (jobject)o;
}

jstring new_string_utf(const char *s) { return (jstring)new_string_impl(s); }

const char *string_text(jstring s)
{
    Object *o = as_object((jobject)s);
    if (o && o->kind == K_STRING) return o->str ? o->str : "";
    if (o && o->str) return o->str;
    return "";
}

void ensure_utf16(Object *o)
{
    if (!o || o->utf16 || !o->str) return;
    size_t n = strlen(o->str);
    o->utf16 = (jchar *)calloc(n + 1, sizeof(jchar));
    if (!o->utf16) return;
    for (size_t i = 0; i < n; ++i) o->utf16[i] = (jchar)(unsigned char)o->str[i];
    o->utf16_len = (jsize)n;
}

Object *object_array_new(jsize len)
{
    Object *o = object_new(class_get("[Ljava/lang/Object;"), K_ARRAY);
    if (!o) return nullptr;
    o->len = len;
    o->elem_size = (int)sizeof(jobject);
    o->objs = (jobject *)calloc((size_t)(len > 0 ? len : 1), sizeof(jobject));
    return o;
}

Object *string_array_new(jsize len)
{
    Object *o = object_new(class_get("[Ljava/lang/String;"), K_ARRAY);
    if (!o) return nullptr;
    o->len = len;
    o->elem_size = (int)sizeof(jobject);
    o->objs = (jobject *)calloc((size_t)(len > 0 ? len : 1), sizeof(jobject));
    return o;
}

Object *primitive_array_new(const char *cls, jsize len, int elem)
{
    Object *o = object_new(class_get(cls), K_ARRAY);
    if (!o) return nullptr;
    o->len = len;
    o->elem_size = elem;
    o->data = calloc((size_t)(len > 0 ? len : 1), (size_t)elem);
    return o;
}

void populate_defaults(Object *o);
jobject ensure_native_helper(Object *activity);

// ---------------------------------------------------------------------------
// argument marshalling
// ---------------------------------------------------------------------------
int read_va(MethodInfo *m, va_list ap, jvalue *out)
{
    if (!m || !m->sig) return 0;
    const char *p = strchr(m->sig, '(');
    if (!p) return 0;
    ++p;
    int n = 0;
    while (*p && *p != ')' && n < 32) {
        jvalue *o = &out[n++];
        switch (*p) {
        case 'Z': o->z = (jboolean)va_arg(ap, int); ++p; break;
        case 'B': o->b = (jbyte)va_arg(ap, int); ++p; break;
        case 'C': o->c = (jchar)va_arg(ap, int); ++p; break;
        case 'S': o->s = (jshort)va_arg(ap, int); ++p; break;
        case 'I': o->i = va_arg(ap, jint); ++p; break;
        case 'J': o->j = va_arg(ap, jlong); ++p; break;
        case 'F': o->f = (jfloat)va_arg(ap, double); ++p; break;
        case 'D': o->d = va_arg(ap, double); ++p; break;
        case 'L':
            o->l = va_arg(ap, jobject);
            while (*p && *p != ';') ++p;
            if (*p == ';') ++p;
            break;
        case '[':
            o->l = va_arg(ap, jobject);
            ++p;
            while (*p == '[') ++p;
            if (*p == 'L') { while (*p && *p != ';') ++p; if (*p == ';') ++p; }
            else if (*p) ++p;
            break;
        default: ++p; break;
        }
    }
    return n;
}

// A native registered by the game: call it with integer/pointer arguments only.
// Floating-point arguments would need the XMM registers and are refused loudly.
typedef uint64_t (*native_int_fn)(uint64_t, uint64_t, uint64_t, uint64_t,
                                  uint64_t, uint64_t, uint64_t, uint64_t,
                                  uint64_t, uint64_t, uint64_t, uint64_t,
                                  uint64_t, uint64_t, uint64_t, uint64_t,
                                  uint64_t, uint64_t);

bool sig_has_fp(const char *sig)
{
    const char *p = sig ? strchr(sig, '(') : nullptr;
    if (!p) return false;
    for (++p; *p && *p != ')'; ++p) {
        if (*p == 'F' || *p == 'D') return true;
        if (*p == 'L') { while (*p && *p != ';') ++p; }
        else if (*p == '[') { while (*p == '[') ++p; if (*p == 'L') while (*p && *p != ';') ++p; }
    }
    return false;
}

jvalue call_native_int(JNIEnv *e, jobject self, MethodInfo *m, const jvalue *a, int n)
{
    jvalue r;
    memset(&r, 0, sizeof(r));
    if (!m || !m->native_fn) return r;
    if (sig_has_fp(m->sig)) {
        slog("JNI: native %s.%s%s has floating-point arguments: not callable yet",
             m->cls->name, m->name, m->sig);
        return r;
    }
    uint64_t regs[18];
    regs[0] = (uint64_t)(uintptr_t)e;
    regs[1] = (uint64_t)(uintptr_t)self;
    for (int i = 0; i < n && i < 16; ++i) regs[2 + i] = (uint64_t)a[i].j;
    uint64_t ret = ((native_int_fn)m->native_fn)(
        regs[0], regs[1], regs[2], regs[3], regs[4], regs[5], regs[6], regs[7],
        regs[8], regs[9], regs[10], regs[11], regs[12], regs[13], regs[14],
        regs[15], regs[16], regs[17]);
    const char *ret_sig = m->sig ? strchr(m->sig, ')') : nullptr;
    char t = ret_sig ? ret_sig[1] : 'V';
    switch (t) {
    case 'L': case '[': r.l = (jobject)(uintptr_t)ret; break;
    case 'Z': r.z = (jboolean)ret; break;
    case 'B': r.b = (jbyte)ret; break;
    case 'C': r.c = (jchar)ret; break;
    case 'S': r.s = (jshort)ret; break;
    case 'I': r.i = (jint)ret; break;
    case 'J': r.j = (jlong)ret; break;
    case 'F': case 'D':
        slog("JNI: native %s.%s%s returns a floating-point value: not captured",
             m->cls->name, m->name, m->sig);
        break;
    default: break;
    }
    return r;
}

// ---------------------------------------------------------------------------
// built-in Java behaviour
// ---------------------------------------------------------------------------
jvalue invoke(JNIEnv *e, jobject self, MethodInfo *m, const jvalue *a, int n,
              bool is_static);

void append_text(Object *sb, const char *text)
{
    if (!sb) return;
    size_t old = sb->str ? strlen(sb->str) : 0;
    size_t add = strlen(text ? text : "");
    char *p = (char *)realloc(sb->str, old + add + 1);
    if (!p) return;
    if (add) memcpy(p + old, text, add);
    p[old + add] = 0;
    sb->str = p;
    free(sb->utf16);
    sb->utf16 = nullptr;
    sb->utf16_len = 0;
}

const char *arg_text(const jvalue *a, int i)
{
    if (!a) return "";
    Object *o = as_object(a[i].l);
    if (o && (o->kind == K_STRING || o->str)) return o->str ? o->str : "";
    return "";
}

void list_add(Object *list, jobject v)
{
    if (!list) return;
    if (list->len >= list->cap) {
        jsize nc = list->cap ? list->cap * 2 : 16;
        jobject *p = (jobject *)realloc(list->objs, (size_t)nc * sizeof(jobject));
        if (!p) return;
        list->objs = p;
        list->cap = nc;
    }
    list->objs[list->len++] = v;
}

void map_put(Object *map, jobject k, jobject v)
{
    if (!map) return;
    for (jsize i = 0; i < map->len; ++i)
        if (map->objs[i] == k) {
            map->vals[i] = v;
            return;
        }
    if (map->len >= map->cap) {
        jsize nc = map->cap ? map->cap * 2 : 16;
        jobject *nk = (jobject *)realloc(map->objs, (size_t)nc * sizeof(jobject));
        if (!nk) return;
        map->objs = nk;
        jobject *nv = (jobject *)realloc(map->vals, (size_t)nc * sizeof(jobject));
        if (!nv) return;
        map->vals = nv;
        map->cap = nc;
    }
    map->objs[map->len] = k;
    map->vals[map->len] = v;
    ++map->len;
}

jobject map_get(Object *map, jobject k)
{
    if (!map) return nullptr;
    for (jsize i = 0; i < map->len; ++i)
        if (map->objs[i] == k) return map->vals[i];
    return nullptr;
}

bool class_is_sub(const ClassInfo *sub, const ClassInfo *base)
{
    for (const ClassInfo *c = sub; c; c = c->super)
        if (c == base || strcmp(c->name, base->name) == 0) return true;
    return false;
}

void set_named(Object *o, const char *name, jvalue v);

jvalue invoke_builtin(JNIEnv *e, jobject self, MethodInfo *m, const jvalue *a, int n)
{
    const char *cls = m->cls ? m->cls->name : "";
    const char *name = m->name;
    const char *sig = m->sig;
    Object *o = as_object(self);
    jvalue r;
    memset(&r, 0, sizeof(r));

    if (!strcmp(name, "toString")) {
        if (o && o->kind == K_STRING) return val_l(self);
        if (o && o->str) return val_l(new_string_impl(o->str));
        if (o && o->cls) return val_l(new_string_impl(o->cls->name));
        return val_l(new_string_impl("Object"));
    }
    if (!strcmp(name, "hashCode")) {
        uintptr_t x = (uintptr_t)self;
        if (o && o->str) x = (uintptr_t)o->str;
        r = val_i((jint)((x >> 4) ^ (x >> 12)));
        return r;
    }
    if (!strcmp(name, "equals")) {
        if (o && o->kind == K_STRING) return val_z(strcmp(o->str ? o->str : "", arg_text(a, 0)) == 0);
        return val_z(self == (a ? a[0].l : nullptr));
    }
    if (!strcmp(name, "getClass")) {
        if (o && o->cls) return val_l((jobject)o->cls);
        return val_l((jobject)class_get("java/lang/Object"));
    }

    // ---- String / StringBuilder ------------------------------------------
    if (o && o->kind == K_STRING) {
        const char *s = o->str ? o->str : "";
        if (!strcmp(name, "length")) return val_i((jint)strlen(s));
        if (!strcmp(name, "isEmpty")) return val_z(s[0] == 0);
        if (!strcmp(name, "charAt")) {
            char one[2] = { 0, 0 };
            if (a && a[0].i >= 0 && a[0].i < (jint)strlen(s)) one[0] = s[a[0].i];
            return val_l(new_string_impl(one));
        }
        if (!strcmp(name, "indexOf")) {
            const char *what = n > 0 ? arg_text(a, 0) : "";
            const char *p = strstr(s, what);
            return val_i(p ? (jint)(p - s) : -1);
        }
        if (!strcmp(name, "startsWith")) return val_z(strncmp(s, arg_text(a, 0), strlen(arg_text(a, 0))) == 0);
        if (!strcmp(name, "endsWith")) {
            const char *w = arg_text(a, 0);
            size_t ls = strlen(s), lw = strlen(w);
            return val_z(lw <= ls && strcmp(s + ls - lw, w) == 0);
        }
        if (!strcmp(name, "contains")) return val_z(strstr(s, arg_text(a, 0)) != nullptr);
        if (!strcmp(name, "equalsIgnoreCase")) return val_z(strcasecmp(s, arg_text(a, 0)) == 0);
        if (!strcmp(name, "substring")) {
            jint b = n > 0 ? a[0].i : 0;
            jint len = (jint)strlen(s);
            jint end = n > 1 ? a[1].i : len;
            if (b < 0) b = 0;
            if (end > len) end = len;
            if (end < b) end = b;
            char *t = (char *)malloc((size_t)(end - b) + 1);
            if (!t) return val_l(nullptr);
            memcpy(t, s + b, (size_t)(end - b));
            t[end - b] = 0;
            jobject js = new_string_impl(t);
            free(t);
            return val_l(js);
        }
        if (!strcmp(name, "toLowerCase")) {
            char *t = strdup(s);
            for (char *p = t; p && *p; ++p) if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
            jobject js = new_string_impl(t ? t : s);
            free(t);
            return val_l(js);
        }
        if (!strcmp(name, "toUpperCase")) {
            char *t = strdup(s);
            for (char *p = t; p && *p; ++p) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
            jobject js = new_string_impl(t ? t : s);
            free(t);
            return val_l(js);
        }
        if (!strcmp(name, "getBytes")) {
            Object *arr = primitive_array_new("[B", (jsize)strlen(s), 1);
            if (arr) memcpy(arr->data, s, strlen(s));
            return val_l((jobject)arr);
        }
        if (!strcmp(name, "trim")) {
            const char *b = s;
            while (*b == ' ' || *b == '\t' || *b == '\n' || *b == '\r') ++b;
            const char *end = b + strlen(b);
            while (end > b && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\n' || end[-1] == '\r')) --end;
            char *t = (char *)malloc((size_t)(end - b) + 1);
            if (!t) return val_l(nullptr);
            memcpy(t, b, (size_t)(end - b));
            t[end - b] = 0;
            jobject js = new_string_impl(t);
            free(t);
            return val_l(js);
        }
    }

    if (o && o->cls && !strcmp(o->cls->name, "java/lang/StringBuilder")) {
        if (!strcmp(name, "<init>")) {
            if (n > 0 && a[0].l) append_text(o, arg_text(a, 0));
            return r;
        }
        if (!strcmp(name, "append")) {
            char t[64];
            const char *p = strchr(sig, ')');
            char kind = (p && p > sig) ? sig[1] : ' ';
            if (n <= 0) append_text(o, "null");
            else if (kind == 'I' || kind == 'S' || kind == 'B') { snprintf(t, sizeof(t), "%d", a[0].i); append_text(o, t); }
            else if (kind == 'J') { snprintf(t, sizeof(t), "%lld", (long long)a[0].j); append_text(o, t); }
            else if (kind == 'Z') append_text(o, a[0].z ? "true" : "false");
            else if (kind == 'C') { t[0] = (char)a[0].c; t[1] = 0; append_text(o, t); }
            else if (kind == 'F') { snprintf(t, sizeof(t), "%g", (double)a[0].f); append_text(o, t); }
            else if (kind == 'D') { snprintf(t, sizeof(t), "%g", a[0].d); append_text(o, t); }
            else append_text(o, arg_text(a, 0));
            return val_l(self);
        }
        if (!strcmp(name, "length")) return val_i((jint)(o->str ? strlen(o->str) : 0));
        if (!strcmp(name, "setLength")) {
            if (o->str) {
                size_t want = a && a[0].i > 0 ? (size_t)a[0].i : 0;
                if (want < strlen(o->str)) o->str[want] = 0;
            }
            return r;
        }
        if (!strcmp(name, "reverse")) {
            if (o->str) {
                size_t l = strlen(o->str);
                for (size_t i = 0; i < l / 2; ++i) {
                    char c = o->str[i];
                    o->str[i] = o->str[l - 1 - i];
                    o->str[l - 1 - i] = c;
                }
            }
            return val_l(self);
        }
    }

    // ---- ArrayList / List -------------------------------------------------
    if (o && o->kind == K_LIST) {
        if (!strcmp(name, "<init>")) return r;
        if (!strcmp(name, "add")) { list_add(o, n > 0 ? a[0].l : nullptr); return val_z(1); }
        if (!strcmp(name, "get")) return val_l(o && a && a[0].i >= 0 && a[0].i < o->len ? o->objs[a[0].i] : nullptr);
        if (!strcmp(name, "size")) return val_i(o->len);
        if (!strcmp(name, "isEmpty")) return val_z(o->len == 0);
        if (!strcmp(name, "clear")) { o->len = 0; return r; }
        if (!strcmp(name, "remove")) {
            jint idx = a ? a[0].i : -1;
            if (idx >= 0 && idx < o->len) {
                jobject old = o->objs[idx];
                memmove(o->objs + idx, o->objs + idx + 1, (size_t)(o->len - idx - 1) * sizeof(jobject));
                --o->len;
                return val_l(old);
            }
            return r;
        }
        if (!strcmp(name, "iterator")) {
            Object *it = object_new(class_get("java/util/Iterator"), K_ITERATOR);
            if (it) { it->objs = o->objs; it->len = o->len; it->position = 0; }
            return val_l((jobject)it);
        }
        if (!strcmp(name, "toArray")) {
            Object *arr = object_array_new(o->len);
            if (arr) for (jsize i = 0; i < o->len; ++i) arr->objs[i] = o->objs[i];
            return val_l((jobject)arr);
        }
    }

    // ---- Iterator ---------------------------------------------------------
    if (o && o->kind == K_ITERATOR) {
        if (!strcmp(name, "hasNext")) return val_z(o->position < o->len);
        if (!strcmp(name, "next"))
            return val_l(o->position < o->len ? o->objs[o->position++] : nullptr);
        if (!strcmp(name, "remove")) return r;
    }

    // ---- HashMap / Map ----------------------------------------------------
    if (o && o->kind == K_MAP) {
        if (!strcmp(name, "<init>")) return r;
        if (!strcmp(name, "put")) {
            jobject old = map_get(o, n > 0 ? a[0].l : nullptr);
            map_put(o, n > 0 ? a[0].l : nullptr, n > 1 ? a[1].l : nullptr);
            return val_l(old);
        }
        if (!strcmp(name, "get")) return val_l(map_get(o, n > 0 ? a[0].l : nullptr));
        if (!strcmp(name, "containsKey")) {
            for (jsize i = 0; i < o->len; ++i) if (o->objs[i] == (n > 0 ? a[0].l : nullptr)) return val_z(1);
            return val_z(0);
        }
        if (!strcmp(name, "size")) return val_i(o->len);
        if (!strcmp(name, "isEmpty")) return val_z(o->len == 0);
        if (!strcmp(name, "keySet")) {
            Object *l = object_new(class_get("java/util/ArrayList"), K_LIST);
            if (l) for (jsize i = 0; i < o->len; ++i) list_add(l, o->objs[i]);
            return val_l((jobject)l);
        }
        if (!strcmp(name, "entrySet")) {
            Object *l = object_new(class_get("java/util/ArrayList"), K_LIST);
            if (l) for (jsize i = 0; i < o->len; ++i) {
                Object *en = object_new(class_get("java/util/Map$Entry"), K_ENTRY);
                if (en) { en->objs = (jobject *)calloc(2, sizeof(jobject)); en->objs[0] = o->objs[i]; en->objs[1] = o->vals[i]; en->len = 2; }
                list_add(l, (jobject)en);
            }
            return val_l((jobject)l);
        }
    }
    if (o && o->kind == K_ENTRY) {
        if (!strcmp(name, "getKey")) return val_l(o->objs ? o->objs[0] : nullptr);
        if (!strcmp(name, "getValue")) return val_l(o->objs ? o->objs[1] : nullptr);
    }

    // ---- Class / ClassLoader ---------------------------------------------
    if (o && o->magic == kClassMagic) {
        ClassInfo *c = (ClassInfo *)o;
        if (!strcmp(name, "getName") || !strcmp(name, "getCanonicalName")) {
            char tmp[256];
            snprintf(tmp, sizeof(tmp), "%s", c->name);
            for (char *p = tmp; *p; ++p) if (*p == '/') *p = '.';
            return val_l(new_string_impl(tmp));
        }
        if (!strcmp(name, "getSimpleName")) {
            const char *p = strrchr(c->name, '/');
            return val_l(new_string_impl(p ? p + 1 : c->name));
        }
        if (!strcmp(name, "isInstance")) {
            Object *x = as_object(n > 0 ? a[0].l : nullptr);
            return val_z(x && x->cls && class_is_sub(x->cls, c));
        }
        if (!strcmp(name, "isAssignableFrom")) {
            ClassInfo *other = nullptr;
            return val_z(as_class_ptr(n > 0 ? a[0].l : nullptr, &other) && class_is_sub(other, c));
        }
        if (!strcmp(name, "forName")) {
            char tmp[256];
            snprintf(tmp, sizeof(tmp), "%s", arg_text(a, 0));
            for (char *p = tmp; *p; ++p) if (*p == '.') *p = '/';
            return val_l((jobject)class_get(tmp));
        }
        if (!strcmp(name, "getClassLoader")) return val_l((jobject)class_get("java/lang/ClassLoader"));
    }
    if (o && o->cls && !strcmp(o->cls->name, "java/lang/ClassLoader")) {
        if (!strcmp(name, "loadClass")) {
            char tmp[256];
            snprintf(tmp, sizeof(tmp), "%s", arg_text(a, 0));
            for (char *p = tmp; *p; ++p) if (*p == '.') *p = '/';
            return val_l((jobject)class_get(tmp));
        }
        if (!strcmp(name, "getResourceAsStream")) return val_l(nullptr);
        if (!strcmp(name, "findLibrary")) return val_l(new_string_impl(""));
    }

    // ---- File -------------------------------------------------------------
    if (o && o->cls && !strcmp(o->cls->name, "java/io/File")) {
        if (!strcmp(name, "<init>")) {
            if (n > 0 && a[0].l) {
                Object *base = as_object(a[0].l);
                if (base && base->str && n > 1) {
                    char tmp[512];
                    snprintf(tmp, sizeof(tmp), "%s/%s", base->str, arg_text(a, 1));
                    o->str = strdup(tmp);
                } else o->str = strdup(arg_text(a, 0));
            }
            return r;
        }
        if (!strcmp(name, "getAbsolutePath") || !strcmp(name, "getPath") ||
            !strcmp(name, "getCanonicalPath")) return val_l(new_string_impl(o->str ? o->str : ""));
        if (!strcmp(name, "getName")) {
            const char *p = o->str ? strrchr(o->str, '/') : nullptr;
            return val_l(new_string_impl(p ? p + 1 : (o->str ? o->str : "")));
        }
        if (!strcmp(name, "getParent")) {
            char tmp[512];
            snprintf(tmp, sizeof(tmp), "%s", o->str ? o->str : "");
            char *p = strrchr(tmp, '/');
            if (p) *p = 0;
            return val_l(new_string_impl(tmp));
        }
        if (!strcmp(name, "exists")) {
            struct stat st;
            return val_z(o->str && stat(o->str, &st) == 0);
        }
        if (!strcmp(name, "isDirectory")) {
            struct stat st;
            return val_z(o->str && stat(o->str, &st) == 0 && S_ISDIR(st.st_mode));
        }
        if (!strcmp(name, "isFile")) {
            struct stat st;
            return val_z(o->str && stat(o->str, &st) == 0 && S_ISREG(st.st_mode));
        }
        if (!strcmp(name, "length")) {
            struct stat st;
            return val_j(o->str && stat(o->str, &st) == 0 ? (jlong)st.st_size : 0);
        }
        if (!strcmp(name, "mkdir") || !strcmp(name, "mkdirs")) {
            if (!o->str) return val_z(0);
            char tmp[512];
            snprintf(tmp, sizeof(tmp), "%s", o->str);
            for (char *p = tmp + 1; *p; ++p) if (*p == '/') { *p = 0; mkdir(tmp, 0777); *p = '/'; }
            return val_z(mkdir(tmp, 0777) == 0 || errno == EEXIST);
        }
        if (!strcmp(name, "delete")) return val_z(o->str && remove(o->str) == 0);
        if (!strcmp(name, "canRead")) return val_z(o->str && access(o->str, R_OK) == 0);
        if (!strcmp(name, "canWrite")) return val_z(o->str && access(o->str, W_OK) == 0);
        if (!strcmp(name, "createNewFile")) {
            int fd = o->str ? open(o->str, O_CREAT | O_EXCL | O_WRONLY, 0644) : -1;
            if (fd >= 0) { close(fd); return val_z(1); }
            return val_z(0);
        }
        if (!strcmp(name, "listFiles") || !strcmp(name, "list")) {
            DIR *d = o->str ? opendir(o->str) : nullptr;
            if (!d) return val_l(nullptr);
            Object *arr = object_array_new(0);
            struct dirent *de;
            while ((de = readdir(d))) {
                if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
                char tmp[600];
                snprintf(tmp, sizeof(tmp), "%s/%s", o->str, de->d_name);
                Object *f = object_new(class_get("java/io/File"), K_OBJECT);
                if (f) f->str = strdup(tmp);
                if (arr && f) {
                    jobject *p = (jobject *)realloc(arr->objs, (size_t)(arr->len + 1) * sizeof(jobject));
                    if (p) { arr->objs = p; arr->objs[arr->len++] = (jobject)f; }
                }
            }
            closedir(d);
            return val_l((jobject)arr);
        }
    }

    // ---- AssetManager / InputStream --------------------------------------
    if (o && o->cls && !strcmp(o->cls->name, "android/content/res/AssetManager")) {
        if (!strcmp(name, "open")) {
            char path[700];
            snprintf(path, sizeof(path), "%s/%s", g_asset_dir, arg_text(a, 0));
            FILE *f = fopen(path, "rb");
            if (!f) { slog("JNI: AssetManager.open(%s) failed errno=%d", path, errno); return val_l(nullptr); }
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            fseek(f, 0, SEEK_SET);
            Object *s = object_new(class_get("java/io/InputStream"), K_STREAM);
            if (s && sz >= 0) {
                s->data = malloc((size_t)sz);
                s->len = (jsize)sz;
                if (s->data && fread(s->data, 1, (size_t)sz, f) != (size_t)sz) s->len = 0;
            }
            fclose(f);
            if (s) slog("JNI: AssetManager.open(%s) -> %d bytes", arg_text(a, 0), s->len);
            return val_l((jobject)s);
        }
        if (!strcmp(name, "list")) {
            char path[700];
            snprintf(path, sizeof(path), "%s/%s", g_asset_dir, arg_text(a, 0));
            DIR *d = opendir(path);
            Object *arr = object_array_new(0);
            if (d) {
                struct dirent *de;
                while ((de = readdir(d))) {
                    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
                    jobject s = new_string_impl(de->d_name);
                    if (arr && s) {
                        jobject *p = (jobject *)realloc(arr->objs, (size_t)(arr->len + 1) * sizeof(jobject));
                        if (p) { arr->objs = p; arr->objs[arr->len++] = s; }
                    }
                }
                closedir(d);
            }
            return val_l((jobject)arr);
        }
        if (!strcmp(name, "openFd")) return val_l(nullptr);
        if (!strcmp(name, "close")) return r;
    }
    if (o && o->kind == K_STREAM) {
        if (!strcmp(name, "read")) {
            if (n >= 3) {
                Object *arr = as_object(a[0].l);
                jint off = a[1].i, want = a[2].i;
                if (!arr || !arr->data) return val_i(-1);
                jint left = o->len - (jint)o->position;
                if (left <= 0) return val_i(-1);
                jint take = want < left ? want : left;
                if (off + take > arr->len) take = arr->len - off;
                if (take <= 0) return val_i(0);
                memcpy((char *)arr->data + off, (char *)o->data + o->position, (size_t)take);
                o->position += take;
                return val_i(take);
            }
            Object *arr = n > 0 ? as_object(a[0].l) : nullptr;
            if (!arr || !arr->data) return val_i(-1);
            jint left = o->len - (jint)o->position;
            if (left <= 0) return val_i(-1);
            jint take = left < arr->len ? left : arr->len;
            memcpy(arr->data, (char *)o->data + o->position, (size_t)take);
            o->position += take;
            return val_i(take);
        }
        if (!strcmp(name, "available")) return val_i(o->len - (jint)o->position);
        if (!strcmp(name, "close")) return r;
        if (!strcmp(name, "skip")) {
            jlong nskip = a ? a[0].j : 0;
            jlong left = o->len - o->position;
            if (nskip > left) nskip = left;
            if (nskip < 0) nskip = 0;
            o->position += nskip;
            return val_j(nskip);
        }
    }

    // ---- ByteBuffer / FloatBuffer / IntBuffer ----------------------------
    if (o && o->kind == K_BUFFER) {
        if (!strcmp(name, "capacity")) return val_i((jint)o->capacity);
        if (!strcmp(name, "limit") || !strcmp(name, "position")) {
            if (n == 0) return val_i((jint)(!strcmp(name, "limit") ? o->capacity : o->position));
            if (!strcmp(name, "position")) o->position = a[0].i;
            return val_l(self);
        }
        if (!strcmp(name, "remaining")) return val_i((jint)(o->capacity - o->position));
        if (!strcmp(name, "order")) return val_l(self);
        if (!strcmp(name, "clear")) { o->position = 0; return val_l(self); }
        if (!strcmp(name, "rewind")) { o->position = 0; return val_l(self); }
        if (!strcmp(name, "flip")) { o->capacity = o->position; o->position = 0; return val_l(self); }
        if (!strcmp(name, "asFloatBuffer") || !strcmp(name, "asIntBuffer") ||
            !strcmp(name, "asShortBuffer")) {
            Object *b = object_new(class_get("java/nio/FloatBuffer"), K_BUFFER);
            if (b) { b->data = o->data; b->capacity = o->capacity; }
            return val_l((jobject)b);
        }
        if (!strcmp(name, "put")) {
            if (n >= 1 && o->data) {
                if (a[0].l) {
                    Object *src = as_object(a[0].l);
                    if (src && src->data) {
                        size_t bytes = (size_t)src->len * (size_t)(src->elem_size > 0 ? src->elem_size : 1);
                        if (o->position + (jlong)bytes <= o->capacity) {
                            memcpy((char *)o->data + o->position, src->data, bytes);
                            o->position += (jlong)bytes;
                        }
                    }
                } else {
                    if (o->position + 4 <= o->capacity) {
                        memcpy((char *)o->data + o->position, &a[0].i, 4);
                        o->position += 4;
                    }
                }
            }
            return val_l(self);
        }
        if (!strcmp(name, "get")) {
            if (n >= 1 && o->data) {
                Object *dst = as_object(a[0].l);
                if (dst && dst->data) {
                    size_t bytes = (size_t)dst->len * (size_t)(dst->elem_size > 0 ? dst->elem_size : 1);
                    if (o->position + (jlong)bytes <= o->capacity) {
                        memcpy(dst->data, (char *)o->data + o->position, bytes);
                        o->position += (jlong)bytes;
                    }
                }
            }
            return val_l(self);
        }
    }

    // ---- System -----------------------------------------------------------
    if (!strcmp(cls, "java/lang/System")) {
        if (!strcmp(name, "currentTimeMillis")) {
            struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
            return val_j((jlong)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
        }
        if (!strcmp(name, "nanoTime")) {
            struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
            return val_j((jlong)ts.tv_sec * 1000000000LL + ts.tv_nsec);
        }
        if (!strcmp(name, "getProperty")) return val_l(new_string_impl(""));
        if (!strcmp(name, "getenv")) return val_l(new_string_impl(""));
        if (!strcmp(name, "getenv") || !strcmp(name, "loadLibrary") || !strcmp(name, "load")) return r;
        if (!strcmp(name, "identityHashCode")) return val_i((jint)((uintptr_t)a[0].l >> 4));
        if (!strcmp(name, "arraycopy")) {
            Object *src = as_object(a[0].l), *dst = as_object(a[3].l);
            if (src && dst && src->data && dst->data) {
                size_t es = (size_t)(src->elem_size > 0 ? src->elem_size : 1);
                memcpy((char *)dst->data + (size_t)a[3].i * es,
                       (char *)src->data + (size_t)a[1].i * es, (size_t)a[2].i * es);
            }
            return r;
        }
    }

    // ---- Android locales -------------------------------------------------
    // GameActivity's locale cache (SDK >= 24) calls
    // Configuration.getLocales(), then LocaleList.size()/get(i), then
    // Locale.getLanguage()/getScript()/getCountry()/getVariant() and passes
    // each result straight to GetStringUTFChars + strlen without null checks.
    // Provide the same default locale the Android shims report (en-US).
    if (o && o->cls && !strcmp(o->cls->name, "android/content/res/Configuration") &&
        !strcmp(name, "getLocales")) {
        Object *list = object_new(class_get("android/os/LocaleList"), K_LIST);
        if (!list) return val_l(nullptr);
        Object *locale = object_new(class_get("java/util/Locale"), K_OBJECT);
        list_add(list, (jobject)locale);
        return val_l((jobject)list);
    }
    if (o && o->cls && !strcmp(o->cls->name, "java/util/Locale")) {
        if (!strcmp(name, "getLanguage")) return val_l(new_string_impl("en"));
        if (!strcmp(name, "getScript")) return val_l(new_string_impl(""));
        if (!strcmp(name, "getCountry")) return val_l(new_string_impl("US"));
        if (!strcmp(name, "getVariant")) return val_l(new_string_impl(""));
    }

    // ---- GameTextInput State / InputConnection ---------------------------
    // Native State creation resolves State.<init>(String;IIII)V and calls
    // it via NewObject; the Java fields are then read back with Get*Field.
    if (o && o->cls && !strcmp(o->cls->name, "com/google/androidgamesdk/gametextinput/State")) {
        if (!strcmp(name, "<init>")) {
            jobject text = (n > 0 && a[0].l) ? a[0].l : new_string_impl("");
            set_named(o, "text", val_l(text));
            set_named(o, "selectionStart", val_i(n > 1 ? a[1].i : 0));
            set_named(o, "selectionEnd", val_i(n > 2 ? a[2].i : 0));
            set_named(o, "composingRegionStart", val_i(n > 3 ? a[3].i : 0));
            set_named(o, "composingRegionEnd", val_i(n > 4 ? a[4].i : 0));
            return r;
        }
    }
    if (o && o->cls && !strcmp(o->cls->name, "com/google/androidgamesdk/gametextinput/InputConnection")) {
        if (!strcmp(name, "setState") || !strcmp(name, "setSoftKeyboardActive") ||
            !strcmp(name, "restartInput"))
            return r;
    }

    // ---- Roblox startup: MainGameActivity / NativeHelper ---------------
    if (o && o->cls && !strcmp(o->cls->name, "com/roblox/client/startup/MainGameActivity")) {
        if (!strcmp(name, "getNativeHelper")) {
            return val_l(ensure_native_helper(o));
        }
        if (!strcmp(name, "bootstrapTheApp")) {
            ++g_bootstrap_requests;
            // The real Java method logs "Unpack assets in a background thread.",
            // submits Loj/k0 to a single-thread ExecutorService and returns
            // immediately.  Axiom has no ART/Kotlin executor, so record the
            // request and return without synchronously fabricating InitParams
            // or invoking nativeAppBridgeSetInitParams.
            slog("JNI: MainGameActivity.bootstrapTheApp: async asset unpack requested "
                 "(executor not run; InitParams not fabricated)");
            return r;
        }
    }
    if (o && o->cls && !strcmp(o->cls->name, "com/roblox/client/startup/NativeHelper")) {
        if (!strcmp(name, "<init>")) return r;
        if (!strcmp(name, "gameActivity_getShellFlagKeys")) {
            // Java builds this from the client flag map (Lnh/a.a).  No shell
            // flags have been loaded at this layer, so the truthful result is
            // an empty String[].
            return val_l((jobject)string_array_new(0));
        }
        if (!strcmp(name, "gameActivity_onFlagsLoaded")) {
            Object *buf = n > 0 ? as_object(a[0].l) : nullptr;
            jlong bytes = 0;
            if (buf && buf->kind == K_BUFFER) {
                bytes = buf->capacity - buf->position;
                if (bytes < 0) bytes = 0;
                // CharsetDecoder.decode consumes the remaining buffer.  We do
                // not parse the JSON or invent client flags here.
                buf->position = buf->capacity;
            }
            slog("JNI: NativeHelper.gameActivity_onFlagsLoaded: received %lld byte(s) "
                 "(no ART JSON/flag application in fake JNI)",
                 (long long)bytes);
            return r;
        }
        if (!strcmp(name, "gameActivity_onFlagsFailed")) {
            __atomic_store_n(&g_flags_failed, 1, __ATOMIC_RELEASE);
            slog("JNI: NativeHelper.gameActivity_onFlagsFailed: flag fetch reported failure");
            return r;
        }
        if (!strcmp(name, "gameActivity_onEngineInitialized")) {
            slog("JNI: NativeHelper.gameActivity_onEngineInitialized");
            return r;
        }
        // NativeHelper's remaining native callbacks only log, parse UI data,
        // update Kotlin observers or post work to the activity UI thread.  A
        // fake JVM has no UI/dispatcher to drive; acknowledge them explicitly
        // instead of falling into UNIMPLEMENTED.
        static const char *const callbacks[] = {
            "gameActivity_hideKeyboard",
            "gameActivity_onAppReady",
            "gameActivity_onDidLogInReceived",
            "gameActivity_onDidLogOutReceived",
            "gameActivity_onDidSignUp",
            "gameActivity_onDidSwitchAccountReceived",
            "gameActivity_onExperienceStart",
            "gameActivity_onExperienceStop",
            "gameActivity_onGameLoaded",
            "gameActivity_onGameStreamingStatusChanged",
            "gameActivity_onHomePageInteractive",
            "gameActivity_onHomePageLoaded",
            "gameActivity_onLandingPageMount",
            "gameActivity_onLuaAppDidReturn",
            "gameActivity_onLuaTextBoxChanged",
            "gameActivity_onLuaTextBoxPropertyChanged",
            "gameActivity_onMotionEventListening",
            "gameActivity_onRestartLuaApp",
            "gameActivity_onScanQrCode",
            "gameActivity_onScreenOrientationChanged",
            "gameActivity_onScreenshotReady",
            "gameActivity_onSetStatusBarStyle",
            "gameActivity_setAppUpgradeStatus",
            "gameActivity_setBrowserTrackerId",
            "gameActivity_showKeyboard",
            "onCodeParsedFromSMS",
        };
        for (size_t i = 0; i < sizeof(callbacks) / sizeof(callbacks[0]); ++i)
            if (!strcmp(name, callbacks[i])) return r;
    }

    // ---- Android context/activity ---------------------------------------
    if (o && o->cls && (!strncmp(o->cls->name, "android/", 8) ||
                        !strncmp(o->cls->name, "com/google/androidgamesdk/", 26) ||
                        !strncmp(o->cls->name, "com/roblox/client/", 18))) {
        if (!strcmp(name, "getAssets")) {
            Object *am = object_new(class_get("android/content/res/AssetManager"), K_OBJECT);
            return val_l((jobject)am);
        }
        if (!strcmp(name, "getFilesDir") || !strcmp(name, "getCacheDir") ||
            !strcmp(name, "getExternalFilesDir") || !strcmp(name, "getDir") ||
            !strcmp(name, "getDataDir") || !strcmp(name, "getExternalCacheDir") ||
            !strcmp(name, "getObbDir")) {
            Object *f = object_new(class_get("java/io/File"), K_OBJECT);
            const char *base = !strcmp(name, "getCacheDir") ? "/data/axiom/cache" :
                               !strcmp(name, "getExternalCacheDir") ? "/data/axiom/cache" :
                               "/data/axiom/files";
            if (f) f->str = strdup(base);
            return val_l((jobject)f);
        }
        if (!strcmp(name, "getPackageName") || !strcmp(name, "getCallingPackage"))
            return val_l(new_string_impl("com.roblox.client"));
        if (!strcmp(name, "getPackageCodePath") || !strcmp(name, "getPackageResourcePath"))
            return val_l(new_string_impl("/data/axiom/assets/base.apk"));
        if (!strcmp(name, "getNativeLibraryDir"))
            return val_l(new_string_impl("/data/axiom/lib"));
        if (!strcmp(name, "getClassLoader"))
            return val_l((jobject)class_get("java/lang/ClassLoader"));
        if (!strcmp(name, "getApplicationContext") || !strcmp(name, "getBaseContext") ||
            !strcmp(name, "getActivity"))
            return val_l(self);
        if (!strcmp(name, "getResources")) {
            Object *res = object_new(class_get("android/content/res/Resources"), K_OBJECT);
            return val_l((jobject)res);
        }
        if (!strcmp(name, "getSystemService")) {
            Object *svc = object_new(class_get("java/lang/Object"), K_OBJECT);
            return val_l((jobject)svc);
        }
        if (!strcmp(name, "getPackageManager")) {
            Object *pm = object_new(class_get("android/content/pm/PackageManager"), K_OBJECT);
            return val_l((jobject)pm);
        }
        if (!strcmp(name, "getApplicationInfo")) {
            Object *ai = object_new(class_get("android/content/pm/ApplicationInfo"), K_OBJECT);
            return val_l((jobject)ai);
        }
        if (!strcmp(name, "getPackageInfo")) {
            Object *pi = object_new(class_get("android/content/pm/PackageInfo"), K_OBJECT);
            return val_l((jobject)pi);
        }
        if (!strcmp(name, "getWindowManager") || !strcmp(name, "getContentResolver") ||
            !strcmp(name, "getSharedPreferences") || !strcmp(name, "getMainLooper") ||
            !strcmp(name, "getWindow") || !strcmp(name, "getApplication")) {
            Object *x = object_new(class_get("java/lang/Object"), K_OBJECT);
            return val_l((jobject)x);
        }
        if (!strcmp(name, "runOnUiThread") || !strcmp(name, "post") || !strcmp(name, "startActivity") ||
            !strcmp(name, "finish") || !strcmp(name, "setRequestedOrientation") ||
            !strcmp(name, "requestWindowFeature") || !strcmp(name, "setContentView"))
            return r;
        if (!strcmp(name, "getPackageName")) return val_l(new_string_impl("com.roblox.client"));
    }

    // ---- Thread / Looper / Handler ---------------------------------------
    if (!strcmp(cls, "java/lang/Thread")) {
        if (!strcmp(name, "currentThread")) {
            Object *t = object_new(class_get("java/lang/Thread"), K_OBJECT);
            return val_l((jobject)t);
        }
        if (!strcmp(name, "getName")) return val_l(new_string_impl("main"));
        if (!strcmp(name, "getId")) return val_j(1);
        if (!strcmp(name, "sleep") || !strcmp(name, "setName")) return r;
    }
    if (o && o->cls && (!strcmp(o->cls->name, "android/os/Looper") ||
                        !strcmp(o->cls->name, "android/os/Handler"))) {
        if (!strcmp(name, "getMainLooper") || !strcmp(name, "myLooper") ||
            !strcmp(name, "getLooper")) {
            Object *l = object_new(class_get("android/os/Looper"), K_OBJECT);
            return val_l((jobject)l);
        }
        if (!strcmp(name, "post") || !strcmp(name, "sendMessage") ||
            !strcmp(name, "removeCallbacks") || !strcmp(name, "quit"))
            return val_z(1);
        if (!strcmp(name, "obtainMessage")) {
            Object *msg = object_new(class_get("android/os/Message"), K_OBJECT);
            return val_l((jobject)msg);
        }
    }

    // ---- Process / SystemClock ------------------------------------------
    if (!strcmp(cls, "android/os/Process")) {
        if (!strcmp(name, "myPid")) return val_i((jint)getpid());
        if (!strcmp(name, "myTid")) return val_i((jint)getpid());
        if (!strcmp(name, "setThreadPriority")) return r;
    }
    if (!strcmp(cls, "android/os/SystemClock")) {
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        jlong ms = (jlong)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
        if (!strcmp(name, "elapsedRealtime") || !strcmp(name, "uptimeMillis")) return val_j(ms);
        if (!strcmp(name, "sleep")) { usleep((useconds_t)(a ? a[0].j : 0)); return r; }
    }

    // ---- Log --------------------------------------------------------------
    if (!strcmp(cls, "android/util/Log")) {
        if (n >= 2) slog("JNI: android Log.%s %s: %s", name, arg_text(a, 0), arg_text(a, 1));
        return val_i(0);
    }

    // ---- KeyEvent / MotionEvent -----------------------------------------
    if (o && o->cls && (!strcmp(o->cls->name, "android/view/KeyEvent") ||
                        !strcmp(o->cls->name, "android/view/MotionEvent"))) {
        if (!strcmp(name, "getAction")) return val_i((jint)o->fields[0].i);
        if (!strcmp(name, "getKeyCode")) return val_i((jint)o->fields[1].i);
        if (!strcmp(name, "getMetaState")) return val_i((jint)o->fields[2].i);
        if (!strcmp(name, "getSource")) return val_i((jint)o->fields[3].i);
        if (!strcmp(name, "getDeviceId")) return val_i(1);
        if (!strcmp(name, "getEventTime") || !strcmp(name, "getDownTime")) return val_j(0);
        if (!strcmp(name, "getRepeatCount")) return val_i(0);
        if (!strcmp(name, "getPointerCount")) return val_i(1);
        if (!strcmp(name, "getX") || !strcmp(name, "getY") || !strcmp(name, "getRawX") ||
            !strcmp(name, "getRawY")) return val_f(0.0f);
        if (!strcmp(name, "getUnicodeChar")) return val_i(0);
        if (!strcmp(name, "obtain") || !strcmp(name, "<init>")) {
            Object *ev = object_new(class_get(cls), K_OBJECT);
            if (ev && n > 0) ev->fields[0] = a[0];
            return val_l((jobject)ev);
        }
    }

    // ---- NativeGLJavaInterface callbacks --------------------------------
    if (strstr(cls, "NativeGLJavaInterface") || strstr(cls, "NativeUserJavaInterface")) {
        if (!strcmp(name, "getDeviceStaticParams")) {
            Object *x = object_new(class_get("com/roblox/engine/jni/model/DeviceStaticParams"), K_OBJECT);
            if (x) populate_defaults(x);
            return val_l((jobject)x);
        }
        if (!strcmp(name, "getImplementation") || !strcmp(name, "getMobileAdvertisingId") ||
            !strcmp(name, "getWebViewUserAgent")) return val_l(nullptr);
        if (!strcmp(name, "gameLoadedCallback") || !strcmp(name, "gameDidLeave") ||
            !strcmp(name, "exitGameWithError") || !strcmp(name, "hideKeyboard") ||
            !strcmp(name, "screenOrientationChanged") || !strcmp(name, "openNativeOverlay") ||
            !strcmp(name, "promptNativePurchase") || !strcmp(name, "saveImageToAlbum"))
            return r;
        if (!strcmp(name, "onAppBridgeNotification") || !strcmp(name, "onDataModelNotificationCallback"))
            return r;
    }

    // ---- Runnable / listener ---------------------------------------------
    if (!strcmp(name, "run") || !strcmp(name, "onClick") || !strcmp(name, "onFocusChange") ||
        !strcmp(name, "onGlobalLayout") || !strcmp(name, "onTouch") ||
        !strcmp(name, "surfaceCreated") || !strcmp(name, "surfaceChanged") ||
        !strcmp(name, "surfaceDestroyed") || !strcmp(name, "surfaceRedrawNeeded")) {
        return r;
    }

    // ---- generic Java object ---------------------------------------------
    if (!strcmp(name, "<init>")) return r;
    if (!strcmp(name, "notify") || !strcmp(name, "notifyAll") || !strcmp(name, "wait")) return r;

    unimplemented("Java method", cls, name, sig);
    return zero_for_sig(sig);
}

jvalue invoke(JNIEnv *e, jobject self, MethodInfo *m, const jvalue *a, int n,
              bool is_static)
{
    (void)is_static;
    if (!m) {
        slog("JNI: call with a null methodID");
        return val_l(nullptr);
    }
    ++m->hits;
    if (m->native_fn) return call_native_int(e, self, m, a, n);
    if (m->hits <= 3 || (m->hits % 1000) == 0)
        slog("JNI: call %s.%s%s (hit %u)", m->cls ? m->cls->name : "?", m->name, m->sig, m->hits);
    return invoke_builtin(e, self, m, a, n);
}

// ---------------------------------------------------------------------------
// defaults for specific Roblox model classes
// ---------------------------------------------------------------------------
void set_named(Object *o, const char *name, jvalue v)
{
    if (!o || !o->cls) return;
    FieldInfo *f = field_get(o->cls, name, "", false);
    if (f && f->slot >= 0 && f->slot < kMaxObjectFields) o->fields[f->slot] = v;
}

// MainGameActivity.<init> creates NativeHelper and stores it in field M;
// getNativeHelper() is just `iget-object M`.  Constructors are not executed by
// the fake JNI, so preserve the same object association here.  The helper's
// field a back-references the activity as in NativeHelper.<init>.
jobject ensure_native_helper(Object *activity)
{
    if (!activity || !activity->cls) return nullptr;
    FieldInfo *f = field_get(activity->cls, "M",
                             "Lcom/roblox/client/startup/NativeHelper;", false);
    if (f && f->slot >= 0 && f->slot < kMaxObjectFields) {
        Object *existing = as_object(activity->fields[f->slot].l);
        if (existing) return (jobject)existing;
    }
    Object *h = object_new(class_get("com/roblox/client/startup/NativeHelper"), K_OBJECT);
    if (!h) return nullptr;
    populate_defaults(h);
    set_named(h, "a", val_l((jobject)activity));
    if (f && f->slot >= 0 && f->slot < kMaxObjectFields)
        activity->fields[f->slot] = val_l((jobject)h);
    return (jobject)h;
}

void populate_defaults(Object *o)
{
    if (!o || !o->cls) return;
    const char *c = o->cls->name;
    if (!strcmp(c, "android/content/res/Configuration")) {
        set_named(o, "orientation", val_i(2));       // ORIENTATION_LANDSCAPE
        set_named(o, "screenWidthDp", val_i(1920));
        set_named(o, "screenHeightDp", val_i(1080));
        set_named(o, "smallestScreenWidthDp", val_i(1080));
        set_named(o, "densityDpi", val_i(320));
        set_named(o, "keyboard", val_i(1));
        set_named(o, "navigation", val_i(1));
        set_named(o, "touchscreen", val_i(1));
        set_named(o, "mcc", val_i(0));
        set_named(o, "mnc", val_i(0));
    } else if (!strcmp(c, "com/google/androidgamesdk/gametextinput/State")) {
        // Field defaults must be safe for the native GameTextInput getters,
        // which pass State.text directly to GetStringUTFLength/UTFChars.
        set_named(o, "text", val_l(new_string_impl("")));
        set_named(o, "selectionStart", val_i(0));
        set_named(o, "selectionEnd", val_i(0));
        set_named(o, "composingRegionStart", val_i(0));
        set_named(o, "composingRegionEnd", val_i(0));
    } else if (!strcmp(c, "com/roblox/client/startup/MainGameActivity")) {
        ensure_native_helper(o);
    } else if (!strcmp(c, "com/roblox/engine/jni/model/DeviceParams")) {
        set_named(o, "appBuildVariant", val_l(new_string_impl("GoogleAndroidApp")));
        set_named(o, "appVersion", val_l(new_string_impl("2.750.2046")));
        set_named(o, "country", val_l(new_string_impl("US")));
        set_named(o, "cpu64Bit", val_z(1));
        set_named(o, "deviceName", val_l(new_string_impl("PlayStation 4")));
        set_named(o, "deviceSku", val_l(new_string_impl("")));
        set_named(o, "deviceTotalMemoryMB", val_i(8192));
        set_named(o, "displayPhysicalHeightPixels", val_i(1080));
        set_named(o, "displayPhysicalWidthPixels", val_i(1920));
        set_named(o, "displayResolution", val_l(new_string_impl("1920x1080")));
        set_named(o, "isChrome", val_z(0));
        set_named(o, "isLowRamDevice", val_z(0));
        set_named(o, "largeMemoryClass", val_i(1024));
        set_named(o, "lowMemoryKillerBackgroundAppThreshold", val_i(0));
        set_named(o, "lowMemoryKillerForegroundAppThreshold", val_i(0));
        set_named(o, "manufacturer", val_l(new_string_impl("Sony")));
        set_named(o, "memoryClass", val_i(512));
        set_named(o, "networkType", val_l(new_string_impl("WIFI")));
        set_named(o, "osVersion", val_l(new_string_impl("33")));
        set_named(o, "socModel", val_l(new_string_impl("Jaguar")));
        set_named(o, "testDeviceName", val_l(new_string_impl("")));
    } else if (!strcmp(c, "com/roblox/engine/jni/model/DeviceStaticParams")) {
        set_named(o, "appBuildVariant", val_l(new_string_impl("GoogleAndroidApp")));
        set_named(o, "appVersion", val_l(new_string_impl("2.750.2046")));
        set_named(o, "cpu64Bit", val_z(1));
        set_named(o, "deviceName", val_l(new_string_impl("PlayStation 4")));
        set_named(o, "deviceSku", val_l(new_string_impl("")));
        set_named(o, "manufacturer", val_l(new_string_impl("Sony")));
        set_named(o, "osVersion", val_l(new_string_impl("33")));
        set_named(o, "socModel", val_l(new_string_impl("Jaguar")));
    } else if (!strcmp(c, "com/roblox/engine/jni/model/PlatformParams")) {
        set_named(o, "assetFolderPath", val_l(new_string_impl(g_asset_dir)));
        set_named(o, "dpiScale", val_f(1.0f));
        set_named(o, "isKeyboardDevice", val_z(1));
        set_named(o, "isMouseDevice", val_z(1));
        set_named(o, "isTouchDevice", val_z(1));
        set_named(o, "viewportHeightMm", val_i(65));
        set_named(o, "viewportWidthMm", val_i(116));
    }
}

// ---------------------------------------------------------------------------
// table functions
// ---------------------------------------------------------------------------
jint GetVersion(JNIEnv *) { return JNI_VERSION_1_6; }

jclass DefineClass(JNIEnv *, const char *name, jobject, const jbyte *, jsize)
{
    slog("JNI: DefineClass(%s)", name ? name : "?");
    return class_handle(class_get(name ? name : "java/lang/Object"));
}

jclass FindClass(JNIEnv *, const char *name)
{
    ClassInfo *c = class_get(name);
    static ClassInfo *logged[512];
    static int nlogged = 0;
    bool seen = false;
    for (int i = 0; i < nlogged; ++i) if (logged[i] == c) { seen = true; break; }
    if (!seen) {
        slog("JNI: FindClass(%s)", name ? name : "?");
        if (nlogged < 512) logged[nlogged++] = c;
    }
    return class_handle(c);
}

jmethodID FromReflectedMethod(JNIEnv *, jobject o) { return (jmethodID)o; }
jfieldID FromReflectedField(JNIEnv *, jobject o) { return (jfieldID)o; }
jobject ToReflectedMethod(JNIEnv *, jclass, jmethodID id, jboolean) { return (jobject)id; }
jobject ToReflectedField(JNIEnv *, jclass, jfieldID id, jboolean) { return (jobject)id; }

jclass GetSuperclass(JNIEnv *, jclass c)
{
    ClassInfo *ci = nullptr;
    if (!as_class_ptr(c, &ci) || !ci->super) return nullptr;
    return class_handle(ci->super);
}

jboolean IsAssignableFrom(JNIEnv *, jclass a, jclass b)
{
    ClassInfo *ca = nullptr, *cb = nullptr;
    if (!as_class_ptr(a, &ca) || !as_class_ptr(b, &cb)) return JNI_FALSE;
    return class_is_sub(cb, ca) ? JNI_TRUE : JNI_FALSE;
}

jthrowable g_exception = nullptr;

jint Throw(JNIEnv *, jthrowable t) { g_exception = t; slog("JNI: Throw(%p)", (void *)t); return 0; }

jint ThrowNew(JNIEnv *, jclass c, const char *msg)
{
    ClassInfo *ci = nullptr;
    as_class_ptr(c, &ci);
    slog("JNI: ThrowNew %s: %s", ci ? ci->name : "?", msg ? msg : "");
    Object *t = object_new(ci ? ci : class_get("java/lang/Throwable"), K_OBJECT);
    g_exception = (jthrowable)t;
    return 0;
}

jthrowable ExceptionOccurred(JNIEnv *) { return g_exception; }
void ExceptionDescribe(JNIEnv *) { if (g_exception) slog("JNI: exception pending"); }
void ExceptionClear(JNIEnv *) { g_exception = nullptr; }

void FatalError(JNIEnv *, const char *msg)
{
    slog("JNI: FATAL ERROR: %s", msg ? msg : "");
    abort();
}

jint PushLocalFrame(JNIEnv *, jint) { return 0; }
jobject PopLocalFrame(JNIEnv *, jobject r) { return r; }

jobject NewGlobalRef(JNIEnv *, jobject o) { return o; }
void DeleteGlobalRef(JNIEnv *, jobject) {}
void DeleteLocalRef(JNIEnv *, jobject) {}
jboolean IsSameObject(JNIEnv *, jobject a, jobject b) { return a == b ? JNI_TRUE : JNI_FALSE; }
jobject NewLocalRef(JNIEnv *, jobject o) { return o; }
jint EnsureLocalCapacity(JNIEnv *, jint) { return 0; }

jobject AllocObject(JNIEnv *, jclass c)
{
    ClassInfo *ci = nullptr;
    as_class_ptr(c, &ci);
    Object *o = object_new(ci ? ci : class_get("java/lang/Object"), K_OBJECT);
    populate_defaults(o);
    return (jobject)o;
}

jobject NewObjectV(JNIEnv *e, jclass c, jmethodID id, va_list ap)
{
    MethodInfo *m = as_method(id);
    jvalue a[32];
    int n = read_va(m, ap, a);
    ClassInfo *ci = nullptr;
    as_class_ptr(c, &ci);
    Object *o = object_new(ci ? ci : (m ? m->cls : class_get("java/lang/Object")), K_OBJECT);
    if (!o) return nullptr;
    populate_defaults(o);
    invoke(e, (jobject)o, m, a, n, false);
    return (jobject)o;
}

jobject NewObject(JNIEnv *e, jclass c, jmethodID id, ...)
{
    va_list ap;
    va_start(ap, id);
    jobject r = NewObjectV(e, c, id, ap);
    va_end(ap);
    return r;
}

jobject NewObjectA(JNIEnv *e, jclass c, jmethodID id, const jvalue *a)
{
    MethodInfo *m = as_method(id);
    ClassInfo *ci = nullptr;
    as_class_ptr(c, &ci);
    Object *o = object_new(ci ? ci : (m ? m->cls : class_get("java/lang/Object")), K_OBJECT);
    if (!o) return nullptr;
    populate_defaults(o);
    invoke(e, (jobject)o, m, a, 32, false);
    return (jobject)o;
}

jclass GetObjectClass(JNIEnv *, jobject o)
{
    Object *ob = as_object(o);
    if (ob && ob->cls) return class_handle(ob->cls);
    ClassInfo *c = nullptr;
    if (as_class_ptr(o, &c)) return class_handle(class_get("java/lang/Class"));
    return class_handle(class_get("java/lang/Object"));
}

jboolean IsInstanceOf(JNIEnv *, jobject o, jclass c)
{
    ClassInfo *want = nullptr;
    if (!as_class_ptr(c, &want)) return JNI_FALSE;
    Object *ob = as_object(o);
    if (ob && ob->cls) return class_is_sub(ob->cls, want) ? JNI_TRUE : JNI_FALSE;
    ClassInfo *is = nullptr;
    if (as_class_ptr(o, &is)) return class_is_sub(is, want) ? JNI_TRUE : JNI_FALSE;
    return strcmp(want->name, "java/lang/Object") == 0 ? JNI_TRUE : JNI_FALSE;
}

jmethodID GetMethodID(JNIEnv *, jclass c, const char *name, const char *sig)
{
    ClassInfo *ci = nullptr;
    as_class_ptr(c, &ci);
    if (!ci) ci = class_get("java/lang/Object");
    MethodInfo *m = method_get(ci, name, sig, false);
    if (!m) return nullptr;
    if (!m->native_fn) {
        static unsigned logged = 0;
        if (logged < 400) {
            ++logged;
            slog("JNI: GetMethodID %s.%s%s -> stub", ci->name, name ? name : "?", sig ? sig : "");
        }
    }
    return (jmethodID)m;
}

jmethodID GetStaticMethodID(JNIEnv *, jclass c, const char *name, const char *sig)
{
    ClassInfo *ci = nullptr;
    as_class_ptr(c, &ci);
    if (!ci) ci = class_get("java/lang/Object");
    MethodInfo *m = method_get(ci, name, sig, true);
    if (m && !m->native_fn) {
        static unsigned logged = 0;
        if (logged < 200) {
            ++logged;
            slog("JNI: GetStaticMethodID %s.%s%s -> stub", ci->name, name ? name : "?", sig ? sig : "");
        }
    }
    return (jmethodID)m;
}

jfieldID GetFieldID(JNIEnv *, jclass c, const char *name, const char *sig)
{
    ClassInfo *ci = nullptr;
    as_class_ptr(c, &ci);
    if (!ci) ci = class_get("java/lang/Object");
    FieldInfo *f = field_get(ci, name, sig, false);
    if (f) {
        static unsigned logged = 0;
        if (logged < 400) {
            ++logged;
            slog("JNI: GetFieldID %s.%s%s -> slot %d", ci->name, name ? name : "?",
                 sig ? sig : "", f->slot);
        }
    }
    return (jfieldID)f;
}

jfieldID GetStaticFieldID(JNIEnv *, jclass c, const char *name, const char *sig)
{
    ClassInfo *ci = nullptr;
    as_class_ptr(c, &ci);
    if (!ci) ci = class_get("java/lang/Object");
    FieldInfo *f = field_get(ci, name, sig, true);
    if (f) slog("JNI: GetStaticFieldID %s.%s%s", ci->name, name ? name : "?", sig ? sig : "");
    return (jfieldID)f;
}

// ---- field access ---------------------------------------------------------
jvalue get_field_value(jobject o, jfieldID id)
{
    FieldInfo *f = as_field(id);
    Object *ob = as_object(o);
    if (!f) return val_l(nullptr);
    if (f->is_static) return f->static_value;
    if (ob && f->slot >= 0 && f->slot < kMaxObjectFields) return ob->fields[f->slot];
    return val_l(nullptr);
}

void set_field_value(jobject o, jfieldID id, jvalue v)
{
    FieldInfo *f = as_field(id);
    Object *ob = as_object(o);
    if (!f) return;
    if (f->is_static) { f->static_value = v; return; }
    if (ob && f->slot >= 0 && f->slot < kMaxObjectFields) ob->fields[f->slot] = v;
}

#define DEF_FIELD(Type, Name, Member) \
    Type Get##Name##Field(JNIEnv *, jobject o, jfieldID id) { return (Type)get_field_value(o, id).Member; } \
    void Set##Name##Field(JNIEnv *, jobject o, jfieldID id, Type v) { jvalue x; memset(&x, 0, sizeof(x)); x.Member = v; set_field_value(o, id, x); } \
    Type GetStatic##Name##Field(JNIEnv *, jclass c, jfieldID id) { (void)c; return (Type)get_field_value(nullptr, id).Member; } \
    void SetStatic##Name##Field(JNIEnv *, jclass c, jfieldID id, Type v) { (void)c; jvalue x; memset(&x, 0, sizeof(x)); x.Member = v; set_field_value(nullptr, id, x); }

DEF_FIELD(jobject, Object, l)
DEF_FIELD(jboolean, Boolean, z)
DEF_FIELD(jbyte, Byte, b)
DEF_FIELD(jchar, Char, c)
DEF_FIELD(jshort, Short, s)
DEF_FIELD(jint, Int, i)
DEF_FIELD(jlong, Long, j)
DEF_FIELD(jfloat, Float, f)
DEF_FIELD(jdouble, Double, d)

// ---- call variants --------------------------------------------------------
#define DEF_CALLS(RECV, T, NAME, FIELD, IS_STATIC) \
    T NAME(JNIEnv *e, RECV o, jmethodID id, ...) { \
        MethodInfo *m = as_method(id); va_list ap; va_start(ap, id); jvalue a[32]; \
        int n = read_va(m, ap, a); va_end(ap); \
        jvalue r = invoke(e, (jobject)o, m, a, n, IS_STATIC); return (T)r.FIELD; } \
    T NAME##V(JNIEnv *e, RECV o, jmethodID id, va_list ap) { \
        MethodInfo *m = as_method(id); jvalue a[32]; int n = read_va(m, ap, a); \
        jvalue r = invoke(e, (jobject)o, m, a, n, IS_STATIC); return (T)r.FIELD; } \
    T NAME##A(JNIEnv *e, RECV o, jmethodID id, const jvalue *a) { \
        MethodInfo *m = as_method(id); jvalue r = invoke(e, (jobject)o, m, a, 32, IS_STATIC); return (T)r.FIELD; }

#define DEF_CALLS_VOID(RECV, NAME, IS_STATIC) \
    void NAME(JNIEnv *e, RECV o, jmethodID id, ...) { \
        MethodInfo *m = as_method(id); va_list ap; va_start(ap, id); jvalue a[32]; \
        int n = read_va(m, ap, a); va_end(ap); invoke(e, (jobject)o, m, a, n, IS_STATIC); } \
    void NAME##V(JNIEnv *e, RECV o, jmethodID id, va_list ap) { \
        MethodInfo *m = as_method(id); jvalue a[32]; int n = read_va(m, ap, a); \
        invoke(e, (jobject)o, m, a, n, IS_STATIC); } \
    void NAME##A(JNIEnv *e, RECV o, jmethodID id, const jvalue *a) { \
        MethodInfo *m = as_method(id); invoke(e, (jobject)o, m, a, 32, IS_STATIC); }

DEF_CALLS(jobject, jobject, CallObjectMethod, l, false)
DEF_CALLS(jobject, jboolean, CallBooleanMethod, z, false)
DEF_CALLS(jobject, jbyte, CallByteMethod, b, false)
DEF_CALLS(jobject, jchar, CallCharMethod, c, false)
DEF_CALLS(jobject, jshort, CallShortMethod, s, false)
DEF_CALLS(jobject, jint, CallIntMethod, i, false)
DEF_CALLS(jobject, jlong, CallLongMethod, j, false)
DEF_CALLS(jobject, jfloat, CallFloatMethod, f, false)
DEF_CALLS(jobject, jdouble, CallDoubleMethod, d, false)
DEF_CALLS_VOID(jobject, CallVoidMethod, false)

DEF_CALLS(jclass, jobject, CallStaticObjectMethod, l, true)
DEF_CALLS(jclass, jboolean, CallStaticBooleanMethod, z, true)
DEF_CALLS(jclass, jbyte, CallStaticByteMethod, b, true)
DEF_CALLS(jclass, jchar, CallStaticCharMethod, c, true)
DEF_CALLS(jclass, jshort, CallStaticShortMethod, s, true)
DEF_CALLS(jclass, jint, CallStaticIntMethod, i, true)
DEF_CALLS(jclass, jlong, CallStaticLongMethod, j, true)
DEF_CALLS(jclass, jfloat, CallStaticFloatMethod, f, true)
DEF_CALLS(jclass, jdouble, CallStaticDoubleMethod, d, true)
DEF_CALLS_VOID(jclass, CallStaticVoidMethod, true)

// nonvirtual variants: ignore the extra jclass
#define DEF_NONVIRT(T, NAME, FIELD) \
    T NAME(JNIEnv *e, jobject o, jclass c, jmethodID id, ...) { (void)c; \
        MethodInfo *m = as_method(id); va_list ap; va_start(ap, id); jvalue a[32]; \
        int n = read_va(m, ap, a); va_end(ap); \
        jvalue r = invoke(e, o, m, a, n, false); return (T)r.FIELD; } \
    T NAME##V(JNIEnv *e, jobject o, jclass c, jmethodID id, va_list ap) { (void)c; \
        MethodInfo *m = as_method(id); jvalue a[32]; int n = read_va(m, ap, a); \
        jvalue r = invoke(e, o, m, a, n, false); return (T)r.FIELD; } \
    T NAME##A(JNIEnv *e, jobject o, jclass c, jmethodID id, const jvalue *a) { (void)c; \
        MethodInfo *m = as_method(id); jvalue r = invoke(e, o, m, a, 32, false); return (T)r.FIELD; }

#define DEF_NONVIRT_VOID(NAME) \
    void NAME(JNIEnv *e, jobject o, jclass c, jmethodID id, ...) { (void)c; \
        MethodInfo *m = as_method(id); va_list ap; va_start(ap, id); jvalue a[32]; \
        int n = read_va(m, ap, a); va_end(ap); invoke(e, o, m, a, n, false); } \
    void NAME##V(JNIEnv *e, jobject o, jclass c, jmethodID id, va_list ap) { (void)c; \
        MethodInfo *m = as_method(id); jvalue a[32]; int n = read_va(m, ap, a); \
        invoke(e, o, m, a, n, false); } \
    void NAME##A(JNIEnv *e, jobject o, jclass c, jmethodID id, const jvalue *a) { (void)c; \
        MethodInfo *m = as_method(id); invoke(e, o, m, a, 32, false); }

DEF_NONVIRT(jobject, CallNonvirtualObjectMethod, l)
DEF_NONVIRT(jboolean, CallNonvirtualBooleanMethod, z)
DEF_NONVIRT(jbyte, CallNonvirtualByteMethod, b)
DEF_NONVIRT(jchar, CallNonvirtualCharMethod, c)
DEF_NONVIRT(jshort, CallNonvirtualShortMethod, s)
DEF_NONVIRT(jint, CallNonvirtualIntMethod, i)
DEF_NONVIRT(jlong, CallNonvirtualLongMethod, j)
DEF_NONVIRT(jfloat, CallNonvirtualFloatMethod, f)
DEF_NONVIRT(jdouble, CallNonvirtualDoubleMethod, d)
DEF_NONVIRT_VOID(CallNonvirtualVoidMethod)

// ---- strings --------------------------------------------------------------
jstring NewString(JNIEnv *, const jchar *u, jsize len)
{
    char *tmp = (char *)calloc((size_t)len + 1, 1);
    if (!tmp) return nullptr;
    for (jsize i = 0; i < len; ++i) tmp[i] = (char)(u[i] & 0x7f);
    jstring s = new_string_utf(tmp);
    free(tmp);
    return s;
}

jsize GetStringLength(JNIEnv *, jstring s)
{
    Object *o = as_object((jobject)s);
    if (!o) return 0;
    ensure_utf16(o);
    return o->utf16_len;
}

const jchar *GetStringChars(JNIEnv *, jstring s, jboolean *is_copy)
{
    Object *o = as_object((jobject)s);
    if (is_copy) *is_copy = JNI_TRUE;
    if (!o) return nullptr;
    ensure_utf16(o);
    return o->utf16;
}

void ReleaseStringChars(JNIEnv *, jstring, const jchar *) {}

jstring NewStringUTF(JNIEnv *, const char *s) { return new_string_utf(s ? s : ""); }

jsize GetStringUTFLength(JNIEnv *, jstring s) { return (jsize)strlen(string_text(s)); }

const char *GetStringUTFChars(JNIEnv *, jstring s, jboolean *is_copy)
{
    if (is_copy) *is_copy = JNI_FALSE;
    return string_text(s);
}

void ReleaseStringUTFChars(JNIEnv *, jstring, const char *) {}

jsize GetArrayLength(JNIEnv *, jarray arr)
{
    Object *o = as_object((jobject)arr);
    return o ? o->len : 0;
}

jobjectArray NewObjectArray(JNIEnv *, jsize len, jclass c, jobject init)
{
    (void)c;
    Object *o = object_array_new(len);
    if (o) for (jsize i = 0; i < len; ++i) o->objs[i] = init;
    return (jobjectArray)o;
}

jobject GetObjectArrayElement(JNIEnv *, jobjectArray arr, jsize i)
{
    Object *o = as_object((jobject)arr);
    if (!o || !o->objs || i < 0 || i >= o->len) return nullptr;
    return o->objs[i];
}

void SetObjectArrayElement(JNIEnv *, jobjectArray arr, jsize i, jobject v)
{
    Object *o = as_object((jobject)arr);
    if (o && o->objs && i >= 0 && i < o->len) o->objs[i] = v;
}

#define DEF_ARRAY(Type, Name, Size, Field) \
    Type##Array New##Name##Array(JNIEnv *, jsize len) { return (Type##Array)primitive_array_new("[" #Field, len, Size); } \
    Type *Get##Name##ArrayElements(JNIEnv *, Type##Array arr, jboolean *is_copy) { \
        if (is_copy) *is_copy = JNI_FALSE; Object *o = as_object((jobject)arr); return o ? (Type *)o->data : nullptr; } \
    void Release##Name##ArrayElements(JNIEnv *, Type##Array, Type *, jint) {} \
    void Get##Name##ArrayRegion(JNIEnv *, Type##Array arr, jsize start, jsize len, Type *buf) { \
        Object *o = as_object((jobject)arr); if (!o || !o->data || !buf) return; \
        if (start < 0) start = 0; if (start + len > o->len) len = o->len - start; \
        if (len > 0) memcpy(buf, (char *)o->data + (size_t)start * (size_t)o->elem_size, (size_t)len * (size_t)o->elem_size); } \
    void Set##Name##ArrayRegion(JNIEnv *, Type##Array arr, jsize start, jsize len, const Type *buf) { \
        Object *o = as_object((jobject)arr); if (!o || !o->data || !buf) return; \
        if (start < 0) start = 0; if (start + len > o->len) len = o->len - start; \
        if (len > 0) memcpy((char *)o->data + (size_t)start * (size_t)o->elem_size, buf, (size_t)len * (size_t)o->elem_size); }

DEF_ARRAY(jboolean, Boolean, 1, Z)
DEF_ARRAY(jbyte, Byte, 1, B)
DEF_ARRAY(jchar, Char, 2, C)
DEF_ARRAY(jshort, Short, 2, S)
DEF_ARRAY(jint, Int, 4, I)
DEF_ARRAY(jlong, Long, 8, J)
DEF_ARRAY(jfloat, Float, 4, F)
DEF_ARRAY(jdouble, Double, 8, D)

jint RegisterNatives(JNIEnv *, jclass c, const JNINativeMethod *methods, jint n)
{
    ClassInfo *ci = nullptr;
    as_class_ptr(c, &ci);
    if (!ci) ci = class_get("java/lang/Object");
    for (jint i = 0; i < n; ++i) {
        MethodInfo *m = method_get(ci, methods[i].name, methods[i].signature, false);
        if (!m) { slog("JNI: RegisterNatives %s.%s: method table full", ci->name, methods[i].name); continue; }
        m->native_fn = methods[i].fnPtr;
        slog("JNI: REGISTER NATIVE %s.%s%s fn=%p", ci->name, methods[i].name,
             methods[i].signature ? methods[i].signature : "", methods[i].fnPtr);
    }
    return 0;
}

jint UnregisterNatives(JNIEnv *, jclass c)
{
    ClassInfo *ci = nullptr;
    as_class_ptr(c, &ci);
    slog("JNI: UnregisterNatives(%s)", ci ? ci->name : "?");
    return 0;
}

jint MonitorEnter(JNIEnv *, jobject) { return 0; }
jint MonitorExit(JNIEnv *, jobject) { return 0; }

jint GetJavaVM(JNIEnv *, JavaVM **out)
{
    if (out) *out = (JavaVM *)&g_vm_obj;
    return 0;
}

void GetStringRegion(JNIEnv *, jstring s, jsize start, jsize len, jchar *buf)
{
    Object *o = as_object((jobject)s);
    if (!o || !buf) return;
    ensure_utf16(o);
    for (jsize i = 0; i < len && start + i < o->utf16_len; ++i) buf[i] = o->utf16[start + i];
}

void GetStringUTFRegion(JNIEnv *, jstring s, jsize start, jsize len, char *buf)
{
    const char *t = string_text(s);
    if (!buf) return;
    jsize n = (jsize)strlen(t);
    if (start < 0) start = 0;
    if (start >= n) { buf[0] = 0; return; }
    if (start + len > n) len = n - start;
    memcpy(buf, t + start, (size_t)len);
    buf[len] = 0;
}

void *GetPrimitiveArrayCritical(JNIEnv *, jarray arr, jboolean *is_copy)
{
    if (is_copy) *is_copy = JNI_FALSE;
    Object *o = as_object((jobject)arr);
    return o ? o->data : nullptr;
}

void ReleasePrimitiveArrayCritical(JNIEnv *, jarray, void *, jint) {}

const jchar *GetStringCritical(JNIEnv *e, jstring s, jboolean *is_copy)
{
    return GetStringChars(e, s, is_copy);
}

void ReleaseStringCritical(JNIEnv *, jstring, const jchar *) {}

jweak NewWeakGlobalRef(JNIEnv *, jobject o) { return (jweak)o; }
void DeleteWeakGlobalRef(JNIEnv *, jweak) {}
jboolean ExceptionCheck(JNIEnv *) { return g_exception ? JNI_TRUE : JNI_FALSE; }

jobject NewDirectByteBuffer(JNIEnv *, void *addr, jlong cap)
{
    Object *o = object_new(class_get("java/nio/ByteBuffer"), K_BUFFER);
    if (!o) return nullptr;
    o->data = addr;
    o->capacity = cap;
    return (jobject)o;
}

void *GetDirectBufferAddress(JNIEnv *, jobject b)
{
    Object *o = as_object(b);
    return o && o->kind == K_BUFFER ? o->data : nullptr;
}

jlong GetDirectBufferCapacity(JNIEnv *, jobject b)
{
    Object *o = as_object(b);
    return o && o->kind == K_BUFFER ? o->capacity : -1;
}

jobjectRefType GetObjectRefType(JNIEnv *, jobject) { return JNILocalRefType; }

// ---------------------------------------------------------------------------
// tables
// ---------------------------------------------------------------------------
jint DestroyJavaVM(JavaVM *) { return 0; }
AXIOM_JNI_NO_STACK_PROTECTOR jint AttachCurrentThread(JavaVM *, JNIEnv **penv, void *) {
    static int calls = 0;
    ++calls;
    // A JNI-attached thread may not have come through the guest pthread
    // trampoline; give it the shared guest canary and destructor context.
    if (axiom_shim_thread_init_for_jni) axiom_shim_thread_init_for_jni();
    if (penv) *penv = (JNIEnv *)thread_env();
    if (calls <= 100)
        slog("JNI: vm->AttachCurrentThread -> env=%p call#%d", (void *)(penv ? *penv : nullptr), calls);
    else if (calls == 101)
        slog("JNI: vm->AttachCurrentThread further calls not logged");
    return 0;
}
jint DetachCurrentThread(JavaVM *) { return 0; }
jint GetEnv(JavaVM *, void **penv, jint version) {
    static int calls = 0;
    ++calls;
    if (penv) *penv = (void *)thread_env();
    if (calls <= 100)
        slog("JNI: vm->GetEnv(version=0x%x) -> env=%p call#%d", (unsigned)version,
             penv ? *penv : nullptr, calls);
    else if (calls == 101)
        slog("JNI: vm->GetEnv further calls not logged");
    return 0;
}
AXIOM_JNI_NO_STACK_PROTECTOR jint AttachCurrentThreadAsDaemon(JavaVM *vm, JNIEnv **penv, void *args) { return AttachCurrentThread(vm, penv, args); }

void init_tables()
{
    memset(&g_native_table, 0, sizeof(g_native_table));
    JNINativeInterface &t = g_native_table;
    t.GetVersion = GetVersion;
    t.DefineClass = DefineClass;
    t.FindClass = FindClass;
    t.FromReflectedMethod = FromReflectedMethod;
    t.FromReflectedField = FromReflectedField;
    t.ToReflectedMethod = ToReflectedMethod;
    t.GetSuperclass = GetSuperclass;
    t.IsAssignableFrom = IsAssignableFrom;
    t.ToReflectedField = ToReflectedField;
    t.Throw = Throw;
    t.ThrowNew = ThrowNew;
    t.ExceptionOccurred = ExceptionOccurred;
    t.ExceptionDescribe = ExceptionDescribe;
    t.ExceptionClear = ExceptionClear;
    t.FatalError = FatalError;
    t.PushLocalFrame = PushLocalFrame;
    t.PopLocalFrame = PopLocalFrame;
    t.NewGlobalRef = NewGlobalRef;
    t.DeleteGlobalRef = DeleteGlobalRef;
    t.DeleteLocalRef = DeleteLocalRef;
    t.IsSameObject = IsSameObject;
    t.NewLocalRef = NewLocalRef;
    t.EnsureLocalCapacity = EnsureLocalCapacity;
    t.AllocObject = AllocObject;
    t.NewObject = NewObject;
    t.NewObjectV = NewObjectV;
    t.NewObjectA = NewObjectA;
    t.GetObjectClass = GetObjectClass;
    t.IsInstanceOf = IsInstanceOf;
    t.GetMethodID = GetMethodID;

    t.CallObjectMethod = CallObjectMethod;
    t.CallObjectMethodV = CallObjectMethodV;
    t.CallObjectMethodA = CallObjectMethodA;
    t.CallBooleanMethod = CallBooleanMethod;
    t.CallBooleanMethodV = CallBooleanMethodV;
    t.CallBooleanMethodA = CallBooleanMethodA;
    t.CallByteMethod = CallByteMethod;
    t.CallByteMethodV = CallByteMethodV;
    t.CallByteMethodA = CallByteMethodA;
    t.CallCharMethod = CallCharMethod;
    t.CallCharMethodV = CallCharMethodV;
    t.CallCharMethodA = CallCharMethodA;
    t.CallShortMethod = CallShortMethod;
    t.CallShortMethodV = CallShortMethodV;
    t.CallShortMethodA = CallShortMethodA;
    t.CallIntMethod = CallIntMethod;
    t.CallIntMethodV = CallIntMethodV;
    t.CallIntMethodA = CallIntMethodA;
    t.CallLongMethod = CallLongMethod;
    t.CallLongMethodV = CallLongMethodV;
    t.CallLongMethodA = CallLongMethodA;
    t.CallFloatMethod = CallFloatMethod;
    t.CallFloatMethodV = CallFloatMethodV;
    t.CallFloatMethodA = CallFloatMethodA;
    t.CallDoubleMethod = CallDoubleMethod;
    t.CallDoubleMethodV = CallDoubleMethodV;
    t.CallDoubleMethodA = CallDoubleMethodA;
    t.CallVoidMethod = CallVoidMethod;
    t.CallVoidMethodV = CallVoidMethodV;
    t.CallVoidMethodA = CallVoidMethodA;

    t.CallNonvirtualObjectMethod = CallNonvirtualObjectMethod;
    t.CallNonvirtualObjectMethodV = CallNonvirtualObjectMethodV;
    t.CallNonvirtualObjectMethodA = CallNonvirtualObjectMethodA;
    t.CallNonvirtualBooleanMethod = CallNonvirtualBooleanMethod;
    t.CallNonvirtualBooleanMethodV = CallNonvirtualBooleanMethodV;
    t.CallNonvirtualBooleanMethodA = CallNonvirtualBooleanMethodA;
    t.CallNonvirtualByteMethod = CallNonvirtualByteMethod;
    t.CallNonvirtualByteMethodV = CallNonvirtualByteMethodV;
    t.CallNonvirtualByteMethodA = CallNonvirtualByteMethodA;
    t.CallNonvirtualCharMethod = CallNonvirtualCharMethod;
    t.CallNonvirtualCharMethodV = CallNonvirtualCharMethodV;
    t.CallNonvirtualCharMethodA = CallNonvirtualCharMethodA;
    t.CallNonvirtualShortMethod = CallNonvirtualShortMethod;
    t.CallNonvirtualShortMethodV = CallNonvirtualShortMethodV;
    t.CallNonvirtualShortMethodA = CallNonvirtualShortMethodA;
    t.CallNonvirtualIntMethod = CallNonvirtualIntMethod;
    t.CallNonvirtualIntMethodV = CallNonvirtualIntMethodV;
    t.CallNonvirtualIntMethodA = CallNonvirtualIntMethodA;
    t.CallNonvirtualLongMethod = CallNonvirtualLongMethod;
    t.CallNonvirtualLongMethodV = CallNonvirtualLongMethodV;
    t.CallNonvirtualLongMethodA = CallNonvirtualLongMethodA;
    t.CallNonvirtualFloatMethod = CallNonvirtualFloatMethod;
    t.CallNonvirtualFloatMethodV = CallNonvirtualFloatMethodV;
    t.CallNonvirtualFloatMethodA = CallNonvirtualFloatMethodA;
    t.CallNonvirtualDoubleMethod = CallNonvirtualDoubleMethod;
    t.CallNonvirtualDoubleMethodV = CallNonvirtualDoubleMethodV;
    t.CallNonvirtualDoubleMethodA = CallNonvirtualDoubleMethodA;
    t.CallNonvirtualVoidMethod = CallNonvirtualVoidMethod;
    t.CallNonvirtualVoidMethodV = CallNonvirtualVoidMethodV;
    t.CallNonvirtualVoidMethodA = CallNonvirtualVoidMethodA;

    t.GetFieldID = GetFieldID;
    t.GetObjectField = GetObjectField;
    t.GetBooleanField = GetBooleanField;
    t.GetByteField = GetByteField;
    t.GetCharField = GetCharField;
    t.GetShortField = GetShortField;
    t.GetIntField = GetIntField;
    t.GetLongField = GetLongField;
    t.GetFloatField = GetFloatField;
    t.GetDoubleField = GetDoubleField;
    t.SetObjectField = SetObjectField;
    t.SetBooleanField = SetBooleanField;
    t.SetByteField = SetByteField;
    t.SetCharField = SetCharField;
    t.SetShortField = SetShortField;
    t.SetIntField = SetIntField;
    t.SetLongField = SetLongField;
    t.SetFloatField = SetFloatField;
    t.SetDoubleField = SetDoubleField;
    t.GetStaticMethodID = GetStaticMethodID;

    t.CallStaticObjectMethod = CallStaticObjectMethod;
    t.CallStaticObjectMethodV = CallStaticObjectMethodV;
    t.CallStaticObjectMethodA = CallStaticObjectMethodA;
    t.CallStaticBooleanMethod = CallStaticBooleanMethod;
    t.CallStaticBooleanMethodV = CallStaticBooleanMethodV;
    t.CallStaticBooleanMethodA = CallStaticBooleanMethodA;
    t.CallStaticByteMethod = CallStaticByteMethod;
    t.CallStaticByteMethodV = CallStaticByteMethodV;
    t.CallStaticByteMethodA = CallStaticByteMethodA;
    t.CallStaticCharMethod = CallStaticCharMethod;
    t.CallStaticCharMethodV = CallStaticCharMethodV;
    t.CallStaticCharMethodA = CallStaticCharMethodA;
    t.CallStaticShortMethod = CallStaticShortMethod;
    t.CallStaticShortMethodV = CallStaticShortMethodV;
    t.CallStaticShortMethodA = CallStaticShortMethodA;
    t.CallStaticIntMethod = CallStaticIntMethod;
    t.CallStaticIntMethodV = CallStaticIntMethodV;
    t.CallStaticIntMethodA = CallStaticIntMethodA;
    t.CallStaticLongMethod = CallStaticLongMethod;
    t.CallStaticLongMethodV = CallStaticLongMethodV;
    t.CallStaticLongMethodA = CallStaticLongMethodA;
    t.CallStaticFloatMethod = CallStaticFloatMethod;
    t.CallStaticFloatMethodV = CallStaticFloatMethodV;
    t.CallStaticFloatMethodA = CallStaticFloatMethodA;
    t.CallStaticDoubleMethod = CallStaticDoubleMethod;
    t.CallStaticDoubleMethodV = CallStaticDoubleMethodV;
    t.CallStaticDoubleMethodA = CallStaticDoubleMethodA;
    t.CallStaticVoidMethod = CallStaticVoidMethod;
    t.CallStaticVoidMethodV = CallStaticVoidMethodV;
    t.CallStaticVoidMethodA = CallStaticVoidMethodA;

    t.GetStaticFieldID = GetStaticFieldID;
    t.GetStaticObjectField = GetStaticObjectField;
    t.GetStaticBooleanField = GetStaticBooleanField;
    t.GetStaticByteField = GetStaticByteField;
    t.GetStaticCharField = GetStaticCharField;
    t.GetStaticShortField = GetStaticShortField;
    t.GetStaticIntField = GetStaticIntField;
    t.GetStaticLongField = GetStaticLongField;
    t.GetStaticFloatField = GetStaticFloatField;
    t.GetStaticDoubleField = GetStaticDoubleField;
    t.SetStaticObjectField = SetStaticObjectField;
    t.SetStaticBooleanField = SetStaticBooleanField;
    t.SetStaticByteField = SetStaticByteField;
    t.SetStaticCharField = SetStaticCharField;
    t.SetStaticShortField = SetStaticShortField;
    t.SetStaticIntField = SetStaticIntField;
    t.SetStaticLongField = SetStaticLongField;
    t.SetStaticFloatField = SetStaticFloatField;
    t.SetStaticDoubleField = SetStaticDoubleField;

    t.NewString = NewString;
    t.GetStringLength = GetStringLength;
    t.GetStringChars = GetStringChars;
    t.ReleaseStringChars = ReleaseStringChars;
    t.NewStringUTF = NewStringUTF;
    t.GetStringUTFLength = GetStringUTFLength;
    t.GetStringUTFChars = GetStringUTFChars;
    t.ReleaseStringUTFChars = ReleaseStringUTFChars;
    t.GetArrayLength = GetArrayLength;
    t.NewObjectArray = NewObjectArray;
    t.GetObjectArrayElement = GetObjectArrayElement;
    t.SetObjectArrayElement = SetObjectArrayElement;
    t.NewBooleanArray = NewBooleanArray;
    t.NewByteArray = NewByteArray;
    t.NewCharArray = NewCharArray;
    t.NewShortArray = NewShortArray;
    t.NewIntArray = NewIntArray;
    t.NewLongArray = NewLongArray;
    t.NewFloatArray = NewFloatArray;
    t.NewDoubleArray = NewDoubleArray;
    t.GetBooleanArrayElements = GetBooleanArrayElements;
    t.GetByteArrayElements = GetByteArrayElements;
    t.GetCharArrayElements = GetCharArrayElements;
    t.GetShortArrayElements = GetShortArrayElements;
    t.GetIntArrayElements = GetIntArrayElements;
    t.GetLongArrayElements = GetLongArrayElements;
    t.GetFloatArrayElements = GetFloatArrayElements;
    t.GetDoubleArrayElements = GetDoubleArrayElements;
    t.ReleaseBooleanArrayElements = ReleaseBooleanArrayElements;
    t.ReleaseByteArrayElements = ReleaseByteArrayElements;
    t.ReleaseCharArrayElements = ReleaseCharArrayElements;
    t.ReleaseShortArrayElements = ReleaseShortArrayElements;
    t.ReleaseIntArrayElements = ReleaseIntArrayElements;
    t.ReleaseLongArrayElements = ReleaseLongArrayElements;
    t.ReleaseFloatArrayElements = ReleaseFloatArrayElements;
    t.ReleaseDoubleArrayElements = ReleaseDoubleArrayElements;
    t.GetBooleanArrayRegion = GetBooleanArrayRegion;
    t.GetByteArrayRegion = GetByteArrayRegion;
    t.GetCharArrayRegion = GetCharArrayRegion;
    t.GetShortArrayRegion = GetShortArrayRegion;
    t.GetIntArrayRegion = GetIntArrayRegion;
    t.GetLongArrayRegion = GetLongArrayRegion;
    t.GetFloatArrayRegion = GetFloatArrayRegion;
    t.GetDoubleArrayRegion = GetDoubleArrayRegion;
    t.SetBooleanArrayRegion = SetBooleanArrayRegion;
    t.SetByteArrayRegion = SetByteArrayRegion;
    t.SetCharArrayRegion = SetCharArrayRegion;
    t.SetShortArrayRegion = SetShortArrayRegion;
    t.SetIntArrayRegion = SetIntArrayRegion;
    t.SetLongArrayRegion = SetLongArrayRegion;
    t.SetFloatArrayRegion = SetFloatArrayRegion;
    t.SetDoubleArrayRegion = SetDoubleArrayRegion;
    t.RegisterNatives = RegisterNatives;
    t.UnregisterNatives = UnregisterNatives;
    t.MonitorEnter = MonitorEnter;
    t.MonitorExit = MonitorExit;
    t.GetJavaVM = GetJavaVM;
    t.GetStringRegion = GetStringRegion;
    t.GetStringUTFRegion = GetStringUTFRegion;
    t.GetPrimitiveArrayCritical = GetPrimitiveArrayCritical;
    t.ReleasePrimitiveArrayCritical = ReleasePrimitiveArrayCritical;
    t.GetStringCritical = GetStringCritical;
    t.ReleaseStringCritical = ReleaseStringCritical;
    t.NewWeakGlobalRef = NewWeakGlobalRef;
    t.DeleteWeakGlobalRef = DeleteWeakGlobalRef;
    t.ExceptionCheck = ExceptionCheck;
    t.NewDirectByteBuffer = NewDirectByteBuffer;
    t.GetDirectBufferAddress = GetDirectBufferAddress;
    t.GetDirectBufferCapacity = GetDirectBufferCapacity;
    t.GetObjectRefType = GetObjectRefType;

    memset(&g_invoke_table, 0, sizeof(g_invoke_table));
    g_invoke_table.DestroyJavaVM = DestroyJavaVM;
    g_invoke_table.AttachCurrentThread = AttachCurrentThread;
    g_invoke_table.DetachCurrentThread = DetachCurrentThread;
    g_invoke_table.GetEnv = GetEnv;
    g_invoke_table.AttachCurrentThreadAsDaemon = AttachCurrentThreadAsDaemon;

    g_env_fallback.functions = &g_native_table;
    g_vm_obj.functions = &g_invoke_table;
}

}  // namespace

// ---------------------------------------------------------------------------
// public API
// ---------------------------------------------------------------------------
void set_logger(void (*logger)(const char *line)) { g_logger = logger; }

void log(const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    line[sizeof(line) - 1] = 0;
    if (g_logger) g_logger(line);
    else {
        fputs(line, stdout);
        fputc('\n', stdout);
    }
}

void init()
{
    static bool done = false;
    if (done) return;
    done = true;
    __atomic_store_n(&g_flags_failed, 0, __ATOMIC_RELEASE);
    init_tables();
    g_env_key_ok = pthread_key_create(&g_env_key, env_key_destroy) == 0;
    // Make sure the fundamental classes exist before any caller.
    class_get("java/lang/Object");
    class_get("java/lang/String");
    class_get("java/lang/Class");
    class_get("java/lang/ClassLoader");
    class_get("android/content/res/AssetManager");
    class_get("android/content/res/Configuration");
    class_get("android/view/Surface");
    class_get("com/google/androidgamesdk/GameActivity");
    class_get("com/roblox/client/startup/MainGameActivity");
    class_get("com/roblox/client/startup/NativeHelper");
    class_get("com/roblox/engine/jni/NativeGLInterface");
    class_get("com/roblox/engine/jni/NativeGLJavaInterface");
    class_get("com/roblox/engine/jni/NativeInputInterface");
    class_get("com/roblox/engine/jni/NativeSettingsInterface");
}

JavaVM *vm() { init(); return (JavaVM *)&g_vm_obj; }
JNIEnv *env() { init(); return (JNIEnv *)thread_env(); }

void set_asset_directory(const char *path)
{
    if (!path) return;
    snprintf(g_asset_dir, sizeof(g_asset_dir), "%s", path);
}

jclass find_class(const char *name) { return class_handle(class_get(name)); }

jobject new_string(const char *utf8) { return new_string_impl(utf8); }

jobject new_object(const char *class_name)
{
    Object *o = object_new(class_get(class_name), K_OBJECT);
    populate_defaults(o);
    return (jobject)o;
}

jobject new_list()
{
    return (jobject)object_new(class_get("java/util/ArrayList"), K_LIST);
}

jobject new_map()
{
    return (jobject)object_new(class_get("java/util/HashMap"), K_MAP);
}

void *find_native(const char *name)
{
    if (!name) return nullptr;
    for (int i = 0; i < g_method_count; ++i)
        if (g_methods[i].native_fn && strcmp(g_methods[i].name, name) == 0)
            return g_methods[i].native_fn;
    return nullptr;
}

void dump_natives()
{
    for (int i = 0; i < g_method_count; ++i)
        if (g_methods[i].native_fn)
            slog("JNI: native %s.%s%s = %p", g_methods[i].cls->name,
                 g_methods[i].name, g_methods[i].sig, g_methods[i].native_fn);
}

size_t unimplemented_count() { return g_unimplemented; }
size_t bootstrap_request_count() { return g_bootstrap_requests; }
bool flags_failed()
{
    return __atomic_load_n(&g_flags_failed, __ATOMIC_ACQUIRE) != 0;
}

bool table_complete()
{
    init();
    const void *const *p = (const void *const *)&g_native_table;
    size_t words = sizeof(g_native_table) / sizeof(void *);
    for (size_t i = 4; i < words; ++i)
        if (!p[i]) return false;
    const void *const *v = (const void *const *)&g_invoke_table;
    size_t vwords = sizeof(g_invoke_table) / sizeof(void *);
    for (size_t i = 3; i < vwords; ++i)
        if (!v[i]) return false;
    return true;
}

void dump_summary()
{
    slog("JNI: summary classes=%d methods=%d fields=%d objects=%d unimplemented=%u",
         g_class_count, g_method_count, g_field_count, g_object_count, g_unimplemented);
}

}  // namespace jni
}  // namespace axiom
