#ifndef IMPLOSION_UNITY_JNI_H
#define IMPLOSION_UNITY_JNI_H

#include <FalsoJNI.h>

#ifdef __cplusplus
extern "C" {
#endif

void unity_jni_init(void);
void *unity_jni_get_native(const char *name);
jobject unity_jni_get_unity_player(void);
jobject unity_jni_get_context(void);
jobject unity_jni_get_surface(void);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_UNITY_JNI_H
