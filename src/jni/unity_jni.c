#include "jni/unity_jni.h"
#include "reimpl/fmod_vita.h"
#include "reimpl/logger.h"

#include <FalsoJNI_Impl.h>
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
static int g_obj_generic          = 0x199;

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
static jobject m_getName(jmethodID id, va_list args) { (void)id; (void)args; return make_jstr("com.unity3d.player.UnityPlayer"); }
static jobject m_getObbFilePath(jmethodID id, va_list args) {
    (void)id; (void)args;
    return make_jstr(DATA_PATH "main.200463000.com.rayark.implosion.obb");
}
static jobject m_retEmptyArray(jmethodID id, va_list args) {
    (void)id; (void)args;
    return (jobject)jni->NewObjectArray(&jni, 0, NULL, NULL);
}
static jobject m_retEmptyIntArray(jmethodID id, va_list args) {
    (void)id; (void)args;
    return (jobject)jni->NewIntArray(&jni, 0);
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
    return 0;
}

static void m_sendToTarget(jmethodID id, va_list args) {
    (void)id; (void)args;
    HandlerMsgArgs a;
    a.proxy_ptr = g_choreo_proxy_ptr;
    a.what = g_msg_what;
    SceUID th = sceKernelCreateThread("jni_handler", handler_msg_thread, 0x10000100, 0x20000, 0, 0, NULL);
    if (th >= 0) {
        sceKernelStartThread(th, sizeof(a), &a);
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
        return arg1 ? arg1 : (jobject)make_jstr("");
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
static jobject m_retIterator(jmethodID id, va_list args) { (void)id; (void)args; return (jobject)&g_obj_iterator; }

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

static jint m_ret0_int(jmethodID id, va_list args) { (void)id; (void)args; return 0; }
static jint m_ret1_int(jmethodID id, va_list args) { (void)id; (void)args; return 1; }
static jint m_getWidth(jmethodID id, va_list args) { (void)id; (void)args; return 960; }
static jint m_getHeight(jmethodID id, va_list args) { (void)id; (void)args; return 544; }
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
    { MID_retZeroInt, "getOrientation", METHOD_TYPE_INT },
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
};

MethodsBoolean methodsBoolean[] = {
    { MID_getBoolean, m_retFalse },
    { MID_retTrue, m_retTrue },
    { MID_retFalse, m_retFalse },
    { MID_showVideoPlayer, m_retFalse },
    { MID_displayChanged, m_retTrue },
    { MID_initializeGoogleAr, m_retFalse },
    { MID_exists, m_retTrue },
    { MID_mkdirs, m_retTrue },
    { MID_isDirectory, m_retTrue },
    { MID_hasNext, m_retFalse },
    { MID_commit, m_retTrue },
    { MID_post, m_retTrue },
    { MID_postDelayed, m_retTrue },
    { MID_equals, m_str_equals },
    { MID_contains, m_retFalse },
    { MID_hasVibrator, m_retFalse },
    { MID_handleMessage, m_retTrue },
    { MID_isBluetoothA2dpOn, m_retFalse },
    { MID_isSustainedPerformanceModeSupported, m_retFalse },
    { MID_fmod_isRunning, m_fmod_isRunning },
    { MID_hasSystemFeature, m_hasSystemFeature },
};
MethodsByte methodsByte[] = { { 0, NULL } };
MethodsChar methodsChar[] = { { 0, NULL } };
MethodsDouble methodsDouble[] = { { 0, NULL } };
MethodsFloat methodsFloat[] = {
    { MID_getRefreshRate, m_getRefreshRate },
    { MID_getDensity, m_getDensity },
};
MethodsInt methodsInt[] = {
    { MID_getWidth, m_getWidth },
    { MID_getHeight, m_getHeight },
    { MID_getRotation, m_getRotation },
    { MID_getNetworkConnectivity, m_ret0_int },
    { MID_getSplashMode, m_ret0_int },
    { MID_getInt, m_ret0_int },
    { MID_retZeroInt, m_ret1_int },
    { MID_string_length, m_string_length },
    { MID_getDisplayId, m_ret0_int },
    { MID_checkCallingOrSelfPermission, m_ret0_int },
    { MID_parseInt, m_parseInt },
    { MID_fmod_startRecord, m_ret0_int },
};
MethodsLong methodsLong[] = {
    { MID_getLong, m_ret0_long },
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
    { MID_putInt, m_retPrefsEditor },
    { MID_putString, m_retPrefsEditor },
    { MID_putFloat, m_retPrefsEditor },
    { MID_putBoolean, m_retPrefsEditor },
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
    { MID_getDeviceIds, m_retEmptyIntArray },
    { MID_handler_thread_init, m_retGenericObj },
    { MID_getLooper, m_retGenericObj },
    { MID_obtainMessage, m_obtainMessage },
    { MID_boolean_init, m_retGenericObj },
    { MID_choreo_getInstance, m_retGenericObj },
    { MID_refl_getConstructorID, m_refl_getConstructorID },
    { MID_refl_getMethodID, m_refl_getMethodID },
    { MID_refl_getFieldID, m_refl_getFieldID },
    { MID_refl_newProxyInstance, m_retGenericObj },
    { MID_class_forName, m_class_forName },
    { MID_fmod_init, m_fmod_init },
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
    { MID_apply, m_nop_void },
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
};

FieldsBoolean fieldsBoolean[] = { { 0, JNI_FALSE } };
FieldsByte fieldsByte[]       = { { 0, 0 } };
FieldsChar fieldsChar[]       = { { 0, 0 } };
FieldsDouble fieldsDouble[]   = { { 0, 0.0 } };
FieldsFloat fieldsFloat[]     = {
    { FID_density, 1.0f },
    { FID_xdpi, 220.0f },
    { FID_ydpi, 220.0f },
};
FieldsInt fieldsInt[] = {
    { FID_SDK_INT, 28 },
    { FID_widthPixels, 960 },
    { FID_heightPixels, 544 },
    { FID_densityDpi, 220 },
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
    if ((intptr_t)mid == MID_refl_newProxyInstance) {
        return (jobject)&g_obj_generic;
    }
    if ((intptr_t)mid == MID_class_forName && args) {
        return class_for_name_impl((jstring)args[0].l);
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
    return orig_CallObjectMethodA(env, obj, mid, args);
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
    LOGI("[JNI] IsInstanceOf(obj=%p, class=\"%s\") -> FALSE", obj, cname);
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
        if (strcmp(name, "<init>") == 0) return (jmethodID)(intptr_t)MID_obj_init;
        if (sig && strstr(sig, ")V")) return (jmethodID)(intptr_t)MID_nopVoid;
        if (sig && strstr(sig, ")I")) return (jmethodID)(intptr_t)MID_retZeroInt;
        if (sig && strstr(sig, ")Z")) return (jmethodID)(intptr_t)MID_retFalse;
        return (jmethodID)(intptr_t)MID_retNullObj;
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
    orig_GetIntField = iface->GetIntField;
    iface->GetIntField = my_GetIntField;

    orig_GetMethodID = iface->GetMethodID;
    iface->GetMethodID = my_GetMethodID;
    orig_GetStaticMethodID = iface->GetStaticMethodID;
    iface->GetStaticMethodID = my_GetStaticMethodID;
    orig_GetFieldID = iface->GetFieldID;
    iface->GetFieldID = my_GetFieldID;
    orig_GetStaticFieldID = iface->GetStaticFieldID;
    iface->GetStaticFieldID = my_GetStaticFieldID;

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
