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

    // Android locale defaults (Configuration.getLocales -> LocaleList ->
    // Locale).  GameActivity reads each Locale field via GetStringUTFChars
    // and strlen without a null check.
    size_t before_locale_unimplemented = unimplemented_count();
    jclass cfg_cls = env->FindClass("android/content/res/Configuration");
    jobject cfg = new_object("android/content/res/Configuration");
    jmethodID get_locales = env->GetMethodID(cfg_cls, "getLocales",
                                             "()Landroid/os/LocaleList;");
    CHECK(get_locales != nullptr);
    jobject locales = env->CallObjectMethod(cfg, get_locales);
    CHECK(locales != nullptr);
    jclass ll_cls = env->FindClass("android/os/LocaleList");
    jmethodID ll_size = env->GetMethodID(ll_cls, "size", "()I");
    jmethodID ll_get = env->GetMethodID(ll_cls, "get", "(I)Ljava/util/Locale;");
    CHECK(ll_size != nullptr && ll_get != nullptr);
    CHECK(env->CallIntMethod(locales, ll_size) == 1);
    jobject locale = env->CallObjectMethod(locales, ll_get, 0);
    CHECK(locale != nullptr);
    jclass loc_cls = env->FindClass("java/util/Locale");
    jmethodID get_language = env->GetMethodID(loc_cls, "getLanguage",
                                              "()Ljava/lang/String;");
    jmethodID get_script = env->GetMethodID(loc_cls, "getScript",
                                            "()Ljava/lang/String;");
    jmethodID get_country = env->GetMethodID(loc_cls, "getCountry",
                                             "()Ljava/lang/String;");
    jmethodID get_variant = env->GetMethodID(loc_cls, "getVariant",
                                             "()Ljava/lang/String;");
    CHECK(get_language && get_script && get_country && get_variant);
    jstring lang = (jstring)env->CallObjectMethod(locale, get_language);
    jstring script = (jstring)env->CallObjectMethod(locale, get_script);
    jstring country = (jstring)env->CallObjectMethod(locale, get_country);
    jstring variant = (jstring)env->CallObjectMethod(locale, get_variant);
    CHECK(lang && strcmp(env->GetStringUTFChars(lang, nullptr), "en") == 0);
    CHECK(script && strcmp(env->GetStringUTFChars(script, nullptr), "") == 0);
    CHECK(country && strcmp(env->GetStringUTFChars(country, nullptr), "US") == 0);
    CHECK(variant && strcmp(env->GetStringUTFChars(variant, nullptr), "") == 0);
    CHECK(unimplemented_count() == before_locale_unimplemented);

    // GameTextInput State field defaults and constructor.
    size_t before_gti_unimplemented = unimplemented_count();
    jclass state_cls = env->FindClass("com/google/androidgamesdk/gametextinput/State");
    jfieldID state_text = env->GetFieldID(state_cls, "text", "Ljava/lang/String;");
    jfieldID state_ss = env->GetFieldID(state_cls, "selectionStart", "I");
    jfieldID state_se = env->GetFieldID(state_cls, "selectionEnd", "I");
    jfieldID state_cs = env->GetFieldID(state_cls, "composingRegionStart", "I");
    jfieldID state_ce = env->GetFieldID(state_cls, "composingRegionEnd", "I");
    CHECK(state_text && state_ss && state_se && state_cs && state_ce);
    jobject default_state = new_object("com/google/androidgamesdk/gametextinput/State");
    CHECK(default_state != nullptr);
    jstring default_text = (jstring)env->GetObjectField(default_state, state_text);
    CHECK(default_text != nullptr);
    CHECK(env->GetStringUTFLength(default_text) == 0);
    CHECK(env->GetStringUTFChars(default_text, nullptr) != nullptr);
    CHECK(env->GetIntField(default_state, state_ss) == 0);
    CHECK(env->GetIntField(default_state, state_se) == 0);
    CHECK(env->GetIntField(default_state, state_cs) == 0);
    CHECK(env->GetIntField(default_state, state_ce) == 0);
    jmethodID state_ctor = env->GetMethodID(state_cls, "<init>",
                                            "(Ljava/lang/String;IIII)V");
    CHECK(state_ctor != nullptr);
    jstring st_in = env->NewStringUTF("abc");
    jobject st = env->NewObject(state_cls, state_ctor, st_in,
                                (jint)1, (jint)3, (jint)-1, (jint)-1);
    CHECK(st != nullptr);
    jstring st_text = (jstring)env->GetObjectField(st, state_text);
    CHECK(st_text == st_in);
    CHECK(env->GetIntField(st, state_ss) == 1);
    CHECK(env->GetIntField(st, state_se) == 3);
    CHECK(env->GetIntField(st, state_cs) == -1);
    CHECK(env->GetIntField(st, state_ce) == -1);

    // InputConnection callbacks are safe no-ops.
    jclass ic_cls = env->FindClass("com/google/androidgamesdk/gametextinput/InputConnection");
    jobject ic = new_object("com/google/androidgamesdk/gametextinput/InputConnection");
    jmethodID ic_set_state = env->GetMethodID(
        ic_cls, "setState", "(Lcom/google/androidgamesdk/gametextinput/State;)V");
    jmethodID ic_set_kb = env->GetMethodID(
        ic_cls, "setSoftKeyboardActive", "(ZI)V");
    jmethodID ic_restart = env->GetMethodID(ic_cls, "restartInput", "()V");
    CHECK(ic_set_state && ic_set_kb && ic_restart);
    env->CallVoidMethod(ic, ic_set_state, st);
    env->CallVoidMethod(ic, ic_set_kb, (jboolean)1, (jint)0);
    env->CallVoidMethod(ic, ic_restart);
    CHECK(unimplemented_count() == before_gti_unimplemented);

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
