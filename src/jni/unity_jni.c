#include "reimpl/hang_diag.h"
#include <psp2/kernel/cpu.h>
#include "jni/unity_jni.h"
#include "reimpl/egl_shim.h"
#include "reimpl/fmod_vita.h"
#include "reimpl/input_vita.h"
#include "reimpl/prefs_store.h"
#include "reimpl/video_vita.h"
#include "reimpl/logger.h"

#include <FalsoJNI_Impl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern __thread jobject fjni_cur_this;

#define MAX_NATIVE_METHODS 128
#define MAX_INTERNED_CLASSES 256

typedef struct {
    char name[96];
    char sig[128];
    void *fnPtr;
} RegisteredNative;

static RegisteredNative g_natives[MAX_NATIVE_METHODS];
static int g_num_natives = 0;

static char g_class_pool[MAX_INTERNED_CLASSES][128];
static int g_num_classes = 0;

// Sentinel Java objects for core Android/Unity instances
static int g_obj_unity_player     = 0x101;
static int g_obj_context          = 0x102;
static int g_obj_surface          = 0x103;
static int g_obj_app_info         = 0x104;
static int g_obj_assets           = 0x105;
static int g_obj_resources        = 0x106;
static int g_obj_window_mgr       = 0x107;
static int g_obj_display          = 0x108;
static int g_obj_metrics          = 0x109;
static int g_obj_files_dir        = 0x10A;
static int g_obj_cache_dir        = 0x10B;
static int g_obj_ext_dir          = 0x10C;
static int g_obj_obb_dir          = 0x10D;
static int g_obj_pkg_mgr          = 0x10E;
static int g_obj_pkg_info         = 0x10F;
static int g_obj_config           = 0x110;
static int g_obj_locale           = 0x111;
static int g_obj_stringbuilder    = 0x112;
static int g_obj_window           = 0x113;
static int g_obj_view             = 0x114;
static int g_obj_bundle           = 0x115;
static int g_obj_content_resolver = 0x116;
static int g_obj_prefs            = 0x117;
static int g_obj_prefs_editor     = 0x118;
static int g_obj_map              = 0x119;
static int g_obj_set              = 0x11A;
static int g_obj_iterator         = 0x11B;
static int g_obj_alert_builder    = 0x11C;
static int g_obj_alert_dialog     = 0x11D;
static int g_obj_message          = 0x11E;
static int g_obj_fmod_device      = 0x11F;
static int g_obj_gpg_pending      = 0x120;
static int g_obj_gpg_result       = 0x121;
static int g_obj_generic          = 0x199;

#define MAX_JNI_PROXIES 64
#define JNI_PROXY_MAGIC 0x50525859
typedef struct {
    int magic;
    jint handle;
} JniProxyObj;
static JniProxyObj g_proxies[MAX_JNI_PROXIES];
static unsigned int g_proxy_next = 0;

static jobject alloc_jni_proxy(jint handle) {
    JniProxyObj *p = &g_proxies[(g_proxy_next++) & (MAX_JNI_PROXIES - 1)];
    p->magic = JNI_PROXY_MAGIC;
    p->handle = handle;
    return (jobject)p;
}

static int is_jni_proxy(jobject obj) {
    uintptr_t a = (uintptr_t)obj;
    return a >= (uintptr_t)&g_proxies[0] && a < (uintptr_t)&g_proxies[MAX_JNI_PROXIES] &&
           ((const JniProxyObj *)obj)->magic == JNI_PROXY_MAGIC;
}

static volatile jlong g_choreo_proxy_ptr = 0;
static volatile jint  g_msg_what         = 0;

// Simple StringBuilder backing buffer
static char g_sb_buf[1024] = "";

// Optional pending exception tracking
static jthrowable g_pending_exception = NULL;

jobject unity_jni_get_unity_player(void) { return (jobject)&g_obj_unity_player; }
jobject unity_jni_get_context(void)      { return (jobject)&g_obj_context; }
jobject unity_jni_get_surface(void)      { return (jobject)&g_obj_surface; }

static jstring make_jstr(const char *s) {
    return jni->NewStringUTF(&jni, s ? s : "");
}

static jclass intern_class(const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < g_num_classes; i++) {
        if (strcmp(g_class_pool[i], name) == 0) {
            return (jclass)g_class_pool[i];
        }
    }
    if (g_num_classes < MAX_INTERNED_CLASSES) {
        snprintf(g_class_pool[g_num_classes], sizeof(g_class_pool[0]), "%s", name);
        LOGI("[JNI] FindClass(\"%s\") -> %p", name, g_class_pool[g_num_classes]);
        return (jclass)g_class_pool[g_num_classes++];
    }
    return (jclass)g_class_pool[0];
}

// --- Method implementations ---
static jobject m_getPackageName(jmethodID id, va_list args) { (void)id; (void)args; return make_jstr("com.rayark.implosion"); }
static jobject m_getPackageCodePath(jmethodID id, va_list args) { (void)id; (void)args; return make_jstr("/data/app/com.rayark.implosion.apk"); }
static jobject m_getPackageResourcePath(jmethodID id, va_list args) { (void)id; (void)args; return make_jstr("/data/app/com.rayark.implosion.apk"); }
static jobject m_getApplicationContext(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_context; }
static jobject m_getApplicationInfo(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_app_info; }
static jobject m_getAssets(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_assets; }
static jobject m_getResources(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_resources; }
static jobject m_getPackageManager(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_pkg_mgr; }
static jobject m_getPackageInfo(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_pkg_info; }
static jobject m_getContentResolver(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_content_resolver; }
static jobject m_getSystemService(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_window_mgr; }
static jobject m_getWindowManager(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_window_mgr; }
static jobject m_getWindow(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_window; }
static jobject m_getDecorView(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_view; }
static jobject m_getDefaultDisplay(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_display; }
static jobject m_getDisplayMetrics(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_metrics; }
static jobject m_getConfiguration(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_config; }
static jobject m_getFilesDir(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_files_dir; }
static jobject m_getCacheDir(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_cache_dir; }
static jobject m_getExternalFilesDir(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_ext_dir; }
static jobject m_getObbDir(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_obb_dir; }
static jobject m_getObbDirs(jmethodID id, va_list args) {
    (void)id; (void)args;
    return (jobject)jni->NewObjectArray(&jni, 1, intern_class("java/io/File"), (jobject)&g_obj_obb_dir);
}
static jobject m_getExternalStorageDirectory(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_ext_dir; }
static jobject m_getExternalStorageState(jmethodID id, va_list args) { (void)id; (void)args; return make_jstr("mounted"); }

static jobject m_getFilePath(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (fjni_cur_this == (jobject)&g_obj_obb_dir) {
        return make_jstr("/storage/emulated/0/Android/obb/com.rayark.implosion");
    }
    if (fjni_cur_this == (jobject)&g_obj_cache_dir) {
        return make_jstr("/data/data/com.rayark.implosion/cache");
    }
    if (fjni_cur_this == (jobject)&g_obj_ext_dir) {
        return make_jstr("/storage/emulated/0/Android/data/com.rayark.implosion/files");
    }
    return make_jstr("/data/data/com.rayark.implosion/files");
}

static jobject m_getParent(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (fjni_cur_this == (jobject)&g_obj_obb_dir) {
        return make_jstr("/storage/emulated/0/Android/obb");
    }
    return make_jstr("/data/data/com.rayark.implosion");
}

static jobject m_getDefaultLocale(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_locale; }
static jobject m_getLanguage(jmethodID id, va_list args) { (void)id; (void)args; return make_jstr("en"); }
static jobject m_getCountry(jmethodID id, va_list args) { (void)id; (void)args; return make_jstr("US"); }
static jobject get_property_impl(jstring jkey) {
    if (!jkey) return make_jstr("");
    const char *key = jni->GetStringUTFChars(&jni, jkey, NULL);
    jobject res = make_jstr("");
    if (key) {
        if (strcmp(key, "android.media.property.OUTPUT_SAMPLE_RATE") == 0) {
            res = make_jstr("48000");
        } else if (strcmp(key, "android.media.property.OUTPUT_FRAMES_PER_BUFFER") == 0) {
            res = make_jstr("512");
        }
        jni->ReleaseStringUTFChars(&jni, jkey, (char *)key);
    }
    return res;
}
static jobject m_getProperty(jmethodID id, va_list args) {
    (void)id;
    jstring jkey = va_arg(args, jstring);
    return get_property_impl(jkey);
}

static jobject m_fmod_init(jmethodID id, va_list args) {
    (void)id; (void)args;
    LOGI("[AUDIO] new org/fmod/FMODAudioDevice()");
    return (jobject)&g_obj_fmod_device;
}
static void m_fmod_start(jmethodID id, va_list args) {
    (void)id; (void)args;
    fmod_vita_start((jobject)&g_obj_fmod_device);
}
static void m_fmod_stop(jmethodID id, va_list args) {
    (void)id; (void)args;
    fmod_vita_stop();
}
static void m_fmod_close(jmethodID id, va_list args) {
    (void)id; (void)args;
    fmod_vita_close();
}
static jboolean m_hasSystemFeature(jmethodID id, va_list args) {
    (void)id;
    jstring jfeat = va_arg(args, jstring);
    if (!jfeat) return JNI_FALSE;
    const char *f = jni->GetStringUTFChars(&jni, jfeat, NULL);
    jboolean res = JNI_TRUE;
    if (f && strstr(f, "audio.low_latency") != NULL) {
        res = JNI_FALSE; // Use org/fmod/FMODAudioDevice -> PS Vita sceAudioOut
    }
    if (f) jni->ReleaseStringUTFChars(&jni, jfeat, (char *)f);
    return res;
}

static jboolean m_fmod_isRunning(jmethodID id, va_list args) {
    (void)id; (void)args;
    return fmod_vita_is_running() ? JNI_TRUE : JNI_FALSE;
}
static jobject m_getClassLoader(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_generic; }
static jobject m_getName(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (fjni_cur_this == input_vita_get_device_obj()) {
        return make_jstr("PS Vita Controller");
    }
    uintptr_t a = (uintptr_t)fjni_cur_this;
    if (a >= (uintptr_t)&g_class_pool[0] && a < (uintptr_t)&g_class_pool[MAX_INTERNED_CLASSES]) {
        const char *src = (const char *)fjni_cur_this;
        char dotted[128];
        size_t i = 0;
        for (; src[i] && i < sizeof(dotted) - 1; i++) {
            dotted[i] = (src[i] == '/') ? '.' : src[i];
        }
        dotted[i] = '\0';
        return make_jstr(dotted);
    }
    return make_jstr("com.unity3d.player.UnityPlayer");
}
static jobject m_getObbFilePath(jmethodID id, va_list args) {
    (void)id; (void)args;
    return make_jstr(DATA_PATH "main.200463000.com.rayark.implosion.obb");
}
static jobject m_retEmptyArray(jmethodID id, va_list args) {
    (void)id; (void)args;
    return (jobject)jni->NewObjectArray(&jni, 0, NULL, NULL);
}
static jobject m_getDeviceIds(jmethodID id, va_list args) {
    (void)id; (void)args;
    jintArray arr = jni->NewIntArray(&jni, 1);
    jint dev_id = 1;
    jni->SetIntArrayRegion(&jni, arr, 0, 1, &dev_id);
    return (jobject)arr;
}
static jobject m_getInputDevice(jmethodID id, va_list args) {
    (void)id;
    jint dev_id = va_arg(args, jint);
    return (dev_id == 1) ? input_vita_get_device_obj() : NULL;
}
static jobject m_ie_getDevice(jmethodID id, va_list args) {
    (void)id; (void)args;
    int dev_id = input_vita_is_key_event(fjni_cur_this)
        ? input_vita_ke_get_device_id(fjni_cur_this)
        : input_vita_me_get_device_id(fjni_cur_this);
    return (dev_id == 1) ? input_vita_get_device_obj() : NULL;
}
static jobject m_getMotionRanges(jmethodID id, va_list args) {
    (void)id; (void)args;
    return input_vita_get_motion_range_list_obj();
}
static jobject m_getMotionRange(jmethodID id, va_list args) {
    (void)id;
    jint axis = va_arg(args, jint);
    for (int i = 0; i < input_vita_range_count(); i++) {
        jobject mr = input_vita_range_get(i);
        if (input_vita_range_get_axis(mr) == axis) return mr;
    }
    return NULL;
}
static jint m_getSources(jmethodID id, va_list args) {
    (void)id; (void)args;
    return 0x01000601; // SOURCE_GAMEPAD | SOURCE_JOYSTICK | SOURCE_DPAD
}
static jint m_list_size(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (fjni_cur_this == input_vita_get_motion_range_list_obj()) return input_vita_range_count();
    return 0;
}
static jobject m_list_get(jmethodID id, va_list args) {
    (void)id;
    jint idx = va_arg(args, jint);
    if (fjni_cur_this == input_vita_get_motion_range_list_obj()) return input_vita_range_get(idx);
    return NULL;
}
static jobject m_iter_next(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (fjni_cur_this == input_vita_get_motion_range_iter_obj()) return input_vita_iter_next();
    return NULL;
}
static jint m_mr_getAxis(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_range_get_axis(fjni_cur_this); }
static jfloat m_mr_getMin(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_range_get_min(fjni_cur_this); }
static jfloat m_mr_getMax(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_range_get_max(fjni_cur_this); }
static jfloat m_mr_getFlat(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_range_get_flat(fjni_cur_this); }
static jfloat m_mr_getFuzz(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_range_get_fuzz(fjni_cur_this); }
static jfloat m_mr_getRange(jmethodID id, va_list args) {
    (void)id; (void)args;
    return input_vita_range_get_max(fjni_cur_this) - input_vita_range_get_min(fjni_cur_this);
}

// MotionEvent / KeyEvent JNI getters
static jobject m_me_obtain(jmethodID id, va_list args) {
    (void)id;
    jobject src = va_arg(args, jobject);
    return input_vita_me_obtain(src);
}
static jobject m_getDescriptor(jmethodID id, va_list args) {
    (void)id; (void)args;
    return make_jstr("psvita-controller-0001");
}
static jobject m_str_init(jmethodID id, va_list args) {
    (void)id; (void)args;
    return make_jstr("");
}
static jint m_ie_getAction(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (input_vita_is_key_event(fjni_cur_this)) return input_vita_ke_get_action(fjni_cur_this);
    return input_vita_me_get_action(fjni_cur_this);
}
static jint m_me_getActionMasked(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_me_get_action_masked(fjni_cur_this); }
static jint m_me_getActionIndex(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_me_get_action_index(fjni_cur_this); }
static jint m_ie_getSource(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (input_vita_is_motion_range(fjni_cur_this)) return input_vita_range_get_source(fjni_cur_this);
    if (input_vita_is_key_event(fjni_cur_this)) return input_vita_ke_get_source(fjni_cur_this);
    return input_vita_me_get_source(fjni_cur_this);
}
static jint m_ie_getDeviceId(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (input_vita_is_key_event(fjni_cur_this)) return input_vita_ke_get_device_id(fjni_cur_this);
    return input_vita_me_get_device_id(fjni_cur_this);
}
static jlong m_ie_getEventTime(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (input_vita_is_key_event(fjni_cur_this)) return input_vita_ke_get_event_time(fjni_cur_this);
    return input_vita_me_get_event_time(fjni_cur_this);
}
static jint m_me_getPointerCount(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_me_get_pointer_count(fjni_cur_this); }
static jint m_me_getPointerId(jmethodID id, va_list args) {
    (void)id;
    jint idx = va_arg(args, jint);
    return input_vita_me_get_pointer_id(fjni_cur_this, idx);
}
static jfloat m_me_getX0(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_me_get_x(fjni_cur_this, 0); }
static jfloat m_me_getX1(jmethodID id, va_list args) { (void)id; jint i = va_arg(args, jint); return input_vita_me_get_x(fjni_cur_this, i); }
static jfloat m_me_getY0(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_me_get_y(fjni_cur_this, 0); }
static jfloat m_me_getY1(jmethodID id, va_list args) { (void)id; jint i = va_arg(args, jint); return input_vita_me_get_y(fjni_cur_this, i); }
static jfloat m_me_getPressure0(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_me_get_pressure(fjni_cur_this, 0); }
static jfloat m_me_getPressure1(jmethodID id, va_list args) { (void)id; jint i = va_arg(args, jint); return input_vita_me_get_pressure(fjni_cur_this, i); }
static jint m_me_getToolType(jmethodID id, va_list args) { (void)id; jint i = va_arg(args, jint); return input_vita_me_get_tool_type(fjni_cur_this, i); }
static jfloat m_me_getAxisValue1(jmethodID id, va_list args) { (void)id; jint ax = va_arg(args, jint); return input_vita_me_get_axis_value(fjni_cur_this, ax, 0); }
static jfloat m_me_getAxisValue2(jmethodID id, va_list args) {
    (void)id;
    jint ax = va_arg(args, jint);
    jint pi = va_arg(args, jint);
    return input_vita_me_get_axis_value(fjni_cur_this, ax, pi);
}
static jint m_ke_getKeyCode(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_ke_get_key_code(fjni_cur_this); }
static jint m_ke_getScanCode(jmethodID id, va_list args) { (void)id; (void)args; return input_vita_ke_get_scan_code(fjni_cur_this); }
static jfloat m_ret0_float(jmethodID id, va_list args) { (void)id; (void)args; return 0.0f; }

// Persistent SharedPreferences helpers
static jint m_prefs_getInt(jmethodID id, va_list args) {
    (void)id;
    jstring jkey = va_arg(args, jstring);
    jint defv = va_arg(args, jint);
    if (fjni_cur_this != (jobject)&g_obj_prefs || !jkey) return defv;
    const char *k = jni->GetStringUTFChars(&jni, jkey, NULL);
    jint res = k ? (jint)prefs_store_get_int(k, (int)defv) : defv;
    if (k) jni->ReleaseStringUTFChars(&jni, jkey, (char *)k);
    return res;
}
static jfloat m_prefs_getFloat(jmethodID id, va_list args) {
    (void)id;
    jstring jkey = va_arg(args, jstring);
    double defv = va_arg(args, double);
    if (fjni_cur_this != (jobject)&g_obj_prefs || !jkey) return (jfloat)defv;
    const char *k = jni->GetStringUTFChars(&jni, jkey, NULL);
    jfloat res = k ? (jfloat)prefs_store_get_float(k, (float)defv) : (jfloat)defv;
    if (k) jni->ReleaseStringUTFChars(&jni, jkey, (char *)k);
    return res;
}
static jboolean m_prefs_getBool(jmethodID id, va_list args) {
    (void)id;
    jstring jkey = va_arg(args, jstring);
    jboolean defv = (jboolean)va_arg(args, int);
    if (fjni_cur_this != (jobject)&g_obj_prefs || !jkey) return defv;
    const char *k = jni->GetStringUTFChars(&jni, jkey, NULL);
    jboolean res = k ? (prefs_store_get_bool(k, defv != 0) ? JNI_TRUE : JNI_FALSE) : defv;
    if (k) jni->ReleaseStringUTFChars(&jni, jkey, (char *)k);
    return res;
}
static jboolean m_prefs_contains(jmethodID id, va_list args) {
    (void)id;
    jstring jkey = va_arg(args, jstring);
    if (!jkey) return JNI_FALSE;
    const char *k = jni->GetStringUTFChars(&jni, jkey, NULL);
    jboolean res = (k && prefs_store_contains(k)) ? JNI_TRUE : JNI_FALSE;
    if (k) jni->ReleaseStringUTFChars(&jni, jkey, (char *)k);
    return res;
}
static jobject m_prefs_putInt(jmethodID id, va_list args) {
    (void)id;
    jstring jkey = va_arg(args, jstring);
    jint val = va_arg(args, jint);
    if (jkey) {
        const char *k = jni->GetStringUTFChars(&jni, jkey, NULL);
        if (k) { prefs_store_put_int(k, (int)val); jni->ReleaseStringUTFChars(&jni, jkey, (char *)k); }
    }
    return (jobject)&g_obj_prefs_editor;
}
static jobject m_prefs_putFloat(jmethodID id, va_list args) {
    (void)id;
    jstring jkey = va_arg(args, jstring);
    double val = va_arg(args, double);
    if (jkey) {
        const char *k = jni->GetStringUTFChars(&jni, jkey, NULL);
        if (k) { prefs_store_put_float(k, (float)val); jni->ReleaseStringUTFChars(&jni, jkey, (char *)k); }
    }
    return (jobject)&g_obj_prefs_editor;
}
static jobject m_prefs_putBool(jmethodID id, va_list args) {
    (void)id;
    jstring jkey = va_arg(args, jstring);
    jboolean val = (jboolean)va_arg(args, int);
    if (jkey) {
        const char *k = jni->GetStringUTFChars(&jni, jkey, NULL);
        if (k) { prefs_store_put_bool(k, val != 0); jni->ReleaseStringUTFChars(&jni, jkey, (char *)k); }
    }
    return (jobject)&g_obj_prefs_editor;
}
static jobject m_prefs_putString(jmethodID id, va_list args) {
    (void)id;
    jstring jkey = va_arg(args, jstring);
    jstring jval = va_arg(args, jstring);
    if (jkey) {
        const char *k = jni->GetStringUTFChars(&jni, jkey, NULL);
        const char *v = jval ? jni->GetStringUTFChars(&jni, jval, NULL) : "";
        if (k) { prefs_store_put_string(k, v ? v : ""); jni->ReleaseStringUTFChars(&jni, jkey, (char *)k); }
        if (jval && v) jni->ReleaseStringUTFChars(&jni, jval, (char *)v);
    }
    return (jobject)&g_obj_prefs_editor;
}
static jobject m_prefs_remove(jmethodID id, va_list args) {
    (void)id;
    jstring jkey = va_arg(args, jstring);
    if (jkey) {
        const char *k = jni->GetStringUTFChars(&jni, jkey, NULL);
        if (k) { prefs_store_remove(k); jni->ReleaseStringUTFChars(&jni, jkey, (char *)k); }
    }
    return (jobject)&g_obj_prefs_editor;
}
static jobject m_prefs_clear(jmethodID id, va_list args) {
    (void)id; (void)args;
    prefs_store_clear();
    return (jobject)&g_obj_prefs_editor;
}
static void m_prefs_apply(jmethodID id, va_list args) {
    (void)id; (void)args;
    prefs_store_save();
}
static jboolean m_prefs_commit(jmethodID id, va_list args) {
    (void)id; (void)args;
    prefs_store_save();
    return JNI_TRUE;
}
static jobject m_getInstallerPkg(jmethodID id, va_list args) {
    (void)id; (void)args;
    return make_jstr("com.android.vending");
}
static jobject m_uri_encode(jmethodID id, va_list args) {
    (void)id;
    jstring js = va_arg(args, jstring);
    return js ? (jobject)js : (jobject)make_jstr("");
}
static jobject m_newInterfaceProxy(jmethodID id, va_list args) {
    (void)id;
    jlong ptr = va_arg(args, jlong);
    if (ptr != 0) {
        g_choreo_proxy_ptr = ptr;
        LOGI("[JNI] newInterfaceProxy(ptr=0x%llx)", (unsigned long long)ptr);
    }
    return (jobject)&g_obj_generic;
}

static jobject m_obtainMessage(jmethodID id, va_list args) {
    (void)id;
    jint what = va_arg(args, jint);
    g_msg_what = what;
    return (jobject)&g_obj_message;
}

typedef struct {
    jlong proxy_ptr;
    jint what;
} HandlerMsgArgs;

static int handler_msg_thread(SceSize args, void *argp) {
    diag_register_thread();
    (void)args;
    HandlerMsgArgs *a = (HandlerMsgArgs *)argp;
    jlong proxy_ptr = a->proxy_ptr;
    jint what = a->what;
    sceKernelDelayThread(2000); // yield briefly so main thread enters cond_wait
    typedef jobject (*invoke_fn)(JNIEnv *, jclass, jlong, jclass, jobject, jobjectArray);
    invoke_fn fn = (invoke_fn)unity_jni_get_native("invoke");
    if (fn && proxy_ptr) {
        jclass cb_cls = intern_class("android/os/Handler$Callback");
        jmethodID hm_mid = jni->GetMethodID(&jni, cb_cls, "handleMessage", "(Landroid/os/Message;)Z");
        jobjectArray jargs = jni->NewObjectArray(&jni, 1, intern_class("android/os/Message"), (jobject)&g_obj_message);
        LOGI("[JNI] HandlerThread dispatching handleMessage(what=%d, ptr=0x%llx, mid=%p)", (int)what, (unsigned long long)proxy_ptr, hm_mid);
        fn(&jni, NULL, proxy_ptr, cb_cls, (jobject)hm_mid, jargs);
        LOGI("[JNI] HandlerThread handleMessage(what=%d) returned", (int)what);
    }
    diag_unregister_thread();
    sceKernelExitDeleteThread(0);
    return 0;
}

static void m_sendToTarget(jmethodID id, va_list args) {
    (void)id; (void)args;
    HandlerMsgArgs a;
    a.proxy_ptr = g_choreo_proxy_ptr;
    a.what = g_msg_what;
    SceUID th = sceKernelCreateThread("jni_handler", handler_msg_thread, 0x10000100, 0x20000, 0, egl_shim_audio_cpu_mask(), NULL);
    if (th >= 0) {
        if (sceKernelStartThread(th, sizeof(a), &a) < 0)
            sceKernelDeleteThread(th);
    }
}

static jobject m_retGenericObj(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_generic; }
static jobject m_retNullObj(jmethodID id, va_list args) { (void)id; (void)args; return NULL; }
static jobject get_string_impl(jobject self, jobject arg0, jobject arg1) {
    if (self == (jobject)&g_obj_bundle) {
        const char *key = arg0 ? jni->GetStringUTFChars(&jni, (jstring)arg0, NULL) : NULL;
        jobject res = NULL;
        if (key && strcmp(key, "unity.build-id") == 0) {
            res = make_jstr("9bbdecee-e0b0-4f0d-9634-982e650f0378");
            LOGI("[JNI] Bundle.getString(\"unity.build-id\") -> \"9bbdecee-e0b0-4f0d-9634-982e650f0378\"");
        } else {
            LOGI("[JNI] Bundle.getString(\"%s\") -> NULL", key ? key : "(null)");
        }
        if (arg0 && key) jni->ReleaseStringUTFChars(&jni, (jstring)arg0, (char *)key);
        return res;
    }
    if (self == (jobject)&g_obj_prefs) {
        const char *k = arg0 ? jni->GetStringUTFChars(&jni, (jstring)arg0, NULL) : NULL;
        const char *stored = k ? prefs_store_get_string(k, NULL) : NULL;
        jobject res = stored ? (jobject)make_jstr(stored) : (arg1 ? arg1 : (jobject)make_jstr(""));
        if (arg0 && k) jni->ReleaseStringUTFChars(&jni, (jstring)arg0, (char *)k);
        return res;
    }
    return make_jstr("psvita-implosion-0001");
}

static jobject m_getString(jmethodID id, va_list args) {
    (void)id;
    jobject a0 = va_arg(args, jobject);
    jobject a1 = (fjni_cur_this == (jobject)&g_obj_prefs) ? va_arg(args, jobject) : NULL;
    return get_string_impl(fjni_cur_this, a0, a1);
}

static jobject class_for_name_impl(jstring jname) {
    if (!jname) return NULL;
    const char *s = jni->GetStringUTFChars(&jni, jname, NULL);
    if (!s) return NULL;
    char slash[256];
    size_t i = 0;
    for (; s[i] && i < sizeof(slash) - 1; i++) {
        slash[i] = (s[i] == '.') ? '/' : s[i];
    }
    slash[i] = '\0';
    jni->ReleaseStringUTFChars(&jni, jname, (char *)s);
    return (jobject)intern_class(slash);
}

static jobject m_class_forName(jmethodID id, va_list args) {
    (void)id;
    jstring jname = va_arg(args, jstring);
    return class_for_name_impl(jname);
}

// StringBuilder methods
static jobject m_sb_init(jmethodID id, va_list args) {
    (void)id; (void)args;
    g_sb_buf[0] = '\0';
    return (jobject)&g_obj_stringbuilder;
}
static jobject m_sb_append_str(jmethodID id, va_list args) {
    (void)id;
    jstring js = va_arg(args, jstring);
    if (js) {
        const char *s = jni->GetStringUTFChars(&jni, js, NULL);
        if (s) {
            size_t cur = strlen(g_sb_buf);
            if (cur < sizeof(g_sb_buf) - 1) {
                snprintf(g_sb_buf + cur, sizeof(g_sb_buf) - cur, "%s", s);
            }
            jni->ReleaseStringUTFChars(&jni, js, (char *)s);
        }
    }
    return (jobject)&g_obj_stringbuilder;
}
static jobject m_sb_append_int(jmethodID id, va_list args) {
    (void)id;
    jint v = va_arg(args, jint);
    size_t cur = strlen(g_sb_buf);
    if (cur < sizeof(g_sb_buf) - 1) {
        snprintf(g_sb_buf + cur, sizeof(g_sb_buf) - cur, "%d", (int)v);
    }
    return (jobject)&g_obj_stringbuilder;
}
static jobject m_toString(jmethodID id, va_list args) {
    (void)id; (void)args;
    return make_jstr(g_sb_buf[0] ? g_sb_buf : "com.unity3d.player.UnityPlayer");
}

// java/lang/String.length() -> I
static jint m_string_length(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (!fjni_cur_this) return 0;
    return (jint)jni->GetStringLength(&jni, (jstring)fjni_cur_this);
}

// AssetManager.open(String) -> InputStream
static jobject m_asset_open(jmethodID id, va_list args) {
    (void)id;
    jstring jpath = va_arg(args, jstring);
    const char *path = NULL;
    if (jpath) {
        path = jni->GetStringUTFChars(&jni, jpath, NULL);
    }
    LOGI("[JNI] AssetManager.open(\"%s\") -> NULL", path ? path : "(null)");
    if (path) {
        jni->ReleaseStringUTFChars(&jni, jpath, (char *)path);
    }
    return NULL;
}

static jclass my_GetObjectClass(JNIEnv *env, jobject obj);

static jobject m_getClass(jmethodID id, va_list args) {
    (void)id; (void)args;
    return (jobject)my_GetObjectClass(&jni, fjni_cur_this);
}

static jobject m_findLibrary(jmethodID id, va_list args) {
    (void)id;
    jstring jname = va_arg(args, jstring);
    const char *name = jname ? jni->GetStringUTFChars(&jni, jname, NULL) : NULL;
    char full[256];
    snprintf(full, sizeof(full), "/data/app/lib/lib%s.so", name ? name : "");
    LOGI("[JNI] ClassLoader.findLibrary(\"%s\") -> \"%s\"", name ? name : "(null)", full);
    if (name) jni->ReleaseStringUTFChars(&jni, jname, (char *)name);
    return make_jstr(full);
}

static jboolean m_str_equals(jmethodID id, va_list args) {
    (void)id;
    jobject other = va_arg(args, jobject);
    if (fjni_cur_this == other) return JNI_TRUE;
    if (!fjni_cur_this || !other) return JNI_FALSE;
    const char *s1 = jni->GetStringUTFChars(&jni, (jstring)fjni_cur_this, NULL);
    const char *s2 = jni->GetStringUTFChars(&jni, (jstring)other, NULL);
    jboolean eq = (s1 && s2 && strcmp(s1, s2) == 0) ? JNI_TRUE : JNI_FALSE;
    if (s1) jni->ReleaseStringUTFChars(&jni, (jstring)fjni_cur_this, (char *)s1);
    if (s2) jni->ReleaseStringUTFChars(&jni, (jstring)other, (char *)s2);
    return eq;
}

static jobject m_alert_setText(jmethodID id, va_list args) {
    jstring jtxt = va_arg(args, jstring);
    const char *txt = jtxt ? jni->GetStringUTFChars(&jni, jtxt, NULL) : NULL;
    LOGW("[JNI] AlertDialog(%d): \"%s\"", (int)(intptr_t)id, txt ? txt : "(null)");
    if (txt) jni->ReleaseStringUTFChars(&jni, jtxt, (char *)txt);
    return (jobject)&g_obj_alert_builder;
}

static jobject m_retAlertBuilder(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_alert_builder; }
static jobject m_retAlertDialog(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_alert_dialog; }
static jobject m_retPrefs(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_prefs; }
static jobject m_retPrefsEditor(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_prefs_editor; }
static jobject m_retMap(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_map; }
static jobject m_retSet(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_set; }
static jobject m_retIterator(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (fjni_cur_this == input_vita_get_motion_range_list_obj()) {
        input_vita_iter_reset();
        return input_vita_get_motion_range_iter_obj();
    }
    return (jobject)&g_obj_iterator;
}
static jboolean m_iter_hasNext(jmethodID id, va_list args) {
    (void)id; (void)args;
    if (fjni_cur_this == input_vita_get_motion_range_iter_obj()) {
        return input_vita_iter_has_next() ? JNI_TRUE : JNI_FALSE;
    }
    return JNI_FALSE;
}

static jint m_parseInt(jmethodID id, va_list args) {
    (void)id;
    jstring js = va_arg(args, jstring);
    if (!js) return 0;
    const char *s = jni->GetStringUTFChars(&jni, js, NULL);
    jint v = s ? (jint)atoi(s) : 0;
    if (s) jni->ReleaseStringUTFChars(&jni, js, (char *)s);
    return v;
}

static jobject refl_get_ctor_impl(jclass cls, jstring jsig) {
    const char *sig = jsig ? jni->GetStringUTFChars(&jni, jsig, NULL) : "()V";
    jmethodID mid = jni->GetMethodID(&jni, cls, "<init>", sig ? sig : "()V");
    if (!mid) mid = jni->GetMethodID(&jni, intern_class("java/lang/Object"), "<init>", "()V");
    if (jsig && sig) jni->ReleaseStringUTFChars(&jni, jsig, (char *)sig);
    return (jobject)mid;
}

static jobject refl_get_method_impl(jclass cls, jstring jname, jstring jsig, jboolean is_static) {
    const char *name = jname ? jni->GetStringUTFChars(&jni, jname, NULL) : "";
    const char *sig = jsig ? jni->GetStringUTFChars(&jni, jsig, NULL) : "()V";
    jmethodID mid = is_static
        ? jni->GetStaticMethodID(&jni, cls, name ? name : "", sig ? sig : "()V")
        : jni->GetMethodID(&jni, cls, name ? name : "", sig ? sig : "()V");
    if (jname && name) jni->ReleaseStringUTFChars(&jni, jname, (char *)name);
    if (jsig && sig) jni->ReleaseStringUTFChars(&jni, jsig, (char *)sig);
    return (jobject)mid;
}

static jobject refl_get_field_impl(jclass cls, jstring jname, jstring jsig, jboolean is_static) {
    const char *name = jname ? jni->GetStringUTFChars(&jni, jname, NULL) : "";
    const char *sig = jsig ? jni->GetStringUTFChars(&jni, jsig, NULL) : "I";
    jfieldID fid = is_static
        ? jni->GetStaticFieldID(&jni, cls, name ? name : "", sig ? sig : "I")
        : jni->GetFieldID(&jni, cls, name ? name : "", sig ? sig : "I");
    if (jname && name) jni->ReleaseStringUTFChars(&jni, jname, (char *)name);
    if (jsig && sig) jni->ReleaseStringUTFChars(&jni, jsig, (char *)sig);
    return (jobject)fid;
}

static jobject m_refl_getConstructorID(jmethodID id, va_list args) {
    (void)id;
    jclass cls = va_arg(args, jclass);
    jstring jsig = va_arg(args, jstring);
    return refl_get_ctor_impl(cls, jsig);
}
static jobject m_refl_getMethodID(jmethodID id, va_list args) {
    (void)id;
    jclass cls = va_arg(args, jclass);
    jstring jname = va_arg(args, jstring);
    jstring jsig = va_arg(args, jstring);
    jboolean is_static = (jboolean)va_arg(args, int);
    return refl_get_method_impl(cls, jname, jsig, is_static);
}
static jobject m_refl_getFieldID(jmethodID id, va_list args) {
    (void)id;
    jclass cls = va_arg(args, jclass);
    jstring jname = va_arg(args, jstring);
    jstring jsig = va_arg(args, jstring);
    jboolean is_static = (jboolean)va_arg(args, int);
    return refl_get_field_impl(cls, jname, jsig, is_static);
}
static jobject m_refl_newProxyInstance(jmethodID id, va_list args) {
    (void)id;
    jint handle = va_arg(args, jint);
    return alloc_jni_proxy(handle);
}

// Offline Google Play Games JNI stubs: immediately report SIGN_IN_REQUIRED (4)
// via ResultCallback.onResult so SocialManager enters offline mode without waiting for timeout.
static uint64_t g_gpg_fetch_us = 0;

static jobject m_gpg_fetchToken(jmethodID id, va_list args) {
    (void)id; (void)args;
    g_gpg_fetch_us = sceKernelGetProcessTimeWide();
    static int logged = 0;
    if (!logged++) {
        LOGI("[GPG] HelperFragment.fetchToken() -> offline PendingResult (SIGN_IN_REQUIRED)");
    }
    return (jobject)&g_obj_gpg_pending;
}

static void gpg_invoke_result_cb(jobject cb) {
    if (!is_jni_proxy(cb)) {
        LOGW("[GPG] setResultCallback called with non-proxy obj=%p", cb);
        return;
    }
    typedef jobject (*proxy_invoke_fn)(JNIEnv *, jclass, jint, jstring, jobjectArray);
    proxy_invoke_fn inv = (proxy_invoke_fn)unity_jni_get_native("nativeProxyInvoke");
    if (!inv) {
        LOGW("[GPG] nativeProxyInvoke not registered yet!");
        return;
    }
    uint64_t now = sceKernelGetProcessTimeWide();
    double dt_ms = (g_gpg_fetch_us > 0 && now >= g_gpg_fetch_us)
        ? ((double)(now - g_gpg_fetch_us) / 1000.0) : 0.0;
    jint handle = ((const JniProxyObj *)cb)->handle;
    jobjectArray arr = jni->NewObjectArray(&jni, 1, intern_class("java/lang/Object"), (jobject)&g_obj_gpg_result);
    LOGI("[GPG] setResultCallback -> invoking onResult(SIGN_IN_REQUIRED=4) on proxy handle=%d (dt=%.2fms)",
         (int)handle, dt_ms);
    inv(&jni, NULL, handle, make_jstr("onResult"), arr);
}

static void m_gpg_setResultCallback(jmethodID id, va_list args) {
    (void)id;
    jobject cb = va_arg(args, jobject);
    gpg_invoke_result_cb(cb);
}

static jobject m_gpg_getStatus(jmethodID id, va_list args) {
    (void)id; (void)args;
    return (jobject)&g_obj_gpg_result;
}

static jint m_gpg_getStatusCode(jmethodID id, va_list args) {
    (void)id; (void)args;
    static int logged = 0;
    if (!logged++) {
        LOGI("[GPG] TokenResult.getStatusCode() -> 4 (CommonStatusCodes.SIGN_IN_REQUIRED)");
    }
    return 4; // CommonStatusCodes.SIGN_IN_REQUIRED
}

static jobject m_retEmptyStr(jmethodID id, va_list args) {
    (void)id; (void)args;
    return make_jstr("");
}

// EasyMovieTexture JNI shims (backed by SceAvPlayer + static fallback in video_vita.c)
static jobject m_vid_init(jmethodID id, va_list args) { (void)id; (void)args; return video_vita_create_obj(); }
static jint m_vid_initNative(jmethodID id, va_list args) { (void)id; (void)args; return video_vita_init_native(fjni_cur_this); }
static void m_vid_setSplitOBB(jmethodID id, va_list args) {
    (void)id;
    jboolean is_split = (jboolean)va_arg(args, int);
    jstring jpath = va_arg(args, jstring);
    const char *p = jpath ? jni->GetStringUTFChars(&jni, jpath, NULL) : NULL;
    video_vita_set_split_obb(fjni_cur_this, is_split != 0, p);
    if (jpath && p) jni->ReleaseStringUTFChars(&jni, jpath, (char *)p);
}
static void m_vid_setFileName(jmethodID id, va_list args) {
    (void)id;
    jstring jfn = va_arg(args, jstring);
    const char *fn = jfn ? jni->GetStringUTFChars(&jni, jfn, NULL) : NULL;
    video_vita_set_filename(fjni_cur_this, fn);
    if (jfn && fn) jni->ReleaseStringUTFChars(&jni, jfn, (char *)fn);
}
static jboolean m_vid_load(jmethodID id, va_list args) { (void)id; (void)args; return video_vita_load(fjni_cur_this); }
static void m_vid_setLooping(jmethodID id, va_list args) { (void)id; video_vita_set_looping(fjni_cur_this, va_arg(args, int)); }
static jint m_vid_getWidth(jmethodID id, va_list args) { (void)id; (void)args; return video_vita_get_width(fjni_cur_this); }
static jint m_vid_getHeight(jmethodID id, va_list args) { (void)id; (void)args; return video_vita_get_height(fjni_cur_this); }
static void m_vid_setUnityTex(jmethodID id, va_list args) { (void)id; video_vita_set_unity_texture(fjni_cur_this, va_arg(args, jint)); }
static void m_vid_setWinSize(jmethodID id, va_list args) { (void)id; (void)args; video_vita_set_window_size(fjni_cur_this); }
static jboolean m_vid_isUpdateFrame(jmethodID id, va_list args) { (void)id; (void)args; return video_vita_is_update_frame(fjni_cur_this); }
static void m_vid_updateTex(jmethodID id, va_list args) { (void)id; (void)args; video_vita_update_texture(fjni_cur_this); }
static jint m_vid_getStatus(jmethodID id, va_list args) { (void)id; (void)args; return video_vita_get_status(fjni_cur_this); }
static jint m_vid_getSeekPos(jmethodID id, va_list args) { (void)id; (void)args; return video_vita_get_seek_pos(fjni_cur_this); }
static void m_vid_setSeekPos(jmethodID id, va_list args) { (void)id; video_vita_set_seek_pos(fjni_cur_this, va_arg(args, jint)); }
static void m_vid_play(jmethodID id, va_list args) { (void)id; video_vita_play(fjni_cur_this, va_arg(args, jint)); }
static void m_vid_pause(jmethodID id, va_list args) { (void)id; (void)args; video_vita_pause(fjni_cur_this); }
static void m_vid_replay(jmethodID id, va_list args) { (void)id; (void)args; video_vita_replay(fjni_cur_this); }
static void m_vid_stop(jmethodID id, va_list args) { (void)id; (void)args; video_vita_stop(fjni_cur_this); }
static void m_vid_reset(jmethodID id, va_list args) { (void)id; (void)args; video_vita_reset(fjni_cur_this); }
static void m_vid_unload(jmethodID id, va_list args) { (void)id; (void)args; video_vita_unload(fjni_cur_this); }
static void m_vid_destroy(jmethodID id, va_list args) { (void)id; (void)args; video_vita_destroy(fjni_cur_this); }
static void m_vid_setNotReady(jmethodID id, va_list args) { (void)id; (void)args; video_vita_set_not_ready(fjni_cur_this); }
static void m_vid_setVolume(jmethodID id, va_list args) { (void)id; video_vita_set_volume(fjni_cur_this, (float)va_arg(args, double)); }
static jint m_vid_getDuration(jmethodID id, va_list args) { (void)id; (void)args; return video_vita_get_duration(fjni_cur_this); }
static jint m_vid_getSeekPercent(jmethodID id, va_list args) { (void)id; (void)args; return video_vita_get_seek_percent(fjni_cur_this); }

static jint m_ret0_int(jmethodID id, va_list args) { (void)id; (void)args; return 0; }
static jint m_ret1_int(jmethodID id, va_list args) { (void)id; (void)args; return 1; }
static jint m_getWidth(jmethodID id, va_list args) { (void)id; (void)args; return egl_shim_get_display_width(); }
static jint m_getHeight(jmethodID id, va_list args) { (void)id; (void)args; return egl_shim_get_display_height(); }
static jint m_getRotation(jmethodID id, va_list args) { (void)id; (void)args; return 1; } // ROTATION_90 (landscape)
static jfloat m_getRefreshRate(jmethodID id, va_list args) { (void)id; (void)args; return 60.0f; }
static jfloat m_getDensity(jmethodID id, va_list args) { (void)id; (void)args; return 1.0f; }
static jboolean m_retFalse(jmethodID id, va_list args) { (void)id; (void)args; return JNI_FALSE; }
static jboolean m_retTrue(jmethodID id, va_list args) { (void)id; (void)args; return JNI_TRUE; }
static jlong m_ret0_long(jmethodID id, va_list args) { (void)id; (void)args; return 0; }
static void m_nop_void(jmethodID id, va_list args) { (void)id; (void)args; }

enum {
    MID_getPackageName = 1,
    MID_getPackageCodePath,
    MID_getPackageResourcePath,
    MID_getApplicationContext,
    MID_getApplicationInfo,
    MID_getAssets,
    MID_getResources,
    MID_getPackageManager,
    MID_getPackageInfo,
    MID_getContentResolver,
    MID_getSystemService,
    MID_getWindowManager,
    MID_getWindow,
    MID_getDecorView,
    MID_getDefaultDisplay,
    MID_getDisplayMetrics,
    MID_getConfiguration,
    MID_getFilesDir,
    MID_getCacheDir,
    MID_getExternalFilesDir,
    MID_getObbDir,
    MID_getObbDirs,
    MID_getExternalStorageDirectory,
    MID_getExternalStorageState,
    MID_getAbsolutePath,
    MID_getPath,
    MID_getDefaultLocale,
    MID_getLanguage,
    MID_getCountry,
    MID_getProperty,
    MID_getClassLoader,
    MID_getName,
    MID_getWidth,
    MID_getHeight,
    MID_getRotation,
    MID_getRefreshRate,
    MID_getDensity,
    MID_getMetrics,
    MID_getRealMetrics,
    MID_getSize,
    MID_getRealSize,
    MID_getNetworkConnectivity,
    MID_getSplashMode,
    MID_executeGLThreadJobs,
    MID_kill,
    MID_pauseJava,
    MID_resumeJava,
    MID_disableLogger,
    MID_setCharacterLimit,
    MID_showSoftInput,
    MID_hideSoftInput,
    MID_reportSoftInputStr,
    MID_getObbPath,
    MID_list,
    MID_getInt,
    MID_getBoolean,
    MID_getLong,
    MID_getString,
    MID_nopVoid,
    MID_retZeroInt,
    MID_retTrue,
    MID_retFalse,
    MID_sb_init,
    MID_sb_append_str,
    MID_sb_append_int,
    MID_toString,
    MID_string_length,
    MID_asset_open,
    MID_close,
    MID_retNullObj,
    MID_getIntent,
    MID_getExtras,
    MID_getSettingsXml,
    MID_showVideoPlayer,
    MID_displayChanged,
    MID_initializeGoogleAr,
    MID_newInterfaceProxy,
    MID_obj_init,
    MID_exists,
    MID_mkdirs,
    MID_isDirectory,
    MID_getClass,
    MID_findLibrary,
    MID_runOnUiThread,
    MID_getSharedPreferences,
    MID_edit,
    MID_getAll,
    MID_entrySet,
    MID_iterator,
    MID_hasNext,
    MID_putInt,
    MID_putString,
    MID_putFloat,
    MID_putBoolean,
    MID_apply,
    MID_commit,
    MID_getMainLooper,
    MID_handler_init,
    MID_post,
    MID_postDelayed,
    MID_alert_init,
    MID_alert_setTitle,
    MID_alert_setMessage,
    MID_alert_setButton,
    MID_alert_create,
    MID_alert_show_obj,
    MID_alert_show_void,
    MID_equals,
    MID_getParent,
    MID_setThreadPriority,
    MID_getDisplay,
    MID_getDisplayId,
    MID_metrics_init,
    MID_getRootWindowInsets,
    MID_onApplyWindowInsets,
    MID_setOnApplyWindowInsetsListener,
    MID_addOnLayoutChangeListener,
    MID_getAttributes,
    MID_setRequestedOrientation,
    MID_uri_encode,
    MID_uri_decode,
    MID_contains,
    MID_checkCallingOrSelfPermission,
    MID_getInstallerPackageName,
    MID_hasVibrator,
    MID_getSelectedRoute,
    MID_getDeviceIds,
    MID_registerInputDeviceListener,
    MID_addPhoneCallListener,
    MID_handleMessage,
    MID_doFrame,
    MID_handler_thread_init,
    MID_thread_start,
    MID_getLooper,
    MID_obtainMessage,
    MID_sendToTarget,
    MID_boolean_init,
    MID_choreo_getInstance,
    MID_postFrameCallback,
    MID_removeFrameCallback,
    MID_refl_getConstructorID,
    MID_refl_getMethodID,
    MID_refl_getFieldID,
    MID_refl_newProxyInstance,
    MID_parseInt,
    MID_isBluetoothA2dpOn,
    MID_isSustainedPerformanceModeSupported,
    MID_system_load,
    MID_registerDisplayListener,
    MID_class_forName,
    MID_fmod_init,
    MID_fmod_start,
    MID_fmod_stop,
    MID_fmod_close,
    MID_fmod_isRunning,
    MID_fmod_startRecord,
    MID_fmod_stopRecord,
    MID_hasSystemFeature,
    MID_prefs_getFloat,
    MID_prefs_remove,
    MID_prefs_clear,
    MID_getInputDeviceIds,
    MID_getDevice,
    MID_ie_getDevice,
    MID_getInputDevice,
    MID_getSources,
    MID_getMotionRanges,
    MID_getMotionRange,
    MID_list_size,
    MID_list_get,
    MID_iter_next,
    MID_mr_getAxis,
    MID_mr_getMin,
    MID_mr_getMax,
    MID_mr_getFlat,
    MID_mr_getFuzz,
    MID_mr_getRange,
    MID_ie_getAction,
    MID_me_getActionMasked,
    MID_me_getActionIndex,
    MID_ie_getSource,
    MID_ie_getDeviceId,
    MID_ie_getEventTime,
    MID_ie_getDownTime,
    MID_me_getPointerCount,
    MID_me_getPointerId,
    MID_me_getX0,
    MID_me_getX1,
    MID_me_getY0,
    MID_me_getY1,
    MID_me_getPressure0,
    MID_me_getPressure1,
    MID_me_getToolType,
    MID_me_getAxisValue1,
    MID_me_getAxisValue2,
    MID_me_getHistorySize,
    MID_me_getButtonState,
    MID_ie_getMetaState,
    MID_ie_getFlags,
    MID_ke_getKeyCode,
    MID_ke_getScanCode,
    MID_ke_getRepeatCount,
    MID_ke_getUnicodeChar,
    MID_ke_getCharacters,
    MID_me_getSize,
    MID_me_getTouchMajor,
    MID_me_getTouchMinor,
    MID_me_getOrientation,
    MID_system_identityHashCode,
    MID_me_obtain,
    MID_getDescriptor,
    MID_str_init,
    MID_gpg_fetchToken,
    MID_gpg_setResultCallback,
    MID_gpg_getStatus,
    MID_gpg_getStatusCode,
    MID_gpg_getAuthCode,
    MID_gpg_getEmail,
    MID_gpg_getIdToken,
    MID_retEmptyStr,
    MID_vid_init,
    MID_vid_initNative,
    MID_vid_setSplitOBB,
    MID_vid_setFileName,
    MID_vid_load,
    MID_vid_setLooping,
    MID_vid_getWidth,
    MID_vid_getHeight,
    MID_vid_setUnityTex,
    MID_vid_setWinSize,
    MID_vid_isUpdateFrame,
    MID_vid_updateTex,
    MID_vid_getStatus,
    MID_vid_getSeekPos,
    MID_vid_setSeekPos,
    MID_vid_play,
    MID_vid_pause,
    MID_vid_replay,
    MID_vid_stop,
    MID_vid_reset,
    MID_vid_unload,
    MID_vid_destroy,
    MID_vid_setNotReady,
    MID_vid_setVolume,
    MID_vid_getDuration,
    MID_vid_getSeekPercent,
};

enum {
    FID_SDK_INT = 1,
    FID_MODEL,
    FID_BRAND,
    FID_MANUFACTURER,
    FID_DEVICE,
    FID_HARDWARE,
    FID_PRODUCT,
    FID_CPU_ABI,
    FID_RELEASE,
    FID_ID,
    FID_INCREMENTAL,
    FID_TAGS,
    FID_sourceDir,
    FID_publicSourceDir,
    FID_splitPublicSourceDirs,
    FID_nativeLibraryDir,
    FID_dataDir,
    FID_widthPixels,
    FID_heightPixels,
    FID_density,
    FID_densityDpi,
    FID_xdpi,
    FID_ydpi,
    FID_currentActivity,
    FID_versionCode,
    FID_versionName,
    FID_orientation,
    FID_GET_META_DATA,
    FID_metaData,
    FID_ANDROID_ID,
    FID_LOCATION_SERVICE,
    FID_MODE_PRIVATE,
    FID_MEDIA_MOUNTED,
    FID_DISPLAY_SERVICE,
    FID_VIBRATOR_SERVICE,
    FID_MEDIA_ROUTER_SERVICE,
    FID_PERMISSION_GRANTED,
    FID_ROUTE_TYPE_LIVE_VIDEO,
    FID_LAYOUT_IN_DISPLAY_CUTOUT_MODE_NEVER,
    FID_layoutInDisplayCutoutMode,
    FID_SCREEN_ORIENTATION_UNSPECIFIED,
    FID_SCREEN_ORIENTATION_PORTRAIT,
    FID_SCREEN_ORIENTATION_REVERSE_PORTRAIT,
    FID_SCREEN_ORIENTATION_LANDSCAPE,
    FID_SCREEN_ORIENTATION_REVERSE_LANDSCAPE,
    FID_SCREEN_ORIENTATION_FULL_SENSOR,
    FID_what,
    FID_POWER_SERVICE,
    FID_AUDIO_SERVICE,
    FID_FEATURE_AUDIO_LOW_LATENCY,
    FID_PROPERTY_OUTPUT_FRAMES_PER_BUFFER,
    FID_PROPERTY_OUTPUT_SAMPLE_RATE,
    FID_KEYCODE_VOLUME_DOWN,
    FID_KEYCODE_VOLUME_UP,
    FID_KEYCODE_ZOOM_OUT,
    FID_KEYCODE_ZOOM_IN,
    FID_KEYCODE_CAMERA,
    FID_KEYCODE_BACK,
    FID_KEYCODE_MENU,
    FID_KEYCODE_HOME,
    FID_KEYCODE_DPAD_CENTER,
};

NameToMethodID nameToMethodId[] = {
    { MID_getPackageName, "getPackageName", METHOD_TYPE_OBJECT },
    { MID_getPackageCodePath, "getPackageCodePath", METHOD_TYPE_OBJECT },
    { MID_getPackageResourcePath, "getPackageResourcePath", METHOD_TYPE_OBJECT },
    { MID_getApplicationContext, "getApplicationContext", METHOD_TYPE_OBJECT },
    { MID_getApplicationInfo, "getApplicationInfo", METHOD_TYPE_OBJECT },
    { MID_getAssets, "getAssets", METHOD_TYPE_OBJECT },
    { MID_getResources, "getResources", METHOD_TYPE_OBJECT },
    { MID_getPackageManager, "getPackageManager", METHOD_TYPE_OBJECT },
    { MID_getPackageInfo, "getPackageInfo", METHOD_TYPE_OBJECT },
    { MID_getContentResolver, "getContentResolver", METHOD_TYPE_OBJECT },
    { MID_getSystemService, "getSystemService", METHOD_TYPE_OBJECT },
    { MID_getWindowManager, "getWindowManager", METHOD_TYPE_OBJECT },
    { MID_getWindow, "getWindow", METHOD_TYPE_OBJECT },
    { MID_getDecorView, "getDecorView", METHOD_TYPE_OBJECT },
    { MID_getDefaultDisplay, "getDefaultDisplay", METHOD_TYPE_OBJECT },
    { MID_getDisplayMetrics, "getDisplayMetrics", METHOD_TYPE_OBJECT },
    { MID_getConfiguration, "getConfiguration", METHOD_TYPE_OBJECT },
    { MID_getFilesDir, "getFilesDir", METHOD_TYPE_OBJECT },
    { MID_getCacheDir, "getCacheDir", METHOD_TYPE_OBJECT },
    { MID_getExternalFilesDir, "getExternalFilesDir", METHOD_TYPE_OBJECT },
    { MID_getObbDir, "getObbDir", METHOD_TYPE_OBJECT },
    { MID_getObbDirs, "getObbDirs", METHOD_TYPE_OBJECT },
    { MID_getExternalStorageDirectory, "getExternalStorageDirectory", METHOD_TYPE_OBJECT },
    { MID_getExternalStorageState, "getExternalStorageState", METHOD_TYPE_OBJECT },
    { MID_getAbsolutePath, "getAbsolutePath", METHOD_TYPE_OBJECT },
    { MID_getPath, "getPath", METHOD_TYPE_OBJECT },
    { MID_getDefaultLocale, "getDefault", METHOD_TYPE_OBJECT },
    { MID_getLanguage, "getLanguage", METHOD_TYPE_OBJECT },
    { MID_getCountry, "getCountry", METHOD_TYPE_OBJECT },
    { MID_getProperty, "getProperty", METHOD_TYPE_OBJECT },
    { MID_getClassLoader, "getClassLoader", METHOD_TYPE_OBJECT },
    { MID_getName, "getName", METHOD_TYPE_OBJECT },
    { MID_getWidth, "getWidth", METHOD_TYPE_INT },
    { MID_getHeight, "getHeight", METHOD_TYPE_INT },
    { MID_getRotation, "getRotation", METHOD_TYPE_INT },
    { MID_getRefreshRate, "getRefreshRate", METHOD_TYPE_FLOAT },
    { MID_getDensity, "getDensity", METHOD_TYPE_FLOAT },
    { MID_getMetrics, "getMetrics", METHOD_TYPE_VOID },
    { MID_getRealMetrics, "getRealMetrics", METHOD_TYPE_VOID },
    { MID_getSize, "getSize", METHOD_TYPE_VOID },
    { MID_getRealSize, "getRealSize", METHOD_TYPE_VOID },
    { MID_getNetworkConnectivity, "getNetworkConnectivity", METHOD_TYPE_INT },
    { MID_getSplashMode, "getSplashMode", METHOD_TYPE_INT },
    { MID_executeGLThreadJobs, "executeGLThreadJobs", METHOD_TYPE_VOID },
    { MID_kill, "kill", METHOD_TYPE_VOID },
    { MID_pauseJava, "pauseJava", METHOD_TYPE_VOID },
    { MID_resumeJava, "resumeJava", METHOD_TYPE_VOID },
    { MID_disableLogger, "disableLogger", METHOD_TYPE_VOID },
    { MID_setCharacterLimit, "setCharacterLimit", METHOD_TYPE_VOID },
    { MID_showSoftInput, "showSoftInput", METHOD_TYPE_VOID },
    { MID_hideSoftInput, "hideSoftInput", METHOD_TYPE_VOID },
    { MID_reportSoftInputStr, "reportSoftInputStr", METHOD_TYPE_VOID },
    { MID_getObbPath, "getObbPath", METHOD_TYPE_OBJECT },
    { MID_list, "list", METHOD_TYPE_OBJECT },
    { MID_getInt, "getInt", METHOD_TYPE_INT },
    { MID_getBoolean, "getBoolean", METHOD_TYPE_BOOLEAN },
    { MID_getLong, "getLong", METHOD_TYPE_LONG },
    { MID_getString, "getString", METHOD_TYPE_OBJECT },
    { MID_nopVoid, "setClipboardText", METHOD_TYPE_VOID },
    { MID_getRotation, "getOrientation", METHOD_TYPE_INT },
    { MID_hasSystemFeature, "hasSystemFeature", METHOD_TYPE_BOOLEAN },
    { MID_retFalse, "isFinishing", METHOD_TYPE_BOOLEAN },
    { MID_sb_init, "java/lang/StringBuilder/<init>", METHOD_TYPE_OBJECT },
    { MID_sb_append_str, "append", METHOD_TYPE_OBJECT },
    { MID_sb_append_int, "append_int", METHOD_TYPE_OBJECT },
    { MID_toString, "toString", METHOD_TYPE_OBJECT },
    { MID_string_length, "length", METHOD_TYPE_INT },
    { MID_asset_open, "open", METHOD_TYPE_OBJECT },
    { MID_close, "close", METHOD_TYPE_VOID },
    { MID_retNullObj, "getExternalCacheDir", METHOD_TYPE_OBJECT },
    { MID_getIntent, "getIntent", METHOD_TYPE_OBJECT },
    { MID_getExtras, "getExtras", METHOD_TYPE_OBJECT },
    { MID_getSettingsXml, "getSettingsXml", METHOD_TYPE_OBJECT },
    { MID_showVideoPlayer, "showVideoPlayer", METHOD_TYPE_BOOLEAN },
    { MID_displayChanged, "displayChanged", METHOD_TYPE_BOOLEAN },
    { MID_initializeGoogleAr, "initializeGoogleAr", METHOD_TYPE_BOOLEAN },
    { MID_newInterfaceProxy, "newInterfaceProxy", METHOD_TYPE_OBJECT },
    { MID_obj_init, "java/lang/Object/<init>", METHOD_TYPE_OBJECT },
    { MID_exists, "exists", METHOD_TYPE_BOOLEAN },
    { MID_mkdirs, "mkdirs", METHOD_TYPE_BOOLEAN },
    { MID_isDirectory, "isDirectory", METHOD_TYPE_BOOLEAN },
    { MID_getClass, "getClass", METHOD_TYPE_OBJECT },
    { MID_findLibrary, "findLibrary", METHOD_TYPE_OBJECT },
    { MID_runOnUiThread, "runOnUiThread", METHOD_TYPE_VOID },
    { MID_getSharedPreferences, "getSharedPreferences", METHOD_TYPE_OBJECT },
    { MID_edit, "edit", METHOD_TYPE_OBJECT },
    { MID_getAll, "getAll", METHOD_TYPE_OBJECT },
    { MID_entrySet, "entrySet", METHOD_TYPE_OBJECT },
    { MID_iterator, "iterator", METHOD_TYPE_OBJECT },
    { MID_hasNext, "hasNext", METHOD_TYPE_BOOLEAN },
    { MID_putInt, "putInt", METHOD_TYPE_OBJECT },
    { MID_putString, "putString", METHOD_TYPE_OBJECT },
    { MID_putFloat, "putFloat", METHOD_TYPE_OBJECT },
    { MID_putBoolean, "putBoolean", METHOD_TYPE_OBJECT },
    { MID_apply, "apply", METHOD_TYPE_VOID },
    { MID_commit, "commit", METHOD_TYPE_BOOLEAN },
    { MID_getMainLooper, "getMainLooper", METHOD_TYPE_OBJECT },
    { MID_handler_init, "android/os/Handler/<init>", METHOD_TYPE_OBJECT },
    { MID_post, "post", METHOD_TYPE_BOOLEAN },
    { MID_postDelayed, "postDelayed", METHOD_TYPE_BOOLEAN },
    { MID_alert_init, "android/app/AlertDialog$Builder/<init>", METHOD_TYPE_OBJECT },
    { MID_alert_setTitle, "setTitle", METHOD_TYPE_OBJECT },
    { MID_alert_setMessage, "setMessage", METHOD_TYPE_OBJECT },
    { MID_alert_setButton, "setPositiveButton", METHOD_TYPE_OBJECT },
    { MID_alert_create, "create", METHOD_TYPE_OBJECT },
    { MID_alert_show_obj, "show_obj", METHOD_TYPE_OBJECT },
    { MID_alert_show_void, "show", METHOD_TYPE_VOID },
    { MID_equals, "equals", METHOD_TYPE_BOOLEAN },
    { MID_getParent, "getParent", METHOD_TYPE_OBJECT },
    { MID_setThreadPriority, "setThreadPriority", METHOD_TYPE_VOID },
    { MID_getDisplay, "getDisplay", METHOD_TYPE_OBJECT },
    { MID_getDisplayId, "getDisplayId", METHOD_TYPE_INT },
    { MID_metrics_init, "android/util/DisplayMetrics/<init>", METHOD_TYPE_OBJECT },
    { MID_getRootWindowInsets, "getRootWindowInsets", METHOD_TYPE_OBJECT },
    { MID_onApplyWindowInsets, "onApplyWindowInsets", METHOD_TYPE_OBJECT },
    { MID_setOnApplyWindowInsetsListener, "setOnApplyWindowInsetsListener", METHOD_TYPE_VOID },
    { MID_addOnLayoutChangeListener, "addOnLayoutChangeListener", METHOD_TYPE_VOID },
    { MID_getAttributes, "getAttributes", METHOD_TYPE_OBJECT },
    { MID_setRequestedOrientation, "setRequestedOrientation", METHOD_TYPE_VOID },
    { MID_uri_encode, "encode", METHOD_TYPE_OBJECT },
    { MID_uri_decode, "decode", METHOD_TYPE_OBJECT },
    { MID_contains, "contains", METHOD_TYPE_BOOLEAN },
    { MID_checkCallingOrSelfPermission, "checkCallingOrSelfPermission", METHOD_TYPE_INT },
    { MID_getInstallerPackageName, "getInstallerPackageName", METHOD_TYPE_OBJECT },
    { MID_hasVibrator, "hasVibrator", METHOD_TYPE_BOOLEAN },
    { MID_getSelectedRoute, "getSelectedRoute", METHOD_TYPE_OBJECT },
    { MID_getDeviceIds, "getDeviceIds", METHOD_TYPE_OBJECT },
    { MID_registerInputDeviceListener, "registerInputDeviceListener", METHOD_TYPE_VOID },
    { MID_addPhoneCallListener, "addPhoneCallListener", METHOD_TYPE_VOID },
    { MID_handleMessage, "handleMessage", METHOD_TYPE_BOOLEAN },
    { MID_doFrame, "doFrame", METHOD_TYPE_VOID },
    { MID_handler_thread_init, "android/os/HandlerThread/<init>", METHOD_TYPE_OBJECT },
    { MID_thread_start, "start", METHOD_TYPE_VOID },
    { MID_getLooper, "getLooper", METHOD_TYPE_OBJECT },
    { MID_obtainMessage, "obtainMessage", METHOD_TYPE_OBJECT },
    { MID_sendToTarget, "sendToTarget", METHOD_TYPE_VOID },
    { MID_boolean_init, "java/lang/Boolean/<init>", METHOD_TYPE_OBJECT },
    { MID_choreo_getInstance, "getInstance", METHOD_TYPE_OBJECT },
    { MID_postFrameCallback, "postFrameCallback", METHOD_TYPE_VOID },
    { MID_removeFrameCallback, "removeFrameCallback", METHOD_TYPE_VOID },
    { MID_refl_getConstructorID, "getConstructorID", METHOD_TYPE_OBJECT },
    { MID_refl_getMethodID, "getMethodID", METHOD_TYPE_OBJECT },
    { MID_refl_getFieldID, "getFieldID", METHOD_TYPE_OBJECT },
    { MID_refl_newProxyInstance, "newProxyInstance", METHOD_TYPE_OBJECT },
    { MID_parseInt, "parseInt", METHOD_TYPE_INT },
    { MID_isBluetoothA2dpOn, "isBluetoothA2dpOn", METHOD_TYPE_BOOLEAN },
    { MID_isSustainedPerformanceModeSupported, "isSustainedPerformanceModeSupported", METHOD_TYPE_BOOLEAN },
    { MID_system_load, "load", METHOD_TYPE_VOID },
    { MID_registerDisplayListener, "registerDisplayListener", METHOD_TYPE_VOID },
    { MID_class_forName, "forName", METHOD_TYPE_OBJECT },
    { MID_fmod_init, "org/fmod/FMODAudioDevice/<init>", METHOD_TYPE_OBJECT },
    { MID_fmod_start, "fmod_start", METHOD_TYPE_VOID },
    { MID_fmod_stop, "fmod_stop", METHOD_TYPE_VOID },
    { MID_fmod_close, "fmod_close", METHOD_TYPE_VOID },
    { MID_fmod_isRunning, "isRunning", METHOD_TYPE_BOOLEAN },
    { MID_fmod_startRecord, "startAudioRecord", METHOD_TYPE_INT },
    { MID_fmod_stopRecord, "stopAudioRecord", METHOD_TYPE_VOID },
    { MID_prefs_getFloat, "getFloat", METHOD_TYPE_FLOAT },
    { MID_prefs_remove, "remove", METHOD_TYPE_OBJECT },
    { MID_prefs_clear, "clear", METHOD_TYPE_OBJECT },
    { MID_getInputDeviceIds, "getInputDeviceIds", METHOD_TYPE_OBJECT },
    { MID_getDevice, "getDevice", METHOD_TYPE_OBJECT },
    { MID_ie_getDevice, "ie_getDevice", METHOD_TYPE_OBJECT },
    { MID_getInputDevice, "getInputDevice", METHOD_TYPE_OBJECT },
    { MID_getSources, "getSources", METHOD_TYPE_INT },
    { MID_getMotionRanges, "getMotionRanges", METHOD_TYPE_OBJECT },
    { MID_getMotionRange, "getMotionRange", METHOD_TYPE_OBJECT },
    { MID_list_size, "size", METHOD_TYPE_INT },
    { MID_list_get, "get", METHOD_TYPE_OBJECT },
    { MID_iter_next, "next", METHOD_TYPE_OBJECT },
    { MID_mr_getAxis, "getAxis", METHOD_TYPE_INT },
    { MID_mr_getMin, "getMin", METHOD_TYPE_FLOAT },
    { MID_mr_getMax, "getMax", METHOD_TYPE_FLOAT },
    { MID_mr_getFlat, "getFlat", METHOD_TYPE_FLOAT },
    { MID_mr_getFuzz, "getFuzz", METHOD_TYPE_FLOAT },
    { MID_mr_getRange, "getRange", METHOD_TYPE_FLOAT },
    { MID_ie_getAction, "getAction", METHOD_TYPE_INT },
    { MID_me_getActionMasked, "getActionMasked", METHOD_TYPE_INT },
    { MID_me_getActionIndex, "getActionIndex", METHOD_TYPE_INT },
    { MID_ie_getSource, "getSource", METHOD_TYPE_INT },
    { MID_ie_getDeviceId, "getDeviceId", METHOD_TYPE_INT },
    { MID_ie_getEventTime, "getEventTime", METHOD_TYPE_LONG },
    { MID_ie_getDownTime, "getDownTime", METHOD_TYPE_LONG },
    { MID_me_getPointerCount, "getPointerCount", METHOD_TYPE_INT },
    { MID_me_getPointerId, "getPointerId", METHOD_TYPE_INT },
    { MID_me_getX0, "getX", METHOD_TYPE_FLOAT },
    { MID_me_getX1, "getX_i", METHOD_TYPE_FLOAT },
    { MID_me_getY0, "getY", METHOD_TYPE_FLOAT },
    { MID_me_getY1, "getY_i", METHOD_TYPE_FLOAT },
    { MID_me_getPressure0, "getPressure", METHOD_TYPE_FLOAT },
    { MID_me_getPressure1, "getPressure_i", METHOD_TYPE_FLOAT },
    { MID_me_getToolType, "getToolType", METHOD_TYPE_INT },
    { MID_me_getAxisValue1, "getAxisValue", METHOD_TYPE_FLOAT },
    { MID_me_getAxisValue2, "getAxisValue_ii", METHOD_TYPE_FLOAT },
    { MID_me_getHistorySize, "getHistorySize", METHOD_TYPE_INT },
    { MID_me_getButtonState, "getButtonState", METHOD_TYPE_INT },
    { MID_ie_getMetaState, "getMetaState", METHOD_TYPE_INT },
    { MID_ie_getFlags, "getFlags", METHOD_TYPE_INT },
    { MID_ke_getKeyCode, "getKeyCode", METHOD_TYPE_INT },
    { MID_ke_getScanCode, "getScanCode", METHOD_TYPE_INT },
    { MID_ke_getRepeatCount, "getRepeatCount", METHOD_TYPE_INT },
    { MID_ke_getUnicodeChar, "getUnicodeChar", METHOD_TYPE_INT },
    { MID_ke_getCharacters, "getCharacters", METHOD_TYPE_OBJECT },
    { MID_me_getSize, "getSize_f", METHOD_TYPE_FLOAT },
    { MID_me_getTouchMajor, "getTouchMajor", METHOD_TYPE_FLOAT },
    { MID_me_getTouchMinor, "getTouchMinor", METHOD_TYPE_FLOAT },
    { MID_me_getOrientation, "getOrientation_f", METHOD_TYPE_FLOAT },
    { MID_system_identityHashCode, "identityHashCode", METHOD_TYPE_INT },
    { MID_me_obtain, "obtain", METHOD_TYPE_OBJECT },
    { MID_getDescriptor, "getDescriptor", METHOD_TYPE_OBJECT },
    { MID_str_init, "java/lang/String/<init>", METHOD_TYPE_OBJECT },
    { MID_gpg_fetchToken, "fetchToken", METHOD_TYPE_OBJECT },
    { MID_gpg_setResultCallback, "setResultCallback", METHOD_TYPE_VOID },
    { MID_gpg_getStatus, "getStatus", METHOD_TYPE_OBJECT },
    { MID_gpg_getStatusCode, "getStatusCode", METHOD_TYPE_INT },
    { MID_gpg_getAuthCode, "getAuthCode", METHOD_TYPE_OBJECT },
    { MID_gpg_getEmail, "getEmail", METHOD_TYPE_OBJECT },
    { MID_gpg_getIdToken, "getIdToken", METHOD_TYPE_OBJECT },
    { MID_retEmptyStr, "_retEmptyStr", METHOD_TYPE_OBJECT },
    { MID_retFalse, "isArray", METHOD_TYPE_BOOLEAN },
    { MID_vid_init, "com/EasyMovieTexture/EasyMovieTexture/<init>", METHOD_TYPE_OBJECT },
    { MID_vid_initNative, "InitNative", METHOD_TYPE_INT },
    { MID_vid_setSplitOBB, "SetSplitOBB", METHOD_TYPE_VOID },
    { MID_vid_setFileName, "NDK_SetFileName", METHOD_TYPE_VOID },
    { MID_vid_load, "vid_Load", METHOD_TYPE_BOOLEAN },
    { MID_vid_setLooping, "SetLooping", METHOD_TYPE_VOID },
    { MID_vid_getWidth, "GetVideoWidth", METHOD_TYPE_INT },
    { MID_vid_getHeight, "GetVideoHeight", METHOD_TYPE_INT },
    { MID_vid_setUnityTex, "SetUnityTexture", METHOD_TYPE_VOID },
    { MID_vid_setWinSize, "SetWindowSize", METHOD_TYPE_VOID },
    { MID_vid_isUpdateFrame, "IsUpdateFrame", METHOD_TYPE_BOOLEAN },
    { MID_vid_updateTex, "UpdateVideoTexture", METHOD_TYPE_VOID },
    { MID_vid_getStatus, "GetStatus", METHOD_TYPE_INT },
    { MID_vid_getSeekPos, "GetSeekPosition", METHOD_TYPE_INT },
    { MID_vid_setSeekPos, "SetSeekPosition", METHOD_TYPE_VOID },
    { MID_vid_play, "Play", METHOD_TYPE_VOID },
    { MID_vid_pause, "Pause", METHOD_TYPE_VOID },
    { MID_vid_replay, "RePlay", METHOD_TYPE_VOID },
    { MID_vid_stop, "Stop", METHOD_TYPE_VOID },
    { MID_vid_reset, "Reset", METHOD_TYPE_VOID },
    { MID_vid_unload, "UnLoad", METHOD_TYPE_VOID },
    { MID_vid_destroy, "Destroy", METHOD_TYPE_VOID },
    { MID_vid_setNotReady, "SetNotReady", METHOD_TYPE_VOID },
    { MID_vid_setVolume, "SetVolume", METHOD_TYPE_VOID },
    { MID_vid_getDuration, "GetDuration", METHOD_TYPE_INT },
    { MID_vid_getSeekPercent, "GetCurrentSeekPercent", METHOD_TYPE_INT },
};

MethodsBoolean methodsBoolean[] = {
    { MID_getBoolean, m_prefs_getBool },
    { MID_retTrue, m_retTrue },
    { MID_retFalse, m_retFalse },
    { MID_showVideoPlayer, m_retFalse },
    { MID_displayChanged, m_retTrue },
    { MID_initializeGoogleAr, m_retFalse },
    { MID_exists, m_retTrue },
    { MID_mkdirs, m_retTrue },
    { MID_isDirectory, m_retTrue },
    { MID_hasNext, m_iter_hasNext },
    { MID_commit, m_prefs_commit },
    { MID_post, m_retTrue },
    { MID_postDelayed, m_retTrue },
    { MID_equals, m_str_equals },
    { MID_contains, m_prefs_contains },
    { MID_hasVibrator, m_retFalse },
    { MID_handleMessage, m_retTrue },
    { MID_isBluetoothA2dpOn, m_retFalse },
    { MID_isSustainedPerformanceModeSupported, m_retFalse },
    { MID_fmod_isRunning, m_fmod_isRunning },
    { MID_hasSystemFeature, m_hasSystemFeature },
    { MID_vid_load, m_vid_load },
    { MID_vid_isUpdateFrame, m_vid_isUpdateFrame },
};
MethodsByte methodsByte[] = { { 0, NULL } };
MethodsChar methodsChar[] = { { 0, NULL } };
MethodsDouble methodsDouble[] = { { 0, NULL } };
MethodsFloat methodsFloat[] = {
    { MID_getRefreshRate, m_getRefreshRate },
    { MID_getDensity, m_getDensity },
    { MID_prefs_getFloat, m_prefs_getFloat },
    { MID_mr_getMin, m_mr_getMin },
    { MID_mr_getMax, m_mr_getMax },
    { MID_mr_getFlat, m_mr_getFlat },
    { MID_mr_getFuzz, m_mr_getFuzz },
    { MID_mr_getRange, m_mr_getRange },
    { MID_me_getX0, m_me_getX0 },
    { MID_me_getX1, m_me_getX1 },
    { MID_me_getY0, m_me_getY0 },
    { MID_me_getY1, m_me_getY1 },
    { MID_me_getPressure0, m_me_getPressure0 },
    { MID_me_getPressure1, m_me_getPressure1 },
    { MID_me_getAxisValue1, m_me_getAxisValue1 },
    { MID_me_getAxisValue2, m_me_getAxisValue2 },
    { MID_me_getSize, m_ret0_float },
    { MID_me_getTouchMajor, m_ret0_float },
    { MID_me_getTouchMinor, m_ret0_float },
    { MID_me_getOrientation, m_ret0_float },
};
MethodsInt methodsInt[] = {
    { MID_getWidth, m_getWidth },
    { MID_getHeight, m_getHeight },
    { MID_getRotation, m_getRotation },
    { MID_getNetworkConnectivity, m_ret0_int },
    { MID_getSplashMode, m_ret0_int },
    { MID_getInt, m_prefs_getInt },
    { MID_retZeroInt, m_ret0_int },
    { MID_string_length, m_string_length },
    { MID_getDisplayId, m_ret0_int },
    { MID_checkCallingOrSelfPermission, m_ret0_int },
    { MID_parseInt, m_parseInt },
    { MID_fmod_startRecord, m_ret0_int },
    { MID_getSources, m_getSources },
    { MID_list_size, m_list_size },
    { MID_mr_getAxis, m_mr_getAxis },
    { MID_ie_getAction, m_ie_getAction },
    { MID_me_getActionMasked, m_me_getActionMasked },
    { MID_me_getActionIndex, m_me_getActionIndex },
    { MID_ie_getSource, m_ie_getSource },
    { MID_ie_getDeviceId, m_ie_getDeviceId },
    { MID_me_getPointerCount, m_me_getPointerCount },
    { MID_me_getPointerId, m_me_getPointerId },
    { MID_me_getToolType, m_me_getToolType },
    { MID_me_getHistorySize, m_ret0_int },
    { MID_me_getButtonState, m_ret0_int },
    { MID_ie_getMetaState, m_ret0_int },
    { MID_ie_getFlags, m_ret0_int },
    { MID_ke_getKeyCode, m_ke_getKeyCode },
    { MID_ke_getScanCode, m_ke_getScanCode },
    { MID_ke_getRepeatCount, m_ret0_int },
    { MID_ke_getUnicodeChar, m_ret0_int },
    { MID_system_identityHashCode, m_ret1_int },
    { MID_gpg_getStatusCode, m_gpg_getStatusCode },
    { MID_vid_initNative, m_vid_initNative },
    { MID_vid_getWidth, m_vid_getWidth },
    { MID_vid_getHeight, m_vid_getHeight },
    { MID_vid_getStatus, m_vid_getStatus },
    { MID_vid_getSeekPos, m_vid_getSeekPos },
    { MID_vid_getDuration, m_vid_getDuration },
    { MID_vid_getSeekPercent, m_vid_getSeekPercent },
};
MethodsLong methodsLong[] = {
    { MID_getLong, m_ret0_long },
    { MID_ie_getEventTime, m_ie_getEventTime },
    { MID_ie_getDownTime, m_ie_getEventTime },
};
MethodsObject methodsObject[] = {
    { MID_getPackageName, m_getPackageName },
    { MID_getPackageCodePath, m_getPackageCodePath },
    { MID_getPackageResourcePath, m_getPackageResourcePath },
    { MID_getApplicationContext, m_getApplicationContext },
    { MID_getApplicationInfo, m_getApplicationInfo },
    { MID_getAssets, m_getAssets },
    { MID_getResources, m_getResources },
    { MID_getPackageManager, m_getPackageManager },
    { MID_getPackageInfo, m_getPackageInfo },
    { MID_getContentResolver, m_getContentResolver },
    { MID_getSystemService, m_getSystemService },
    { MID_getWindowManager, m_getWindowManager },
    { MID_getWindow, m_getWindow },
    { MID_getDecorView, m_getDecorView },
    { MID_getDefaultDisplay, m_getDefaultDisplay },
    { MID_getDisplay, m_getDefaultDisplay },
    { MID_getDisplayMetrics, m_getDisplayMetrics },
    { MID_metrics_init, m_getDisplayMetrics },
    { MID_getConfiguration, m_getConfiguration },
    { MID_getFilesDir, m_getFilesDir },
    { MID_getCacheDir, m_getCacheDir },
    { MID_getExternalFilesDir, m_getExternalFilesDir },
    { MID_getObbDir, m_getObbDir },
    { MID_getObbDirs, m_getObbDirs },
    { MID_getExternalStorageDirectory, m_getExternalStorageDirectory },
    { MID_getExternalStorageState, m_getExternalStorageState },
    { MID_getAbsolutePath, m_getFilePath },
    { MID_getPath, m_getFilePath },
    { MID_getParent, m_getParent },
    { MID_getDefaultLocale, m_getDefaultLocale },
    { MID_getLanguage, m_getLanguage },
    { MID_getCountry, m_getCountry },
    { MID_getProperty, m_getProperty },
    { MID_getClassLoader, m_getClassLoader },
    { MID_getName, m_getName },
    { MID_getObbPath, m_getObbFilePath },
    { MID_list, m_retEmptyArray },
    { MID_getString, m_getString },
    { MID_sb_init, m_sb_init },
    { MID_sb_append_str, m_sb_append_str },
    { MID_sb_append_int, m_sb_append_int },
    { MID_toString, m_toString },
    { MID_asset_open, m_asset_open },
    { MID_retNullObj, m_retNullObj },
    { MID_getIntent, m_retNullObj },
    { MID_getExtras, m_retNullObj },
    { MID_getSettingsXml, m_retNullObj },
    { MID_newInterfaceProxy, m_newInterfaceProxy },
    { MID_obj_init, m_retGenericObj },
    { MID_getClass, m_getClass },
    { MID_findLibrary, m_findLibrary },
    { MID_getSharedPreferences, m_retPrefs },
    { MID_edit, m_retPrefsEditor },
    { MID_getAll, m_retMap },
    { MID_entrySet, m_retSet },
    { MID_iterator, m_retIterator },
    { MID_putInt, m_prefs_putInt },
    { MID_putString, m_prefs_putString },
    { MID_putFloat, m_prefs_putFloat },
    { MID_putBoolean, m_prefs_putBool },
    { MID_prefs_remove, m_prefs_remove },
    { MID_prefs_clear, m_prefs_clear },
    { MID_getMainLooper, m_retGenericObj },
    { MID_handler_init, m_retGenericObj },
    { MID_alert_init, m_retAlertBuilder },
    { MID_alert_setTitle, m_alert_setText },
    { MID_alert_setMessage, m_alert_setText },
    { MID_alert_setButton, m_retAlertBuilder },
    { MID_alert_create, m_retAlertDialog },
    { MID_alert_show_obj, m_retAlertDialog },
    { MID_getRootWindowInsets, m_retNullObj },
    { MID_onApplyWindowInsets, m_retNullObj },
    { MID_getAttributes, m_retGenericObj },
    { MID_uri_encode, m_uri_encode },
    { MID_uri_decode, m_uri_encode },
    { MID_getInstallerPackageName, m_getInstallerPkg },
    { MID_getSelectedRoute, m_retNullObj },
    { MID_getDeviceIds, m_getDeviceIds },
    { MID_getInputDeviceIds, m_getDeviceIds },
    { MID_getDevice, m_getInputDevice },
    { MID_ie_getDevice, m_ie_getDevice },
    { MID_getInputDevice, m_getInputDevice },
    { MID_getMotionRanges, m_getMotionRanges },
    { MID_getMotionRange, m_getMotionRange },
    { MID_list_get, m_list_get },
    { MID_iter_next, m_iter_next },
    { MID_ke_getCharacters, m_retNullObj },
    { MID_handler_thread_init, m_retGenericObj },
    { MID_getLooper, m_retGenericObj },
    { MID_obtainMessage, m_obtainMessage },
    { MID_boolean_init, m_retGenericObj },
    { MID_choreo_getInstance, m_retGenericObj },
    { MID_refl_getConstructorID, m_refl_getConstructorID },
    { MID_refl_getMethodID, m_refl_getMethodID },
    { MID_refl_getFieldID, m_refl_getFieldID },
    { MID_refl_newProxyInstance, m_refl_newProxyInstance },
    { MID_class_forName, m_class_forName },
    { MID_fmod_init, m_fmod_init },
    { MID_me_obtain, m_me_obtain },
    { MID_getDescriptor, m_getDescriptor },
    { MID_str_init, m_str_init },
    { MID_gpg_fetchToken, m_gpg_fetchToken },
    { MID_gpg_getStatus, m_gpg_getStatus },
    { MID_gpg_getAuthCode, m_retEmptyStr },
    { MID_gpg_getEmail, m_retEmptyStr },
    { MID_gpg_getIdToken, m_retEmptyStr },
    { MID_retEmptyStr, m_retEmptyStr },
    { MID_vid_init, m_vid_init },
};
MethodsShort methodsShort[] = { { 0, NULL } };
MethodsVoid methodsVoid[] = {
    { MID_getMetrics, m_nop_void },
    { MID_getRealMetrics, m_nop_void },
    { MID_getSize, m_nop_void },
    { MID_getRealSize, m_nop_void },
    { MID_executeGLThreadJobs, m_nop_void },
    { MID_kill, m_nop_void },
    { MID_pauseJava, m_nop_void },
    { MID_resumeJava, m_nop_void },
    { MID_disableLogger, m_nop_void },
    { MID_setCharacterLimit, m_nop_void },
    { MID_showSoftInput, m_nop_void },
    { MID_hideSoftInput, m_nop_void },
    { MID_reportSoftInputStr, m_nop_void },
    { MID_nopVoid, m_nop_void },
    { MID_close, m_nop_void },
    { MID_runOnUiThread, m_nop_void },
    { MID_apply, m_prefs_apply },
    { MID_alert_show_void, m_nop_void },
    { MID_setThreadPriority, m_nop_void },
    { MID_setOnApplyWindowInsetsListener, m_nop_void },
    { MID_addOnLayoutChangeListener, m_nop_void },
    { MID_setRequestedOrientation, m_nop_void },
    { MID_registerInputDeviceListener, m_nop_void },
    { MID_addPhoneCallListener, m_nop_void },
    { MID_doFrame, m_nop_void },
    { MID_thread_start, m_nop_void },
    { MID_sendToTarget, m_sendToTarget },
    { MID_postFrameCallback, m_nop_void },
    { MID_removeFrameCallback, m_nop_void },
    { MID_system_load, m_nop_void },
    { MID_registerDisplayListener, m_nop_void },
    { MID_fmod_start, m_fmod_start },
    { MID_fmod_stop, m_fmod_stop },
    { MID_fmod_close, m_fmod_close },
    { MID_fmod_stopRecord, m_nop_void },
    { MID_gpg_setResultCallback, m_gpg_setResultCallback },
    { MID_vid_setSplitOBB, m_vid_setSplitOBB },
    { MID_vid_setFileName, m_vid_setFileName },
    { MID_vid_setLooping, m_vid_setLooping },
    { MID_vid_setUnityTex, m_vid_setUnityTex },
    { MID_vid_setWinSize, m_vid_setWinSize },
    { MID_vid_updateTex, m_vid_updateTex },
    { MID_vid_setSeekPos, m_vid_setSeekPos },
    { MID_vid_play, m_vid_play },
    { MID_vid_pause, m_vid_pause },
    { MID_vid_replay, m_vid_replay },
    { MID_vid_stop, m_vid_stop },
    { MID_vid_reset, m_vid_reset },
    { MID_vid_unload, m_vid_unload },
    { MID_vid_destroy, m_vid_destroy },
    { MID_vid_setNotReady, m_vid_setNotReady },
    { MID_vid_setVolume, m_vid_setVolume },
};

NameToFieldID nameToFieldId[] = {
    { FID_SDK_INT, "SDK_INT", FIELD_TYPE_INT },
    { FID_MODEL, "MODEL", FIELD_TYPE_OBJECT },
    { FID_BRAND, "BRAND", FIELD_TYPE_OBJECT },
    { FID_MANUFACTURER, "MANUFACTURER", FIELD_TYPE_OBJECT },
    { FID_DEVICE, "DEVICE", FIELD_TYPE_OBJECT },
    { FID_HARDWARE, "HARDWARE", FIELD_TYPE_OBJECT },
    { FID_PRODUCT, "PRODUCT", FIELD_TYPE_OBJECT },
    { FID_CPU_ABI, "CPU_ABI", FIELD_TYPE_OBJECT },
    { FID_RELEASE, "RELEASE", FIELD_TYPE_OBJECT },
    { FID_ID, "ID", FIELD_TYPE_OBJECT },
    { FID_INCREMENTAL, "INCREMENTAL", FIELD_TYPE_OBJECT },
    { FID_TAGS, "TAGS", FIELD_TYPE_OBJECT },
    { FID_sourceDir, "sourceDir", FIELD_TYPE_OBJECT },
    { FID_publicSourceDir, "publicSourceDir", FIELD_TYPE_OBJECT },
    { FID_splitPublicSourceDirs, "splitPublicSourceDirs", FIELD_TYPE_OBJECT },
    { FID_nativeLibraryDir, "nativeLibraryDir", FIELD_TYPE_OBJECT },
    { FID_dataDir, "dataDir", FIELD_TYPE_OBJECT },
    { FID_widthPixels, "widthPixels", FIELD_TYPE_INT },
    { FID_heightPixels, "heightPixels", FIELD_TYPE_INT },
    { FID_density, "density", FIELD_TYPE_FLOAT },
    { FID_densityDpi, "densityDpi", FIELD_TYPE_INT },
    { FID_xdpi, "xdpi", FIELD_TYPE_FLOAT },
    { FID_ydpi, "ydpi", FIELD_TYPE_FLOAT },
    { FID_currentActivity, "currentActivity", FIELD_TYPE_OBJECT },
    { FID_versionCode, "versionCode", FIELD_TYPE_INT },
    { FID_versionName, "versionName", FIELD_TYPE_OBJECT },
    { FID_orientation, "orientation", FIELD_TYPE_INT },
    { FID_GET_META_DATA, "GET_META_DATA", FIELD_TYPE_INT },
    { FID_metaData, "metaData", FIELD_TYPE_OBJECT },
    { FID_ANDROID_ID, "ANDROID_ID", FIELD_TYPE_OBJECT },
    { FID_LOCATION_SERVICE, "LOCATION_SERVICE", FIELD_TYPE_OBJECT },
    { FID_MODE_PRIVATE, "MODE_PRIVATE", FIELD_TYPE_INT },
    { FID_MEDIA_MOUNTED, "MEDIA_MOUNTED", FIELD_TYPE_OBJECT },
    { FID_DISPLAY_SERVICE, "DISPLAY_SERVICE", FIELD_TYPE_OBJECT },
    { FID_VIBRATOR_SERVICE, "VIBRATOR_SERVICE", FIELD_TYPE_OBJECT },
    { FID_MEDIA_ROUTER_SERVICE, "MEDIA_ROUTER_SERVICE", FIELD_TYPE_OBJECT },
    { FID_PERMISSION_GRANTED, "PERMISSION_GRANTED", FIELD_TYPE_INT },
    { FID_ROUTE_TYPE_LIVE_VIDEO, "ROUTE_TYPE_LIVE_VIDEO", FIELD_TYPE_INT },
    { FID_LAYOUT_IN_DISPLAY_CUTOUT_MODE_NEVER, "LAYOUT_IN_DISPLAY_CUTOUT_MODE_NEVER", FIELD_TYPE_INT },
    { FID_layoutInDisplayCutoutMode, "layoutInDisplayCutoutMode", FIELD_TYPE_INT },
    { FID_SCREEN_ORIENTATION_UNSPECIFIED, "SCREEN_ORIENTATION_UNSPECIFIED", FIELD_TYPE_INT },
    { FID_SCREEN_ORIENTATION_PORTRAIT, "SCREEN_ORIENTATION_PORTRAIT", FIELD_TYPE_INT },
    { FID_SCREEN_ORIENTATION_REVERSE_PORTRAIT, "SCREEN_ORIENTATION_REVERSE_PORTRAIT", FIELD_TYPE_INT },
    { FID_SCREEN_ORIENTATION_LANDSCAPE, "SCREEN_ORIENTATION_LANDSCAPE", FIELD_TYPE_INT },
    { FID_SCREEN_ORIENTATION_REVERSE_LANDSCAPE, "SCREEN_ORIENTATION_REVERSE_LANDSCAPE", FIELD_TYPE_INT },
    { FID_SCREEN_ORIENTATION_FULL_SENSOR, "SCREEN_ORIENTATION_FULL_SENSOR", FIELD_TYPE_INT },
    { FID_what, "what", FIELD_TYPE_INT },
    { FID_POWER_SERVICE, "POWER_SERVICE", FIELD_TYPE_OBJECT },
    { FID_AUDIO_SERVICE, "AUDIO_SERVICE", FIELD_TYPE_OBJECT },
    { FID_FEATURE_AUDIO_LOW_LATENCY, "FEATURE_AUDIO_LOW_LATENCY", FIELD_TYPE_OBJECT },
    { FID_PROPERTY_OUTPUT_FRAMES_PER_BUFFER, "PROPERTY_OUTPUT_FRAMES_PER_BUFFER", FIELD_TYPE_OBJECT },
    { FID_PROPERTY_OUTPUT_SAMPLE_RATE, "PROPERTY_OUTPUT_SAMPLE_RATE", FIELD_TYPE_OBJECT },
    { FID_KEYCODE_VOLUME_DOWN, "KEYCODE_VOLUME_DOWN", FIELD_TYPE_INT },
    { FID_KEYCODE_VOLUME_UP, "KEYCODE_VOLUME_UP", FIELD_TYPE_INT },
    { FID_KEYCODE_ZOOM_OUT, "KEYCODE_ZOOM_OUT", FIELD_TYPE_INT },
    { FID_KEYCODE_ZOOM_IN, "KEYCODE_ZOOM_IN", FIELD_TYPE_INT },
    { FID_KEYCODE_CAMERA, "KEYCODE_CAMERA", FIELD_TYPE_INT },
    { FID_KEYCODE_BACK, "KEYCODE_BACK", FIELD_TYPE_INT },
    { FID_KEYCODE_MENU, "KEYCODE_MENU", FIELD_TYPE_INT },
    { FID_KEYCODE_HOME, "KEYCODE_HOME", FIELD_TYPE_INT },
    { FID_KEYCODE_DPAD_CENTER, "KEYCODE_DPAD_CENTER", FIELD_TYPE_INT },
};

FieldsBoolean fieldsBoolean[] = { { 0, JNI_FALSE } };
FieldsByte fieldsByte[]       = { { 0, 0 } };
FieldsChar fieldsChar[]       = { { 0, 0 } };
FieldsDouble fieldsDouble[]   = { { 0, 0.0 } };
FieldsFloat fieldsFloat[]     = {
    { FID_density, 1.0f },
    // Report 285 DPI so Implosion's built-in QualityManager works as designed on Vita (P5/P6):
    // - Low (0, Vita default on fresh install via prefs_store_load): ApplyLowResolutionSetting
    //   calls Resolution::MatchDpi(target=250.0) -> scales down ~24% (720x408 -> 628x356,
    //   960x544 -> 840x476, 640x368 -> 556x320) instead of reverse-upscaling to 811x460 at 220 DPI.
    // - Medium (1, user-selectable in OPTIONS): ApplyDefaultResolutionSetting -> FindGood keeps
    //   1:1 native display (720x408 at render_scale=75, zero software blit).
    { FID_xdpi, 285.0f },
    { FID_ydpi, 285.0f },
};
FieldsInt fieldsInt[] = {
    { FID_SDK_INT, 28 },
    { FID_widthPixels, 960 },
    { FID_heightPixels, 544 },
    { FID_densityDpi, 285 },
    { FID_versionCode, 200463000 },
    { FID_orientation, 2 }, // ORIENTATION_LANDSCAPE
    { FID_GET_META_DATA, 128 },
    { FID_MODE_PRIVATE, 0 },
    { FID_PERMISSION_GRANTED, 0 },
    { FID_ROUTE_TYPE_LIVE_VIDEO, 2 },
    { FID_LAYOUT_IN_DISPLAY_CUTOUT_MODE_NEVER, 2 },
    { FID_layoutInDisplayCutoutMode, 2 },
    { FID_SCREEN_ORIENTATION_UNSPECIFIED, -1 },
    { FID_SCREEN_ORIENTATION_PORTRAIT, 1 },
    { FID_SCREEN_ORIENTATION_REVERSE_PORTRAIT, 9 },
    { FID_SCREEN_ORIENTATION_LANDSCAPE, 0 },
    { FID_SCREEN_ORIENTATION_REVERSE_LANDSCAPE, 8 },
    { FID_SCREEN_ORIENTATION_FULL_SENSOR, 10 },
    { FID_what, 0 },
    { FID_KEYCODE_VOLUME_DOWN, 25 },
    { FID_KEYCODE_VOLUME_UP, 24 },
    { FID_KEYCODE_ZOOM_OUT, 169 },
    { FID_KEYCODE_ZOOM_IN, 168 },
    { FID_KEYCODE_CAMERA, 27 },
    { FID_KEYCODE_BACK, 4 },
    { FID_KEYCODE_MENU, 82 },
    { FID_KEYCODE_HOME, 3 },
    { FID_KEYCODE_DPAD_CENTER, 23 },
};
FieldsLong fieldsLong[]   = { { 0, 0 } };
FieldsShort fieldsShort[] = { { 0, 0 } };
FieldsObject fieldsObject[] = {
    { FID_MODEL, NULL },
    { FID_BRAND, NULL },
    { FID_MANUFACTURER, NULL },
    { FID_DEVICE, NULL },
    { FID_HARDWARE, NULL },
    { FID_PRODUCT, NULL },
    { FID_CPU_ABI, NULL },
    { FID_RELEASE, NULL },
    { FID_ID, NULL },
    { FID_INCREMENTAL, NULL },
    { FID_TAGS, NULL },
    { FID_sourceDir, NULL },
    { FID_publicSourceDir, NULL },
    { FID_splitPublicSourceDirs, NULL },
    { FID_nativeLibraryDir, NULL },
    { FID_dataDir, NULL },
    { FID_currentActivity, NULL },
    { FID_versionName, NULL },
    { FID_metaData, NULL },
    { FID_ANDROID_ID, NULL },
    { FID_LOCATION_SERVICE, NULL },
    { FID_MEDIA_MOUNTED, NULL },
    { FID_DISPLAY_SERVICE, NULL },
    { FID_VIBRATOR_SERVICE, NULL },
    { FID_MEDIA_ROUTER_SERVICE, NULL },
    { FID_POWER_SERVICE, NULL },
    { FID_AUDIO_SERVICE, NULL },
    { FID_FEATURE_AUDIO_LOW_LATENCY, NULL },
    { FID_PROPERTY_OUTPUT_FRAMES_PER_BUFFER, NULL },
    { FID_PROPERTY_OUTPUT_SAMPLE_RATE, NULL },
};

__FALSOJNI_IMPL_CONTAINER_SIZES

static jint my_RegisterNatives(JNIEnv *env, jclass clazz, const JNINativeMethod *methods, jint nMethods) {
    (void)env; (void)clazz;
    LOGI("[JNI] RegisterNatives(clazz=%p, count=%d)", clazz, (int)nMethods);
    for (jint i = 0; i < nMethods; i++) {
        LOGI("  native[%d]: %s %s -> %p", (int)i,
             methods[i].name ? methods[i].name : "?",
             methods[i].signature ? methods[i].signature : "?",
             methods[i].fnPtr);
        if (g_num_natives < MAX_NATIVE_METHODS && methods[i].name) {
            snprintf(g_natives[g_num_natives].name, sizeof(g_natives[0].name), "%s", methods[i].name);
            snprintf(g_natives[g_num_natives].sig, sizeof(g_natives[0].sig), "%s",
                     methods[i].signature ? methods[i].signature : "");
            g_natives[g_num_natives].fnPtr = methods[i].fnPtr;
            g_num_natives++;
        }
    }
    return JNI_OK;
}

static jmethodID (*orig_GetMethodID)(JNIEnv *, jclass, const char *, const char *) = NULL;
static jmethodID (*orig_GetStaticMethodID)(JNIEnv *, jclass, const char *, const char *) = NULL;
static jfieldID (*orig_GetFieldID)(JNIEnv *, jclass, const char *, const char *) = NULL;
static jfieldID (*orig_GetStaticFieldID)(JNIEnv *, jclass, const char *, const char *) = NULL;
static jobject (*orig_CallStaticObjectMethodA)(JNIEnv *, jclass, jmethodID, const jvalue *) = NULL;
static jobject (*orig_CallObjectMethodA)(JNIEnv *, jobject, jmethodID, const jvalue *) = NULL;
static jint (*orig_CallIntMethodA)(JNIEnv *, jobject, jmethodID, const jvalue *) = NULL;
static jfloat (__attribute__((pcs("aapcs"))) *orig_CallFloatMethodA)(JNIEnv *, jobject, jmethodID, const jvalue *) = NULL;
static jboolean (*orig_CallBooleanMethodA)(JNIEnv *, jobject, jmethodID, const jvalue *) = NULL;
static void (*orig_CallVoidMethodA)(JNIEnv *, jobject, jmethodID, const jvalue *) = NULL;
static jint (*orig_GetIntField)(JNIEnv *, jobject, jfieldID) = NULL;

static jmethodID my_FromReflectedMethod(JNIEnv *env, jobject method) {
    (void)env;
    return (jmethodID)method;
}

static jfieldID my_FromReflectedField(JNIEnv *env, jobject field) {
    (void)env;
    return (jfieldID)field;
}

static jobject my_CallStaticObjectMethodA(JNIEnv *env, jclass clazz, jmethodID mid, const jvalue *args) {
    if ((intptr_t)mid == MID_newInterfaceProxy && args) {
        g_choreo_proxy_ptr = args[0].j;
        LOGI("[JNI] newInterfaceProxy[A](ptr=0x%llx)", (unsigned long long)g_choreo_proxy_ptr);
        return (jobject)&g_obj_generic;
    }
    if ((intptr_t)mid == MID_refl_getConstructorID && args) {
        return refl_get_ctor_impl((jclass)args[0].l, (jstring)args[1].l);
    }
    if ((intptr_t)mid == MID_refl_getMethodID && args) {
        return refl_get_method_impl((jclass)args[0].l, (jstring)args[1].l, (jstring)args[2].l, args[3].z);
    }
    if ((intptr_t)mid == MID_refl_getFieldID && args) {
        return refl_get_field_impl((jclass)args[0].l, (jstring)args[1].l, (jstring)args[2].l, args[3].z);
    }
    if ((intptr_t)mid == MID_refl_newProxyInstance && args) {
        return alloc_jni_proxy(args[0].i);
    }
    if ((intptr_t)mid == MID_gpg_fetchToken) {
        g_gpg_fetch_us = sceKernelGetProcessTimeWide();
        static int logged = 0;
        if (!logged++) {
            LOGI("[GPG] HelperFragment.fetchToken[A]() -> offline PendingResult (SIGN_IN_REQUIRED)");
        }
        return (jobject)&g_obj_gpg_pending;
    }
    if ((intptr_t)mid == MID_class_forName && args) {
        return class_for_name_impl((jstring)args[0].l);
    }
    if ((intptr_t)mid == MID_getDevice && args) {
        return (args[0].i == 1) ? input_vita_get_device_obj() : NULL;
    }
    if ((intptr_t)mid == MID_me_obtain && args) {
        return input_vita_me_obtain(args[0].l);
    }
    return orig_CallStaticObjectMethodA(env, clazz, mid, args);
}

static jobject my_CallObjectMethodA(JNIEnv *env, jobject obj, jmethodID mid, const jvalue *args) {
    if ((intptr_t)mid == MID_obtainMessage && args) {
        g_msg_what = args[0].i;
        return (jobject)&g_obj_message;
    }
    if ((intptr_t)mid == MID_getString && args) {
        return get_string_impl(obj, args[0].l, (obj == (jobject)&g_obj_prefs) ? args[1].l : NULL);
    }
    if ((intptr_t)mid == MID_getProperty && args) {
        return get_property_impl((jstring)args[0].l);
    }
    if ((intptr_t)mid == MID_getInputDevice && args) {
        return (args[0].i == 1) ? input_vita_get_device_obj() : NULL;
    }
    if ((intptr_t)mid == MID_getMotionRange && args) {
        for (int i = 0; i < input_vita_range_count(); i++) {
            jobject mr = input_vita_range_get(i);
            if (input_vita_range_get_axis(mr) == args[0].i) return mr;
        }
        return NULL;
    }
    if ((intptr_t)mid == MID_list_get && args) {
        return (obj == input_vita_get_motion_range_list_obj()) ? input_vita_range_get(args[0].i) : NULL;
    }
    if ((intptr_t)mid == MID_putInt && args) {
        jstring jk = (jstring)args[0].l;
        if (jk) { const char *k = jni->GetStringUTFChars(&jni, jk, NULL); if (k) { prefs_store_put_int(k, args[1].i); jni->ReleaseStringUTFChars(&jni, jk, (char *)k); } }
        return (jobject)&g_obj_prefs_editor;
    }
    if ((intptr_t)mid == MID_putFloat && args) {
        jstring jk = (jstring)args[0].l;
        if (jk) { const char *k = jni->GetStringUTFChars(&jni, jk, NULL); if (k) { prefs_store_put_float(k, args[1].f); jni->ReleaseStringUTFChars(&jni, jk, (char *)k); } }
        return (jobject)&g_obj_prefs_editor;
    }
    if ((intptr_t)mid == MID_putBoolean && args) {
        jstring jk = (jstring)args[0].l;
        if (jk) { const char *k = jni->GetStringUTFChars(&jni, jk, NULL); if (k) { prefs_store_put_bool(k, args[1].z != 0); jni->ReleaseStringUTFChars(&jni, jk, (char *)k); } }
        return (jobject)&g_obj_prefs_editor;
    }
    if ((intptr_t)mid == MID_putString && args) {
        jstring jk = (jstring)args[0].l, jv = (jstring)args[1].l;
        if (jk) {
            const char *k = jni->GetStringUTFChars(&jni, jk, NULL);
            const char *v = jv ? jni->GetStringUTFChars(&jni, jv, NULL) : "";
            if (k) { prefs_store_put_string(k, v ? v : ""); jni->ReleaseStringUTFChars(&jni, jk, (char *)k); }
            if (jv && v) jni->ReleaseStringUTFChars(&jni, jv, (char *)v);
        }
        return (jobject)&g_obj_prefs_editor;
    }
    if ((intptr_t)mid == MID_prefs_remove && args) {
        jstring jk = (jstring)args[0].l;
        if (jk) { const char *k = jni->GetStringUTFChars(&jni, jk, NULL); if (k) { prefs_store_remove(k); jni->ReleaseStringUTFChars(&jni, jk, (char *)k); } }
        return (jobject)&g_obj_prefs_editor;
    }
    return orig_CallObjectMethodA(env, obj, mid, args);
}

static jint my_CallIntMethodA(JNIEnv *env, jobject obj, jmethodID mid, const jvalue *args) {
    if ((intptr_t)mid == MID_vid_initNative) return video_vita_init_native(obj);
    if ((intptr_t)mid == MID_me_getPointerId && args) return input_vita_me_get_pointer_id(obj, args[0].i);
    if ((intptr_t)mid == MID_me_getToolType && args) return input_vita_me_get_tool_type(obj, args[0].i);
    if ((intptr_t)mid == MID_getInt && args && obj == (jobject)&g_obj_prefs) {
        jstring jk = (jstring)args[0].l;
        jint defv = args[1].i;
        if (!jk) return defv;
        const char *k = jni->GetStringUTFChars(&jni, jk, NULL);
        jint r = k ? prefs_store_get_int(k, defv) : defv;
        if (k) jni->ReleaseStringUTFChars(&jni, jk, (char *)k);
        return r;
    }
    return orig_CallIntMethodA(env, obj, mid, args);
}

static __attribute__((pcs("aapcs"))) jfloat my_CallFloatMethodA(JNIEnv *env, jobject obj, jmethodID mid, const jvalue *args) {
    if ((intptr_t)mid == MID_me_getX1 && args) return input_vita_me_get_x(obj, args[0].i);
    if ((intptr_t)mid == MID_me_getY1 && args) return input_vita_me_get_y(obj, args[0].i);
    if ((intptr_t)mid == MID_me_getPressure1 && args) return input_vita_me_get_pressure(obj, args[0].i);
    if ((intptr_t)mid == MID_me_getAxisValue1 && args) return input_vita_me_get_axis_value(obj, args[0].i, 0);
    if ((intptr_t)mid == MID_me_getAxisValue2 && args) return input_vita_me_get_axis_value(obj, args[0].i, args[1].i);
    if ((intptr_t)mid == MID_prefs_getFloat && args && obj == (jobject)&g_obj_prefs) {
        jstring jk = (jstring)args[0].l;
        jfloat defv = args[1].f;
        if (!jk) return defv;
        const char *k = jni->GetStringUTFChars(&jni, jk, NULL);
        jfloat r = k ? prefs_store_get_float(k, defv) : defv;
        if (k) jni->ReleaseStringUTFChars(&jni, jk, (char *)k);
        return r;
    }
    return orig_CallFloatMethodA(env, obj, mid, args);
}

static jboolean my_CallBooleanMethodA(JNIEnv *env, jobject obj, jmethodID mid, const jvalue *args) {
    if ((intptr_t)mid == MID_contains && args && obj == (jobject)&g_obj_prefs) {
        jstring jk = (jstring)args[0].l;
        if (!jk) return JNI_FALSE;
        const char *k = jni->GetStringUTFChars(&jni, jk, NULL);
        jboolean r = (k && prefs_store_contains(k)) ? JNI_TRUE : JNI_FALSE;
        if (k) jni->ReleaseStringUTFChars(&jni, jk, (char *)k);
        return r;
    }
    if ((intptr_t)mid == MID_getBoolean && args && obj == (jobject)&g_obj_prefs) {
        jstring jk = (jstring)args[0].l;
        jboolean defv = args[1].z;
        if (!jk) return defv;
        const char *k = jni->GetStringUTFChars(&jni, jk, NULL);
        jboolean r = k ? (prefs_store_get_bool(k, defv != 0) ? JNI_TRUE : JNI_FALSE) : defv;
        if (k) jni->ReleaseStringUTFChars(&jni, jk, (char *)k);
        return r;
    }
    return orig_CallBooleanMethodA(env, obj, mid, args);
}

static void my_CallVoidMethodA(JNIEnv *env, jobject obj, jmethodID mid, const jvalue *args) {
    if ((intptr_t)mid == MID_gpg_setResultCallback && args) {
        gpg_invoke_result_cb(args[0].l);
        return;
    }
    if ((intptr_t)mid == MID_vid_setSplitOBB && args) {
        jstring jp = (jstring)args[1].l;
        const char *p = jp ? jni->GetStringUTFChars(&jni, jp, NULL) : NULL;
        video_vita_set_split_obb(obj, args[0].z != 0, p);
        if (jp && p) jni->ReleaseStringUTFChars(&jni, jp, (char *)p);
        return;
    }
    if ((intptr_t)mid == MID_vid_setFileName && args) {
        jstring jfn = (jstring)args[0].l;
        const char *fn = jfn ? jni->GetStringUTFChars(&jni, jfn, NULL) : NULL;
        video_vita_set_filename(obj, fn);
        if (jfn && fn) jni->ReleaseStringUTFChars(&jni, jfn, (char *)fn);
        return;
    }
    if ((intptr_t)mid == MID_vid_setLooping && args) { video_vita_set_looping(obj, args[0].z != 0); return; }
    if ((intptr_t)mid == MID_vid_setUnityTex && args) { video_vita_set_unity_texture(obj, args[0].i); return; }
    if ((intptr_t)mid == MID_vid_setSeekPos && args) { video_vita_set_seek_pos(obj, args[0].i); return; }
    if ((intptr_t)mid == MID_vid_play && args) { video_vita_play(obj, args[0].i); return; }
    if ((intptr_t)mid == MID_vid_setVolume && args) { video_vita_set_volume(obj, args[0].f); return; }
    orig_CallVoidMethodA(env, obj, mid, args);
}

static jint my_GetIntField(JNIEnv *env, jobject obj, jfieldID fid) {
    if ((intptr_t)fid == FID_what) {
        return g_msg_what;
    }
    return orig_GetIntField(env, obj, fid);
}

static const char *safe_class_name(jclass clazz) {
    uintptr_t p = (uintptr_t)clazz;
    if (!clazz || p == 0x42424242u || p == 0x69696969u) return "(sentinel)";
    return (const char *)clazz;
}

static jclass my_FindClass(JNIEnv *env, const char *name) {
    (void)env;
    return intern_class(name);
}

static jclass my_GetObjectClass(JNIEnv *env, jobject obj) {
    (void)env;
    if (obj == (jobject)&g_obj_unity_player) return intern_class("com/unity3d/player/UnityPlayer");
    if (obj == (jobject)&g_obj_context)      return intern_class("android/app/Activity");
    if (obj == (jobject)&g_obj_assets)       return intern_class("android/content/res/AssetManager");
    if (obj == (jobject)&g_obj_files_dir || obj == (jobject)&g_obj_cache_dir ||
        obj == (jobject)&g_obj_ext_dir   || obj == (jobject)&g_obj_obb_dir) {
        return intern_class("java/io/File");
    }
    if (input_vita_is_motion_event(obj)) return intern_class("android/view/MotionEvent");
    if (input_vita_is_key_event(obj))    return intern_class("android/view/KeyEvent");
    if (obj == input_vita_get_device_obj()) return intern_class("android/view/InputDevice");
    if (input_vita_is_motion_range(obj)) return intern_class("android/view/InputDevice$MotionRange");
    if (video_vita_is_player_obj(obj))   return intern_class("com/EasyMovieTexture/EasyMovieTexture");
    {
        uintptr_t a = (uintptr_t)obj;
        if (a >= (uintptr_t)&g_class_pool[0] && a < (uintptr_t)&g_class_pool[MAX_INTERNED_CLASSES]) {
            return intern_class("java/lang/Class");
        }
    }
    return intern_class("java/lang/Object");
}

static void my_DeleteGlobalRef(JNIEnv *env, jobject obj) {
    (void)env; (void)obj;
}

static jboolean my_IsInstanceOf(JNIEnv *env, jobject obj, jclass clazz) {
    (void)env;
    const char *cname = safe_class_name(clazz);
    if (!obj || !cname) return JNI_FALSE;
    if (obj == (jobject)&g_obj_context) {
        if (strcmp(cname, "android/app/Activity") == 0 ||
            strcmp(cname, "android/content/Context") == 0 ||
            strcmp(cname, "android/content/ContextWrapper") == 0 ||
            strcmp(cname, "android/view/ContextThemeWrapper") == 0) {
            return JNI_TRUE;
        }
    }
    if (obj == (jobject)&g_obj_unity_player && strstr(cname, "UnityPlayer")) {
        return JNI_TRUE;
    }
    if (obj == (jobject)&g_obj_assets && strstr(cname, "AssetManager")) {
        return JNI_TRUE;
    }
    if (input_vita_is_motion_event(obj)) {
        if (strcmp(cname, "android/view/MotionEvent") == 0 || strcmp(cname, "android/view/InputEvent") == 0) {
            return JNI_TRUE;
        }
    }
    if (input_vita_is_key_event(obj)) {
        if (strcmp(cname, "android/view/KeyEvent") == 0 || strcmp(cname, "android/view/InputEvent") == 0) {
            return JNI_TRUE;
        }
    }
    if (input_vita_is_motion_range(obj)) {
        if (strcmp(cname, "android/view/InputDevice$MotionRange") == 0) {
            return JNI_TRUE;
        }
    }
    if (obj == input_vita_get_device_obj()) {
        if (strcmp(cname, "android/view/InputDevice") == 0) {
            return JNI_TRUE;
        }
    }
    // KeyEvent/MotionEvent cross-checks happen twice per input event; never log on hot path (L2).
    if (!input_vita_is_key_event(obj) && !input_vita_is_motion_event(obj)) {
        static int unk_inst_logs = 0;
        if (++unk_inst_logs <= 3) {
            LOGI("[JNI] IsInstanceOf(obj=%p, class=\"%s\") -> FALSE", obj, cname);
        }
    }
    return JNI_FALSE;
}

static jthrowable my_ExceptionOccurred(JNIEnv *env) { (void)env; return g_pending_exception; }
static jboolean my_ExceptionCheck(JNIEnv *env) { (void)env; return g_pending_exception ? JNI_TRUE : JNI_FALSE; }
static void my_ExceptionClear(JNIEnv *env) { (void)env; g_pending_exception = NULL; }

static void *my_GetDirectBufferAddress(JNIEnv *env, jobject buf) {
    (void)env;
    if (buf == fmod_vita_get_buffer_obj()) {
        return fmod_vita_get_buffer_addr();
    }
    return NULL;
}

static jlong my_GetDirectBufferCapacity(JNIEnv *env, jobject buf) {
    (void)env;
    if (buf == fmod_vita_get_buffer_obj()) {
        return fmod_vita_get_buffer_capacity();
    }
    return 0;
}

static jmethodID my_GetMethodID(JNIEnv *env, jclass clazz, const char *name, const char *sig) {
    const char *cname = safe_class_name(clazz);
    if (cname && strcmp(cname, "org/fmod/FMODAudioDevice") == 0 && name) {
        if (strcmp(name, "<init>") == 0) return (jmethodID)(intptr_t)MID_fmod_init;
        if (strcmp(name, "start") == 0) return (jmethodID)(intptr_t)MID_fmod_start;
        if (strcmp(name, "stop") == 0) return (jmethodID)(intptr_t)MID_fmod_stop;
        if (strcmp(name, "close") == 0) return (jmethodID)(intptr_t)MID_fmod_close;
        if (strcmp(name, "isRunning") == 0) return (jmethodID)(intptr_t)MID_fmod_isRunning;
        if (strcmp(name, "startAudioRecord") == 0) return (jmethodID)(intptr_t)MID_fmod_startRecord;
        if (strcmp(name, "stopAudioRecord") == 0) return (jmethodID)(intptr_t)MID_fmod_stopRecord;
    }
    if (cname && strstr(cname, "EasyMovieTexture") != NULL && name) {
        if (strcmp(name, "<init>") == 0) return (jmethodID)(intptr_t)MID_vid_init;
        if (strcmp(name, "getClass") == 0 || strcmp(name, "toString") == 0 || strcmp(name, "equals") == 0) {
            return orig_GetMethodID(env, clazz, name, sig);
        }
        if (strcmp(name, "InitNative") == 0) return (jmethodID)(intptr_t)MID_vid_initNative;
        if (strcmp(name, "SetSplitOBB") == 0) return (jmethodID)(intptr_t)MID_vid_setSplitOBB;
        if (strcmp(name, "NDK_SetFileName") == 0) return (jmethodID)(intptr_t)MID_vid_setFileName;
        if (strcmp(name, "Load") == 0) return (jmethodID)(intptr_t)MID_vid_load;
        if (strcmp(name, "SetLooping") == 0) return (jmethodID)(intptr_t)MID_vid_setLooping;
        if (strcmp(name, "GetVideoWidth") == 0) return (jmethodID)(intptr_t)MID_vid_getWidth;
        if (strcmp(name, "GetVideoHeight") == 0) return (jmethodID)(intptr_t)MID_vid_getHeight;
        if (strcmp(name, "SetUnityTexture") == 0) return (jmethodID)(intptr_t)MID_vid_setUnityTex;
        if (strcmp(name, "SetWindowSize") == 0) return (jmethodID)(intptr_t)MID_vid_setWinSize;
        if (strcmp(name, "IsUpdateFrame") == 0) return (jmethodID)(intptr_t)MID_vid_isUpdateFrame;
        if (strcmp(name, "UpdateVideoTexture") == 0) return (jmethodID)(intptr_t)MID_vid_updateTex;
        if (strcmp(name, "GetStatus") == 0) return (jmethodID)(intptr_t)MID_vid_getStatus;
        if (strcmp(name, "GetSeekPosition") == 0) return (jmethodID)(intptr_t)MID_vid_getSeekPos;
        if (strcmp(name, "SetSeekPosition") == 0) return (jmethodID)(intptr_t)MID_vid_setSeekPos;
        if (strcmp(name, "Play") == 0) return (jmethodID)(intptr_t)MID_vid_play;
        if (strcmp(name, "Pause") == 0) return (jmethodID)(intptr_t)MID_vid_pause;
        if (strcmp(name, "RePlay") == 0) return (jmethodID)(intptr_t)MID_vid_replay;
        if (strcmp(name, "Stop") == 0) return (jmethodID)(intptr_t)MID_vid_stop;
        if (strcmp(name, "Reset") == 0) return (jmethodID)(intptr_t)MID_vid_reset;
        if (strcmp(name, "UnLoad") == 0) return (jmethodID)(intptr_t)MID_vid_unload;
        if (strcmp(name, "Destroy") == 0) return (jmethodID)(intptr_t)MID_vid_destroy;
        if (strcmp(name, "SetNotReady") == 0) return (jmethodID)(intptr_t)MID_vid_setNotReady;
        if (strcmp(name, "SetVolume") == 0) return (jmethodID)(intptr_t)MID_vid_setVolume;
        if (strcmp(name, "GetDuration") == 0) return (jmethodID)(intptr_t)MID_vid_getDuration;
        if (strcmp(name, "GetCurrentSeekPercent") == 0) return (jmethodID)(intptr_t)MID_vid_getSeekPercent;
        if (sig && strstr(sig, ")V")) return (jmethodID)(intptr_t)MID_nopVoid;
        if (sig && strstr(sig, ")I")) return (jmethodID)(intptr_t)MID_retZeroInt;
        if (sig && strstr(sig, ")Z")) return (jmethodID)(intptr_t)MID_retFalse;
        return (jmethodID)(intptr_t)MID_retNullObj;
    }
    if (cname && strcmp(cname, "android/view/KeyCharacterMap") == 0 && name) {
        if (strcmp(name, "get") == 0) return (jmethodID)(intptr_t)MID_retZeroInt;
    }
    if (cname && strcmp(cname, "java/lang/String") == 0 && name && strcmp(name, "<init>") == 0) {
        return (jmethodID)(intptr_t)MID_str_init;
    }
    if (name && strcmp(name, "getAccount") == 0 && sig && strstr(sig, ")L")) {
        // GooglePlayGames TokenResult.getAccount() -> NULL in offline SIGN_IN_REQUIRED state (P4)
        return (jmethodID)(intptr_t)MID_retNullObj;
    }
    if (name && strcmp(name, "recycle") == 0) {
        return (jmethodID)(intptr_t)MID_nopVoid;
    }
    if (name && sig) {
        if (strcmp(name, "getDevice") == 0 && strcmp(sig, "()Landroid/view/InputDevice;") == 0) {
            return (jmethodID)(intptr_t)MID_ie_getDevice;
        }
        if (strcmp(name, "getX") == 0) return (jmethodID)(intptr_t)(strcmp(sig, "(I)F") == 0 ? MID_me_getX1 : MID_me_getX0);
        if (strcmp(name, "getY") == 0) return (jmethodID)(intptr_t)(strcmp(sig, "(I)F") == 0 ? MID_me_getY1 : MID_me_getY0);
        if (strcmp(name, "getPressure") == 0) return (jmethodID)(intptr_t)(strcmp(sig, "(I)F") == 0 ? MID_me_getPressure1 : MID_me_getPressure0);
        if (strcmp(name, "getAxisValue") == 0) return (jmethodID)(intptr_t)(strcmp(sig, "(II)F") == 0 ? MID_me_getAxisValue2 : MID_me_getAxisValue1);
        if (strcmp(name, "getSize") == 0 && strstr(sig, ")F")) return (jmethodID)(intptr_t)MID_me_getSize;
        if (strcmp(name, "getOrientation") == 0 && strstr(sig, ")F")) return (jmethodID)(intptr_t)MID_me_getOrientation;
    }
    if (name && strcmp(name, "append") == 0 && sig) {
        if (strncmp(sig, "(I)", 3) == 0) {
            return (jmethodID)(intptr_t)MID_sb_append_int;
        }
        if (strncmp(sig, "(Ljava/lang/String;)", 20) == 0) {
            return (jmethodID)(intptr_t)MID_sb_append_str;
        }
    }
    if (name && strcmp(name, "show") == 0 && sig && strstr(sig, ")L")) {
        return (jmethodID)(intptr_t)MID_alert_show_obj;
    }
    jmethodID id = orig_GetMethodID(env, clazz, name, sig);
    if (!id) {
        LOGW("[JNI] GetMethodID UNMAPPED: class=%s method=%s %s",
             safe_class_name(clazz), name ? name : "?", sig ? sig : "?");
    }
    return id;
}

static jmethodID my_GetStaticMethodID(JNIEnv *env, jclass clazz, const char *name, const char *sig) {
    const char *cname = safe_class_name(clazz);
    if (cname && strcmp(cname, "android/view/KeyCharacterMap") == 0 && name) {
        if (strcmp(name, "load") == 0) return (jmethodID)(intptr_t)MID_obj_init;
    }
    if (cname && strstr(cname, "com/coresdk/iapnative/") != NULL && name) {
        if (sig && strstr(sig, ")V")) return (jmethodID)(intptr_t)MID_nopVoid;
        if (sig && strstr(sig, ")Ljava/lang/String;")) return (jmethodID)(intptr_t)MID_retEmptyStr;
        if (sig && strstr(sig, ")Z")) return (jmethodID)(intptr_t)MID_retFalse;
        if (sig && strstr(sig, ")I")) return (jmethodID)(intptr_t)MID_retZeroInt;
        return (jmethodID)(intptr_t)MID_retNullObj;
    }
    jmethodID id = orig_GetStaticMethodID(env, clazz, name, sig);
    if (!id) {
        LOGW("[JNI] GetStaticMethodID UNMAPPED: class=%s method=%s %s",
             safe_class_name(clazz), name ? name : "?", sig ? sig : "?");
    }
    return id;
}

static jfieldID my_GetFieldID(JNIEnv *env, jclass clazz, const char *name, const char *sig) {
    jfieldID id = orig_GetFieldID(env, clazz, name, sig);
    if (!id) {
        LOGW("[JNI] GetFieldID UNMAPPED: class=%s field=%s %s",
             safe_class_name(clazz), name ? name : "?", sig ? sig : "?");
    }
    return id;
}

static jfieldID my_GetStaticFieldID(JNIEnv *env, jclass clazz, const char *name, const char *sig) {
    jfieldID id = orig_GetStaticFieldID(env, clazz, name, sig);
    if (!id) {
        LOGW("[JNI] GetStaticFieldID UNMAPPED: class=%s field=%s %s",
             safe_class_name(clazz), name ? name : "?", sig ? sig : "?");
    }
    return id;
}

static void set_obj_field(int fid, jobject val) {
    size_t n = sizeof(fieldsObject) / sizeof(fieldsObject[0]);
    for (size_t i = 0; i < n; i++) {
        if (fieldsObject[i].id == fid) {
            fieldsObject[i].value = val;
            return;
        }
    }
}

void unity_jni_init(void) {
    jni_init();

    // Hook RegisterNatives, FindClass, GetObjectClass, DeleteGlobalRef, IsInstanceOf, and lookup loggers
    struct JNINativeInterface *iface = (struct JNINativeInterface *)jni;
    iface->RegisterNatives = my_RegisterNatives;
    iface->FindClass = my_FindClass;
    iface->GetObjectClass = my_GetObjectClass;
    iface->DeleteGlobalRef = my_DeleteGlobalRef;
    iface->IsInstanceOf = my_IsInstanceOf;
    iface->ExceptionOccurred = my_ExceptionOccurred;
    iface->ExceptionCheck = my_ExceptionCheck;
    iface->ExceptionClear = my_ExceptionClear;
    iface->FromReflectedMethod = my_FromReflectedMethod;
    iface->FromReflectedField = my_FromReflectedField;
    iface->GetDirectBufferAddress = my_GetDirectBufferAddress;
    iface->GetDirectBufferCapacity = my_GetDirectBufferCapacity;

    orig_CallStaticObjectMethodA = iface->CallStaticObjectMethodA;
    iface->CallStaticObjectMethodA = my_CallStaticObjectMethodA;
    orig_CallObjectMethodA = iface->CallObjectMethodA;
    iface->CallObjectMethodA = my_CallObjectMethodA;
    orig_CallIntMethodA = iface->CallIntMethodA;
    iface->CallIntMethodA = my_CallIntMethodA;
    orig_CallFloatMethodA = iface->CallFloatMethodA;
    iface->CallFloatMethodA = my_CallFloatMethodA;
    orig_CallBooleanMethodA = iface->CallBooleanMethodA;
    iface->CallBooleanMethodA = my_CallBooleanMethodA;
    orig_CallVoidMethodA = iface->CallVoidMethodA;
    iface->CallVoidMethodA = my_CallVoidMethodA;
    orig_GetIntField = iface->GetIntField;
    iface->GetIntField = my_GetIntField;

    prefs_store_load();

    orig_GetMethodID = iface->GetMethodID;
    iface->GetMethodID = my_GetMethodID;
    orig_GetStaticMethodID = iface->GetStaticMethodID;
    iface->GetStaticMethodID = my_GetStaticMethodID;
    orig_GetFieldID = iface->GetFieldID;
    iface->GetFieldID = my_GetFieldID;
    orig_GetStaticFieldID = iface->GetStaticFieldID;
    iface->GetStaticFieldID = my_GetStaticFieldID;

    // Sync DisplayMetrics dimensions with active render_scale resolution
    for (size_t i = 0; i < sizeof(fieldsInt) / sizeof(fieldsInt[0]); i++) {
        if (fieldsInt[i].id == FID_widthPixels)  fieldsInt[i].value = egl_shim_get_display_width();
        if (fieldsInt[i].id == FID_heightPixels) fieldsInt[i].value = egl_shim_get_display_height();
    }

    // Populate runtime jstring/jobject fields
    set_obj_field(FID_MODEL, make_jstr("PSVita"));
    set_obj_field(FID_BRAND, make_jstr("Sony"));
    set_obj_field(FID_MANUFACTURER, make_jstr("Sony"));
    set_obj_field(FID_DEVICE, make_jstr("vita"));
    set_obj_field(FID_HARDWARE, make_jstr("vita"));
    set_obj_field(FID_PRODUCT, make_jstr("vita"));
    set_obj_field(FID_CPU_ABI, make_jstr("armeabi-v7a"));
    set_obj_field(FID_RELEASE, make_jstr("9"));
    set_obj_field(FID_ID, make_jstr("PSVITA.001"));
    set_obj_field(FID_INCREMENTAL, make_jstr("1"));
    set_obj_field(FID_TAGS, make_jstr("release-keys"));
    set_obj_field(FID_sourceDir, make_jstr("/data/app/com.rayark.implosion.apk"));
    set_obj_field(FID_publicSourceDir, make_jstr("/data/app/com.rayark.implosion.apk"));
    set_obj_field(FID_splitPublicSourceDirs, NULL);
    set_obj_field(FID_nativeLibraryDir, make_jstr("/data/app/lib"));
    set_obj_field(FID_dataDir, make_jstr("/data/data/com.rayark.implosion"));
    set_obj_field(FID_currentActivity, (jobject)&g_obj_context);
    set_obj_field(FID_versionName, make_jstr("1.5.6"));
    set_obj_field(FID_metaData, (jobject)&g_obj_bundle);
    set_obj_field(FID_ANDROID_ID, make_jstr("android_id"));
    set_obj_field(FID_LOCATION_SERVICE, make_jstr("location"));
    set_obj_field(FID_MEDIA_MOUNTED, make_jstr("mounted"));
    set_obj_field(FID_DISPLAY_SERVICE, make_jstr("display"));
    set_obj_field(FID_VIBRATOR_SERVICE, make_jstr("vibrator"));
    set_obj_field(FID_MEDIA_ROUTER_SERVICE, make_jstr("media_router"));
    set_obj_field(FID_POWER_SERVICE, make_jstr("power"));
    set_obj_field(FID_AUDIO_SERVICE, make_jstr("audio"));
    set_obj_field(FID_FEATURE_AUDIO_LOW_LATENCY, make_jstr("android.hardware.audio.low_latency"));
    set_obj_field(FID_PROPERTY_OUTPUT_FRAMES_PER_BUFFER, make_jstr("android.media.property.OUTPUT_FRAMES_PER_BUFFER"));
    set_obj_field(FID_PROPERTY_OUTPUT_SAMPLE_RATE, make_jstr("android.media.property.OUTPUT_SAMPLE_RATE"));

    LOGI("unity_jni_init complete");
}

void *unity_jni_get_native(const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < g_num_natives; i++) {
        if (strcmp(g_natives[i].name, name) == 0) {
            return g_natives[i].fnPtr;
        }
    }
    return NULL;
}
