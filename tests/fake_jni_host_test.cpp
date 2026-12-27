// Axiom - host test for the fake JavaVM/JNIEnv (Phase 4).
//
// Exercises the populated JNI table, strings, methods, RegisterNatives,
// arrays, fields and exceptions. No Roblox library is involved.

#include <stdio.h>
#include <string.h>

#include "fake_jni.h"

static int g_fail = 0;
static int g_thread_init_hook_calls = 0;

extern "C" void axiom_shim_thread_init_for_jni()
{
    ++g_thread_init_hook_calls;
}

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } \
} while (0)

static jint g_native_calls = 0;
static jint native_add(JNIEnv *, jobject, jint a, jint b)
{
    ++g_native_calls;
    return a + b;
}

static int g_log_lines = 0;
static int g_log_bad_prefix = 0;

static void logger(const char *line)
{
    ++g_log_lines;
    if (strncmp(line, "[tid=", 5) != 0) ++g_log_bad_prefix;
    printf("jni: %s\n", line);
}

int main()
{
    using namespace axiom::jni;
    set_logger(logger);
    init();

    CHECK(table_complete());

    JNIEnv *env = axiom::jni::env();
    JavaVM *vm = axiom::jni::vm();
    CHECK(env != nullptr);
    CHECK(vm != nullptr);

    // AttachCurrentThread must initialize TLS/canary for threads that did not
    // enter through the guest pthread trampoline.
    JNIEnv *attached = nullptr;
    int before_attach = g_thread_init_hook_calls;
    CHECK(vm->AttachCurrentThread(&attached, nullptr) == 0);
    CHECK(attached != nullptr);
    CHECK(g_thread_init_hook_calls == before_attach + 1);

    jclass str = env->FindClass("java/lang/String");
    CHECK(str != nullptr);
    jstring s = env->NewStringUTF("hello");
    CHECK(s != nullptr);
    const char *text = env->GetStringUTFChars(s, nullptr);
    CHECK(text && strcmp(text, "hello") == 0);
    CHECK(env->GetStringUTFLength(s) == 5);

    jmethodID len = env->GetMethodID(str, "length", "()I");
    CHECK(len != nullptr);
    CHECK(env->CallIntMethod(s, len) == 5);

    jclass sb_cls = env->FindClass("java/lang/StringBuilder");
    jmethodID ctor = env->GetMethodID(sb_cls, "<init>", "()V");
    jobject sb = env->NewObject(sb_cls, ctor);
    CHECK(sb != nullptr);
    jmethodID append = env->GetMethodID(sb_cls, "append",
                                       "(Ljava/lang/String;)Ljava/lang/StringBuilder;");
    env->CallObjectMethod(sb, append, s);
    jmethodID to_string = env->GetMethodID(sb_cls, "toString", "()Ljava/lang/String;");
    jstring joined = (jstring)env->CallObjectMethod(sb, to_string);
    CHECK(joined && strcmp(env->GetStringUTFChars(joined, nullptr), "hello") == 0);

    // RegisterNatives is how the AGDK surface/input natives become callable.
    jclass test_cls = env->FindClass("com/example/Test");
    JNINativeMethod nm;
    nm.name = (char *)"nativeAdd";
    nm.signature = (char *)"(II)I";
    nm.fnPtr = (void *)native_add;
    CHECK(env->RegisterNatives(test_cls, &nm, 1) == 0);
    CHECK(find_native("nativeAdd") == (void *)native_add);

    jmethodID add_id = env->GetMethodID(test_cls, "nativeAdd", "(II)I");
    CHECK(add_id != nullptr);
    CHECK(env->CallIntMethod((jobject)test_cls, add_id, 20, 22) == 42);
    CHECK(g_native_calls == 1);

    // Arrays.
    jbyteArray ba = env->NewByteArray(4);
    jbyte in[4] = { 1, 2, 3, 4 };
    jbyte out[4] = { 0, 0, 0, 0 };
    env->SetByteArrayRegion(ba, 0, 4, in);
    env->GetByteArrayRegion(ba, 0, 4, out);
    CHECK(memcmp(in, out, 4) == 0);
    CHECK(env->GetArrayLength(ba) == 4);

    // Fields.
    jclass dev_cls = env->FindClass("com/roblox/engine/jni/model/DeviceParams");
    jobject dev = env->NewObject(dev_cls, env->GetMethodID(dev_cls, "<init>", "()V"));
    jfieldID osv = env->GetFieldID(dev_cls, "osVersion", "Ljava/lang/String;");
    CHECK(osv != nullptr);
    jstring api = env->NewStringUTF("33");
    env->SetObjectField(dev, osv, api);
    CHECK(env->GetObjectField(dev, osv) == api);

    // Exceptions.
    CHECK(!env->ExceptionCheck());
    env->ThrowNew(env->FindClass("java/lang/IllegalStateException"), "boom");
    CHECK(env->ExceptionCheck());
    env->ExceptionClear();
    CHECK(!env->ExceptionCheck());

    // Every JNI log line carries the current thread id.
    CHECK(g_log_lines > 0);
    CHECK(g_log_bad_prefix == 0);

    printf("fake_jni_host_test: %s (unimplemented=%zu)\n",
           g_fail ? "FAIL" : "PASS", unimplemented_count());
    return g_fail ? 1 : 0;
}
