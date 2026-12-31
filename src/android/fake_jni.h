// Axiom - fake JavaVM / JNIEnv (Phase 4).
//
// A complete JNINativeInterface table over a small in-process object model:
// classes are name records, objects carry per-class fields, strings and arrays
// are real buffers. Every table entry is populated. Unimplemented classes,
// methods and fields are logged by name and signature and return a default
// (0 / null / false); with /data/axiom/jni_strict present they trap instead.
//
// RegisterNatives is fully implemented and logs every registration - that is
// how the AGDK surface/input natives (not exported as Java_* symbols) become
// callable. axiom::jni::find_native() returns one by its Java method name.
#ifndef AXIOM_ANDROID_FAKE_JNI_H
#define AXIOM_ANDROID_FAKE_JNI_H

#include <stddef.h>

#include "jni.h"

namespace axiom {
namespace jni {

void init();
JavaVM *vm();
JNIEnv *env();

void set_logger(void (*logger)(const char *line));
void log(const char *fmt, ...);

void set_asset_directory(const char *path);

jclass find_class(const char *name);
jobject new_string(const char *utf8);
jobject new_object(const char *class_name);
jobject new_list();
jobject new_map();

// A native registered through RegisterNatives, by Java method name (first match).
void *find_native(const char *name);
void dump_natives();

size_t unimplemented_count();
size_t bootstrap_request_count();
// True after the guest invokes NativeHelper.gameActivity_onFlagsFailed().
// The harness must not continue to post-client-settings initialization then.
bool flags_failed();
void dump_summary();

// Every JNINativeInterface / JNIInvokeInterface entry is non-null.
bool table_complete();

}  // namespace jni
}  // namespace axiom

#endif  // AXIOM_ANDROID_FAKE_JNI_H
