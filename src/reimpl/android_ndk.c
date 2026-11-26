#include "reimpl/android_ndk.h"
#include "reimpl/egl_shim.h"
#include "reimpl/logger.h"

#include <stddef.h>

typedef struct {
    int width;
    int height;
    int format;
    int refcount;
} fake_native_window;

static fake_native_window g_main_window = { 0, 0, 1, 1 };
static int g_fake_looper = 0x1000;
static int g_fake_sensor_mgr = 0x2000;
static int g_fake_sensor_queue = 0x2001;

void *ndk_ALooper_forThread(void) { return &g_fake_looper; }
void *ndk_ALooper_prepare(int opts) { (void)opts; return &g_fake_looper; }

static void ensure_window_dims(void) {
    if (g_main_window.width <= 0 || g_main_window.height <= 0) {
        g_main_window.width = egl_shim_get_display_width();
        g_main_window.height = egl_shim_get_display_height();
    }
}

void *ndk_ANativeWindow_fromSurface(void *env, void *surface) {
    (void)env; (void)surface;
    ensure_window_dims();
    LOGI("ANativeWindow_fromSurface -> %p (%dx%d)", &g_main_window, g_main_window.width, g_main_window.height);
    g_main_window.refcount++;
    return &g_main_window;
}
void ndk_ANativeWindow_acquire(void *window) {
    if (window) ((fake_native_window *)window)->refcount++;
}
void ndk_ANativeWindow_release(void *window) {
    if (window && ((fake_native_window *)window)->refcount > 1) ((fake_native_window *)window)->refcount--;
}
int32_t ndk_ANativeWindow_getWidth(void *window) {
    ensure_window_dims();
    return window ? ((fake_native_window *)window)->width : egl_shim_get_display_width();
}
int32_t ndk_ANativeWindow_getHeight(void *window) {
    ensure_window_dims();
    return window ? ((fake_native_window *)window)->height : egl_shim_get_display_height();
}
int32_t ndk_ANativeWindow_setBuffersGeometry(void *window, int32_t width, int32_t height, int32_t format) {
    if (window) {
        fake_native_window *w = (fake_native_window *)window;
        if (width == 0 && height == 0) {
            // Per Android NDK spec (android/native_window.h): (0, 0) restores default window size.
            // Unity calls this after falling back to software scaling (blit) before computing
            // SetTouchScale(render_w / ANativeWindow_getWidth, render_h / ANativeWindow_getHeight).
            w->width  = egl_shim_get_display_width();
            w->height = egl_shim_get_display_height();
        } else {
            if (width > 0)  w->width  = width;
            if (height > 0) w->height = height;
        }
        w->format = format;
        LOGI("[NDK] ANativeWindow_setBuffersGeometry(%dx%d, fmt=%d) -> active=%dx%d",
             width, height, format, w->width, w->height);
    }
    return 0;
}

void *ndk_ASensorManager_getInstance(void) { return &g_fake_sensor_mgr; }
int ndk_ASensorManager_getSensorList(void *mgr, void *list) {
    (void)mgr;
    if (list) *(void **)list = NULL;
    return 0;
}
void *ndk_ASensorManager_getDefaultSensor(void *mgr, int type) { (void)mgr; (void)type; return NULL; }
void *ndk_ASensorManager_createEventQueue(void *mgr, void *looper, int ident, void *cb, void *data) {
    (void)mgr; (void)looper; (void)ident; (void)cb; (void)data;
    return &g_fake_sensor_queue;
}
int ndk_ASensorManager_destroyEventQueue(void *mgr, void *queue) { (void)mgr; (void)queue; return 0; }
int ndk_ASensorEventQueue_enableSensor(void *queue, void *sensor) { (void)queue; (void)sensor; return 0; }
int ndk_ASensorEventQueue_disableSensor(void *queue, void *sensor) { (void)queue; (void)sensor; return 0; }
int ndk_ASensorEventQueue_setEventRate(void *queue, void *sensor, int32_t usec) { (void)queue; (void)sensor; (void)usec; return 0; }
int ndk_ASensorEventQueue_hasEvents(void *queue) { (void)queue; return 0; }
int ndk_ASensorEventQueue_getEvents(void *queue, void *events, size_t count) { (void)queue; (void)events; (void)count; return 0; }
const char *ndk_ASensor_getName(void *sensor) { (void)sensor; return "none"; }
const char *ndk_ASensor_getVendor(void *sensor) { (void)sensor; return "Sony"; }
int ndk_ASensor_getType(void *sensor) { (void)sensor; return 0; }
__attribute__((pcs("aapcs"))) float ndk_ASensor_getResolution(void *sensor) { (void)sensor; return 0.0f; }
int ndk_ASensor_getMinDelay(void *sensor) { (void)sensor; return 0; }
