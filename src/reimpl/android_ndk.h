#ifndef IMPLOSION_ANDROID_NDK_H
#define IMPLOSION_ANDROID_NDK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void *ndk_ALooper_forThread(void);
void *ndk_ALooper_prepare(int opts);

void *ndk_ANativeWindow_fromSurface(void *env, void *surface);
void ndk_ANativeWindow_acquire(void *window);
void ndk_ANativeWindow_release(void *window);
int32_t ndk_ANativeWindow_getWidth(void *window);
int32_t ndk_ANativeWindow_getHeight(void *window);
int32_t ndk_ANativeWindow_setBuffersGeometry(void *window, int32_t width, int32_t height, int32_t format);

void *ndk_ASensorManager_getInstance(void);
int ndk_ASensorManager_getSensorList(void *mgr, void *list);
void *ndk_ASensorManager_getDefaultSensor(void *mgr, int type);
void *ndk_ASensorManager_createEventQueue(void *mgr, void *looper, int ident, void *cb, void *data);
int ndk_ASensorManager_destroyEventQueue(void *mgr, void *queue);
int ndk_ASensorEventQueue_enableSensor(void *queue, void *sensor);
int ndk_ASensorEventQueue_disableSensor(void *queue, void *sensor);
int ndk_ASensorEventQueue_setEventRate(void *queue, void *sensor, int32_t usec);
int ndk_ASensorEventQueue_hasEvents(void *queue);
int ndk_ASensorEventQueue_getEvents(void *queue, void *events, size_t count);
const char *ndk_ASensor_getName(void *sensor);
const char *ndk_ASensor_getVendor(void *sensor);
int ndk_ASensor_getType(void *sensor);
__attribute__((pcs("aapcs"))) float ndk_ASensor_getResolution(void *sensor);
int ndk_ASensor_getMinDelay(void *sensor);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_ANDROID_NDK_H
