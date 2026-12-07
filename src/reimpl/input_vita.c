#include "reimpl/input_vita.h"
#include "reimpl/egl_shim.h"
#include "reimpl/test_harness.h"
#include "jni/unity_jni.h"
#include "reimpl/logger.h"

#include <math.h>
#include <string.h>
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/kernel/processmgr.h>

// Android Input constants
#define AINPUT_SOURCE_TOUCHSCREEN  0x00001002
#define AINPUT_SOURCE_GAMEPAD      0x00000401
#define AINPUT_SOURCE_DPAD         0x00000201
#define AINPUT_SOURCE_JOYSTICK     0x01000010

#define AMOTION_EVENT_ACTION_DOWN          0
#define AMOTION_EVENT_ACTION_UP            1
#define AMOTION_EVENT_ACTION_MOVE          2
#define AMOTION_EVENT_ACTION_POINTER_DOWN  5
#define AMOTION_EVENT_ACTION_POINTER_UP    6
#define AMOTION_EVENT_ACTION_MASK          0xFF
#define AMOTION_EVENT_ACTION_POINTER_SHIFT 8

#define AKEY_EVENT_ACTION_DOWN 0
#define AKEY_EVENT_ACTION_UP   1

#define AXIS_X        0
#define AXIS_Y        1
#define AXIS_Z        11
#define AXIS_RX       12
#define AXIS_RY       13
#define AXIS_RZ       14
#define AXIS_HAT_X    15
#define AXIS_HAT_Y    16
#define AXIS_LTRIGGER 17
#define AXIS_RTRIGGER 18

// Android KeyCodes (Unity 2018.4 range table @ libunity 0xd38650 maps these directly
// to Implosion's "SHIELD 1P" InputManager profile: A=btn0, B=btn1, X=btn2, Y=btn3,
// L1=btn4, R1=btn5, Start=btn10, Back/Select=btn11)
#define AKEYCODE_DPAD_UP       19
#define AKEYCODE_DPAD_DOWN     20
#define AKEYCODE_DPAD_LEFT     21
#define AKEYCODE_DPAD_RIGHT    22
#define AKEYCODE_BUTTON_A      96
#define AKEYCODE_BUTTON_B      97
#define AKEYCODE_BUTTON_X      99
#define AKEYCODE_BUTTON_Y      100
#define AKEYCODE_BUTTON_L1     102
#define AKEYCODE_BUTTON_R1     103
#define AKEYCODE_BUTTON_START  108
#define AKEYCODE_BUTTON_SELECT 109

static int g_obj_input_device = 0x5001;
static int g_obj_mr_list      = 0x5002;
static int g_obj_mr_iter      = 0x5003;

// Unity 2018.4 axis_std (@ libunity 0xd38618) maps:
//   axis 0=AXIS_X, 1=AXIS_Y, 2=AXIS_RX, 3=AXIS_RY, 4=AXIS_HAT_X, 5=AXIS_HAT_Y, 6=AXIS_LTRIGGER, 7=AXIS_RTRIGGER
// which matches Implosion's SHIELD 1P axes 0..7 1:1.
#define NUM_MOTION_RANGES 8
static const int g_mr_axes[NUM_MOTION_RANGES] = {
    AXIS_X, AXIS_Y, AXIS_RX, AXIS_RY, AXIS_HAT_X, AXIS_HAT_Y, AXIS_LTRIGGER, AXIS_RTRIGGER
};
static int g_obj_mr_items[NUM_MOTION_RANGES] = {
    0x5100, 0x5101, 0x5102, 0x5103, 0x5104, 0x5105, 0x5106, 0x5107
};
static int g_mr_iter_pos = 0;

// Ring pools for queued MotionEvent / KeyEvent instances (safe across MotionEvent.obtain())
#define MAX_POINTERS 4
#define EVENT_POOL_SIZE 64
typedef struct {
    int id;
    float x;
    float y;
    float pressure;
} TouchPointer;

typedef struct {
    int action;
    int source;
    int device_id;
    int64_t time_ms;
    int ptr_cnt;
    TouchPointer ptrs[MAX_POINTERS];
    float axes[24];
} VitaMotionEvent;

typedef struct {
    int action;
    int keycode;
    int source;
    int device_id;
    int64_t time_ms;
} VitaKeyEvent;

static VitaMotionEvent g_me_pool[EVENT_POOL_SIZE];
static unsigned int    g_me_pool_idx = 0;
static VitaMotionEvent *g_last_me = &g_me_pool[0];

static VitaKeyEvent    g_ke_pool[EVENT_POOL_SIZE];
static unsigned int    g_ke_pool_idx = 0;
static VitaKeyEvent    *g_last_ke = &g_ke_pool[0];

static VitaMotionEvent *alloc_me(void) {
    VitaMotionEvent *e = &g_me_pool[(g_me_pool_idx++) & (EVENT_POOL_SIZE - 1)];
    memset(e, 0, sizeof(*e));
    g_last_me = e;
    return e;
}

static VitaKeyEvent *alloc_ke(void) {
    VitaKeyEvent *e = &g_ke_pool[(g_ke_pool_idx++) & (EVENT_POOL_SIZE - 1)];
    memset(e, 0, sizeof(*e));
    g_last_ke = e;
    return e;
}

// Physical Vita input state vs. active state currently injected into Unity.
// Separating physical state (g_prev_phys_buttons) from Unity's active pressed state
// (g_unity_buttons) guarantees that opening/closing the Trainer overlay (L+R+START)
// or HUD shortcut (L+R+SELECT) always sends matching ACTION_UP / neutral axis /
// touch-release events to Unity and never leaves L, R, Start, sticks, or touch stuck.
static uint32_t g_prev_phys_buttons  = 0;
static uint32_t g_unity_buttons      = 0;
static uint32_t g_suppressed_buttons = 0;
static float    g_prev_axes[6]       = {0};
static int      g_prev_touch_cnt     = 0;
static TouchPointer g_prev_touches[MAX_POINTERS];
static int      g_suppress_touch     = 0;

static const struct { uint32_t vita_bit; int android_key; } k_vita_keymap[] = {
    { SCE_CTRL_CROSS,    AKEYCODE_BUTTON_A },
    { SCE_CTRL_CIRCLE,   AKEYCODE_BUTTON_B },
    { SCE_CTRL_SQUARE,   AKEYCODE_BUTTON_X },
    { SCE_CTRL_TRIANGLE, AKEYCODE_BUTTON_Y },
    { SCE_CTRL_LTRIGGER, AKEYCODE_BUTTON_L1 },
    { SCE_CTRL_RTRIGGER, AKEYCODE_BUTTON_R1 },
    { SCE_CTRL_START,    AKEYCODE_BUTTON_START },
    { SCE_CTRL_SELECT,   AKEYCODE_BUTTON_SELECT },
    { SCE_CTRL_UP,       AKEYCODE_DPAD_UP },
    { SCE_CTRL_DOWN,     AKEYCODE_DPAD_DOWN },
    { SCE_CTRL_LEFT,     AKEYCODE_DPAD_LEFT },
    { SCE_CTRL_RIGHT,    AKEYCODE_DPAD_RIGHT },
};

static float g_touch_max_x = 1920.0f;
static float g_touch_max_y = 1088.0f;
static int   g_inited = 0;

typedef jboolean (*inject_event_fn)(JNIEnv *, jobject, jobject);

void input_vita_init(void) {
    if (g_inited) return;
    g_inited = 1;
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    SceTouchPanelInfo info;
    memset(&info, 0, sizeof(info));
    if (sceTouchGetPanelInfo(SCE_TOUCH_PORT_FRONT, &info) >= 0 && info.maxAaX > 0 && info.maxAaY > 0) {
        g_touch_max_x = (float)(info.maxAaX - info.minAaX);
        g_touch_max_y = (float)(info.maxAaY - info.minAaY);
    }
    int disp_w = egl_shim_get_display_width();
    int disp_h = egl_shim_get_display_height();
    LOGI("[INPUT] PS Vita input initialized (ctrl ANALOG_WIDE, front touch %.0fx%.0f -> %dx%d)",
         g_touch_max_x, g_touch_max_y, disp_w, disp_h);
}

static int64_t now_ms(void) {
    return (int64_t)(sceKernelGetProcessTimeWide() / 1000ULL);
}

static float norm_stick(uint8_t raw) {
    float v = ((float)raw - 127.5f) / 127.5f;
    if (fabsf(v) < 0.15f) return 0.0f;
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    return v;
}

static const char *keycode_label(int keycode) {
    switch (keycode) {
        case AKEYCODE_BUTTON_A:      return "CROSS->A(btn0)";
        case AKEYCODE_BUTTON_B:      return "CIRCLE->B(btn1)";
        case AKEYCODE_BUTTON_X:      return "SQUARE->X(btn2)";
        case AKEYCODE_BUTTON_Y:      return "TRIANGLE->Y(btn3)";
        case AKEYCODE_BUTTON_L1:     return "L->L1(btn4)";
        case AKEYCODE_BUTTON_R1:     return "R->R1(btn5)";
        case AKEYCODE_BUTTON_START:  return "START->Start(btn10)";
        case AKEYCODE_BUTTON_SELECT: return "SELECT->Back(btn11)";
        case AKEYCODE_DPAD_UP:       return "DPAD_UP";
        case AKEYCODE_DPAD_DOWN:     return "DPAD_DOWN";
        case AKEYCODE_DPAD_LEFT:     return "DPAD_LEFT";
        case AKEYCODE_DPAD_RIGHT:    return "DPAD_RIGHT";
        default:                     return "KEY";
    }
}

static void dispatch_key(inject_event_fn fn, jobject player, int keycode, int action) {
    VitaKeyEvent *ke = alloc_ke();
    ke->action = action;
    ke->keycode = keycode;
    ke->source = (keycode >= AKEYCODE_DPAD_UP && keycode <= AKEYCODE_DPAD_RIGHT)
        ? (AINPUT_SOURCE_DPAD | AINPUT_SOURCE_GAMEPAD)
        : AINPUT_SOURCE_GAMEPAD;
    ke->device_id = 1;
    ke->time_ms = now_ms();
#ifdef IMPL_TEST_HARNESS
    static int key_logs = 0;
    if (++key_logs <= 80) {
        LOGI("[INPUT] KeyEvent %s %s keycode=%d src=0x%x",
             keycode_label(keycode),
             (action == AKEY_EVENT_ACTION_DOWN) ? "DOWN" : "UP",
             keycode, ke->source);
    }
#endif
    fn(&jni, player, (jobject)ke);
}

static void dispatch_touch_event(inject_event_fn fn, jobject player, int action,
                                 const TouchPointer *ptrs, int cnt) {
    if (cnt <= 0) return;
    if (cnt > MAX_POINTERS) cnt = MAX_POINTERS;
    VitaMotionEvent *me = alloc_me();
    me->action = action;
    me->source = AINPUT_SOURCE_TOUCHSCREEN;
    me->device_id = 0;
    me->time_ms = now_ms();
    me->ptr_cnt = cnt;
    memcpy(me->ptrs, ptrs, (size_t)cnt * sizeof(TouchPointer));
#ifdef IMPL_TEST_HARNESS
    static int touch_logs = 0;
    if ((action & AMOTION_EVENT_ACTION_MASK) != AMOTION_EVENT_ACTION_MOVE && ++touch_logs <= 30) {
        int idx = (action >> AMOTION_EVENT_ACTION_POINTER_SHIFT) & 0xFF;
        if (idx >= cnt) idx = 0;
        LOGI("[INPUT] Touch MotionEvent action=0x%x ptrs=%d pos=(%.1f, %.1f)",
             action, cnt, ptrs[idx].x, ptrs[idx].y);
    }
#endif
    fn(&jni, player, (jobject)me);
}

static void dispatch_axes(inject_event_fn fn, jobject player, const float axes[6]) {
    VitaMotionEvent *me = alloc_me();
    me->axes[AXIS_X] = axes[0];
    me->axes[AXIS_Y] = axes[1];
    me->axes[AXIS_RX] = axes[2];
    me->axes[AXIS_RY] = axes[3];
    me->axes[AXIS_HAT_X] = axes[4];
    me->axes[AXIS_HAT_Y] = axes[5];
    me->axes[AXIS_LTRIGGER] = 0.0f;
    me->axes[AXIS_RTRIGGER] = 0.0f;
    me->action = AMOTION_EVENT_ACTION_MOVE;
    me->source = AINPUT_SOURCE_JOYSTICK;
    me->device_id = 1;
    me->time_ms = now_ms();
    me->ptr_cnt = 1;
    me->ptrs[0].id = 0;
    me->ptrs[0].x = axes[0];
    me->ptrs[0].y = axes[1];
    me->ptrs[0].pressure = 1.0f;
    fn(&jni, player, (jobject)me);
}

// Cleanly release every button, analog/hat axis, and touch pointer that Unity
// currently considers pressed. Called when entering or exiting the Trainer menu
// so Unity's internal Input state can never get stuck on L, R, Start, etc.
static void release_all_unity_inputs(inject_event_fn fn, jobject player) {
    if (g_unity_buttons != 0) {
        for (size_t i = 0; i < sizeof(k_vita_keymap) / sizeof(k_vita_keymap[0]); i++) {
            if (g_unity_buttons & k_vita_keymap[i].vita_bit) {
                dispatch_key(fn, player, k_vita_keymap[i].android_key, AKEY_EVENT_ACTION_UP);
                g_unity_buttons &= ~k_vita_keymap[i].vita_bit;
            }
        }
        g_unity_buttons = 0;
    }

    int any_axis = 0;
    for (int i = 0; i < 6; i++) {
        if (fabsf(g_prev_axes[i]) > 0.001f) any_axis = 1;
        g_prev_axes[i] = 0.0f;
    }
    if (any_axis) {
        static const float zero_axes[6] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        dispatch_axes(fn, player, zero_axes);
    }

    if (g_prev_touch_cnt > 0) {
        int cnt = g_prev_touch_cnt;
        if (cnt > MAX_POINTERS) cnt = MAX_POINTERS;
        for (int p = cnt - 1; p > 0; p--) {
            int act = AMOTION_EVENT_ACTION_POINTER_UP | (p << AMOTION_EVENT_ACTION_POINTER_SHIFT);
            dispatch_touch_event(fn, player, act, g_prev_touches, p + 1);
        }
        dispatch_touch_event(fn, player, AMOTION_EVENT_ACTION_UP, g_prev_touches, 1);
        g_prev_touch_cnt = 0;
    }
}

void input_vita_poll_and_inject(jobject unity_player) {
    if (!g_inited) input_vita_init();
    inject_event_fn fn = (inject_event_fn)unity_jni_get_native("nativeInjectEvent");
    if (!fn || !unity_player) return;

    // 1. Poll physical buttons & dual analog sticks
    SceCtrlData pad;
    memset(&pad, 0, sizeof(pad));
    if (sceCtrlPeekBufferPositive(0, &pad, 1) >= 0) {
        test_harness_apply_ctrl(&pad);

        uint32_t hud_chord = SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER | SCE_CTRL_SELECT;
        int chord_now  = (pad.buttons & hud_chord) == hud_chord;
        int chord_prev = (g_prev_phys_buttons & hud_chord) == hud_chord;
        if (chord_now && !chord_prev) {
            egl_shim_toggle_perf_hud();
            // Suppress SELECT until physically released so HUD chord never leaks to Unity
            g_suppressed_buttons |= SCE_CTRL_SELECT;
        }

        uint32_t menu_chord = SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER | SCE_CTRL_START;
        int menu_now  = (pad.buttons & menu_chord) == menu_chord;
        int menu_prev = (g_prev_phys_buttons & menu_chord) == menu_chord;
        if (menu_now && !menu_prev) {
            egl_shim_menu_toggle();
            // Release all active Unity buttons (especially L/R held before START), sticks,
            // and touches immediately, and suppress held chord keys until released.
            release_all_unity_inputs(fn, unity_player);
            g_suppressed_buttons |= pad.buttons;
            g_suppress_touch = 1;
            g_prev_phys_buttons = pad.buttons;
            return;
        }

        if (egl_shim_menu_is_open()) {
            // Defensively ensure nothing stays pressed in Unity while Trainer overlay is open
            release_all_unity_inputs(fn, unity_player);
            uint32_t newly_pressed = pad.buttons & ~g_prev_phys_buttons;
            egl_shim_menu_handle_input(newly_pressed);
            if (!egl_shim_menu_is_open()) {
                // Menu was just closed (e.g. via CIRCLE): suppress currently held buttons
                // (CIRCLE or any chord key) until physically released so they never leak to Unity.
                g_suppressed_buttons |= pad.buttons;
                g_suppress_touch = 1;
            }
            g_prev_phys_buttons = pad.buttons;
            return;
        }

        // Un-suppress any button as soon as it is physically released.
        g_suppressed_buttons &= pad.buttons;
        uint32_t effective_buttons = pad.buttons & ~g_suppressed_buttons;

        // Diff against g_unity_buttons (what Unity actually thinks is pressed),
        // guaranteeing every ACTION_DOWN has a matching ACTION_UP and zero stuck keys.
        uint32_t changed = effective_buttons ^ g_unity_buttons;
        for (size_t i = 0; i < sizeof(k_vita_keymap) / sizeof(k_vita_keymap[0]); i++) {
            uint32_t bit = k_vita_keymap[i].vita_bit;
            if (changed & bit) {
                int pressed = (effective_buttons & bit) != 0;
                dispatch_key(fn, unity_player, k_vita_keymap[i].android_key,
                             pressed ? AKEY_EVENT_ACTION_DOWN : AKEY_EVENT_ACTION_UP);
                if (pressed) g_unity_buttons |= bit;
                else         g_unity_buttons &= ~bit;
            }
        }
        g_prev_phys_buttons = pad.buttons;

        float axes[6];
        axes[0] = norm_stick(pad.lx);
        axes[1] = norm_stick(pad.ly);
        axes[2] = norm_stick(pad.rx);
        axes[3] = norm_stick(pad.ry);
        axes[4] = ((effective_buttons & SCE_CTRL_RIGHT) ? 1.0f : 0.0f) - ((effective_buttons & SCE_CTRL_LEFT) ? 1.0f : 0.0f);
        axes[5] = ((effective_buttons & SCE_CTRL_DOWN) ? 1.0f : 0.0f) - ((effective_buttons & SCE_CTRL_UP) ? 1.0f : 0.0f);

        int axis_dirty = 0;
        for (int i = 0; i < 6; i++) {
            if (fabsf(axes[i] - g_prev_axes[i]) > 0.01f || fabsf(axes[i]) > 0.01f) {
                axis_dirty = 1;
            }
            g_prev_axes[i] = axes[i];
        }
        if (axis_dirty) {
            dispatch_axes(fn, unity_player, axes);
        }
    }

    // 2. Poll PS Vita front touchscreen
    SceTouchData td;
    memset(&td, 0, sizeof(td));
    if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td, 1) >= 0) {
        test_harness_apply_touch(&td, g_touch_max_x, g_touch_max_y);
        TouchPointer cur[MAX_POINTERS];
        int cur_cnt = (int)td.reportNum;
        if (cur_cnt > MAX_POINTERS) cur_cnt = MAX_POINTERS;
        if (g_suppress_touch) {
            if (cur_cnt == 0) {
                g_suppress_touch = 0;
            } else {
                return;
            }
        }
        float dw = (float)egl_shim_get_display_width();
        float dh = (float)egl_shim_get_display_height();
        for (int i = 0; i < cur_cnt; i++) {
            cur[i].id = td.report[i].id;
            cur[i].x = ((float)td.report[i].x / g_touch_max_x) * dw;
            cur[i].y = ((float)td.report[i].y / g_touch_max_y) * dh;
            cur[i].pressure = 1.0f;
        }

        // Detect lifted fingers (in prev but not in cur)
        for (int p = 0; p < g_prev_touch_cnt; p++) {
            int found = 0;
            for (int c = 0; c < cur_cnt; c++) {
                if (cur[c].id == g_prev_touches[p].id) { found = 1; break; }
            }
            if (!found) {
                int act = (g_prev_touch_cnt == 1)
                    ? AMOTION_EVENT_ACTION_UP
                    : (AMOTION_EVENT_ACTION_POINTER_UP | (p << AMOTION_EVENT_ACTION_POINTER_SHIFT));
                dispatch_touch_event(fn, unity_player, act, g_prev_touches, g_prev_touch_cnt);
            }
        }

        // Detect new fingers down (in cur but not in prev)
        int had_down = 0;
        for (int c = 0; c < cur_cnt; c++) {
            int found = 0;
            for (int p = 0; p < g_prev_touch_cnt; p++) {
                if (g_prev_touches[p].id == cur[c].id) { found = 1; break; }
            }
            if (!found) {
                had_down = 1;
                int act = (g_prev_touch_cnt == 0 && c == 0)
                    ? AMOTION_EVENT_ACTION_DOWN
                    : (AMOTION_EVENT_ACTION_POINTER_DOWN | (c << AMOTION_EVENT_ACTION_POINTER_SHIFT));
                dispatch_touch_event(fn, unity_player, act, cur, cur_cnt);
            }
        }

        // If fingers remained pressed, emit MOVE
        if (cur_cnt > 0 && !had_down) {
            dispatch_touch_event(fn, unity_player, AMOTION_EVENT_ACTION_MOVE, cur, cur_cnt);
        }

        g_prev_touch_cnt = cur_cnt;
        if (cur_cnt > 0) {
            memcpy(g_prev_touches, cur, (size_t)cur_cnt * sizeof(TouchPointer));
        }
    }
}

// --- JNI Accessors ---
jobject input_vita_get_device_obj(void)            { return (jobject)&g_obj_input_device; }
jobject input_vita_get_motion_range_list_obj(void) { return (jobject)&g_obj_mr_list; }
jobject input_vita_get_motion_range_iter_obj(void) { return (jobject)&g_obj_mr_iter; }

int input_vita_is_motion_event(jobject obj) {
    uintptr_t p = (uintptr_t)obj;
    return p >= (uintptr_t)&g_me_pool[0] && p < (uintptr_t)&g_me_pool[EVENT_POOL_SIZE];
}
int input_vita_is_key_event(jobject obj) {
    uintptr_t p = (uintptr_t)obj;
    return p >= (uintptr_t)&g_ke_pool[0] && p < (uintptr_t)&g_ke_pool[EVENT_POOL_SIZE];
}
int input_vita_is_motion_range(jobject obj) {
    for (int i = 0; i < NUM_MOTION_RANGES; i++) {
        if (obj == (jobject)&g_obj_mr_items[i]) return 1;
    }
    return 0;
}

jobject input_vita_me_obtain(jobject src_me) {
    const VitaMotionEvent *src = input_vita_is_motion_event(src_me)
        ? (const VitaMotionEvent *)src_me
        : g_last_me;
    VitaMotionEvent *dst = alloc_me();
    if (src) {
        *dst = *src;
    }
    return (jobject)dst;
}

static const VitaMotionEvent *resolve_me(jobject me_obj) {
    return input_vita_is_motion_event(me_obj) ? (const VitaMotionEvent *)me_obj : g_last_me;
}
static const VitaKeyEvent *resolve_ke(jobject ke_obj) {
    return input_vita_is_key_event(ke_obj) ? (const VitaKeyEvent *)ke_obj : g_last_ke;
}

int input_vita_range_count(void) { return NUM_MOTION_RANGES; }
jobject input_vita_range_get(int idx) {
    if (idx < 0 || idx >= NUM_MOTION_RANGES) return NULL;
    return (jobject)&g_obj_mr_items[idx];
}
void input_vita_iter_reset(void) { g_mr_iter_pos = 0; }
int input_vita_iter_has_next(void) { return g_mr_iter_pos < NUM_MOTION_RANGES; }
jobject input_vita_iter_next(void) {
    if (g_mr_iter_pos >= NUM_MOTION_RANGES) return NULL;
    return (jobject)&g_obj_mr_items[g_mr_iter_pos++];
}

int input_vita_range_get_axis(jobject range_obj) {
    for (int i = 0; i < NUM_MOTION_RANGES; i++) {
        if (range_obj == (jobject)&g_obj_mr_items[i]) return g_mr_axes[i];
    }
    return 0;
}
int   input_vita_range_get_source(jobject range_obj) { (void)range_obj; return AINPUT_SOURCE_JOYSTICK; }
float input_vita_range_get_min(jobject range_obj) {
    int ax = input_vita_range_get_axis(range_obj);
    return (ax == AXIS_LTRIGGER || ax == AXIS_RTRIGGER) ? 0.0f : -1.0f;
}
float input_vita_range_get_max(jobject range_obj)    { (void)range_obj; return 1.0f; }
float input_vita_range_get_flat(jobject range_obj)   { (void)range_obj; return 0.15f; }
float input_vita_range_get_fuzz(jobject range_obj)   { (void)range_obj; return 0.01f; }

int     input_vita_me_get_action(jobject me_obj)        { return resolve_me(me_obj)->action; }
int     input_vita_me_get_action_masked(jobject me_obj) { return resolve_me(me_obj)->action & AMOTION_EVENT_ACTION_MASK; }
int     input_vita_me_get_action_index(jobject me_obj)  { return (resolve_me(me_obj)->action >> AMOTION_EVENT_ACTION_POINTER_SHIFT) & 0xFF; }
int     input_vita_me_get_source(jobject me_obj)        { return resolve_me(me_obj)->source; }
int     input_vita_me_get_device_id(jobject me_obj)     { return resolve_me(me_obj)->device_id; }
int64_t input_vita_me_get_event_time(jobject me_obj)    { return resolve_me(me_obj)->time_ms; }
int     input_vita_me_get_pointer_count(jobject me_obj) { return resolve_me(me_obj)->ptr_cnt; }
int     input_vita_me_get_pointer_id(jobject me_obj, int i) {
    const VitaMotionEvent *e = resolve_me(me_obj);
    return (i >= 0 && i < e->ptr_cnt) ? e->ptrs[i].id : 0;
}
float   input_vita_me_get_x(jobject me_obj, int i) {
    const VitaMotionEvent *e = resolve_me(me_obj);
    return (i >= 0 && i < e->ptr_cnt) ? e->ptrs[i].x : 0.0f;
}
float   input_vita_me_get_y(jobject me_obj, int i) {
    const VitaMotionEvent *e = resolve_me(me_obj);
    return (i >= 0 && i < e->ptr_cnt) ? e->ptrs[i].y : 0.0f;
}
float   input_vita_me_get_pressure(jobject me_obj, int i) {
    const VitaMotionEvent *e = resolve_me(me_obj);
    return (i >= 0 && i < e->ptr_cnt) ? e->ptrs[i].pressure : 0.0f;
}
int     input_vita_me_get_tool_type(jobject me_obj, int i) { (void)me_obj; (void)i; return 1; }
float   input_vita_me_get_axis_value(jobject me_obj, int axis, int ptr_idx) {
    const VitaMotionEvent *e = resolve_me(me_obj);
    if (e->source == AINPUT_SOURCE_TOUCHSCREEN) {
        if (axis == AXIS_X) return input_vita_me_get_x(me_obj, ptr_idx);
        if (axis == AXIS_Y) return input_vita_me_get_y(me_obj, ptr_idx);
        return 0.0f;
    }
    if (axis >= 0 && axis < 24) return e->axes[axis];
    return 0.0f;
}

int     input_vita_ke_get_action(jobject ke_obj)     { return resolve_ke(ke_obj)->action; }
int     input_vita_ke_get_key_code(jobject ke_obj)   { return resolve_ke(ke_obj)->keycode; }
int     input_vita_ke_get_scan_code(jobject ke_obj)  { return resolve_ke(ke_obj)->keycode; }
int     input_vita_ke_get_source(jobject ke_obj)     { return resolve_ke(ke_obj)->source; }
int     input_vita_ke_get_device_id(jobject ke_obj)  { return resolve_ke(ke_obj)->device_id; }
int64_t input_vita_ke_get_event_time(jobject ke_obj) { return resolve_ke(ke_obj)->time_ms; }
