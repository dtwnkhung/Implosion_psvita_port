#ifndef IMPLOSION_INPUT_VITA_H
#define IMPLOSION_INPUT_VITA_H

#include <jni.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Initialize Vita touch & controller sampling
void input_vita_init(void);

// Poll PS Vita buttons, dual sticks, and front touch; inject Android KeyEvent / MotionEvent
// into UnityPlayer.nativeInjectEvent. Call once per frame before nativeRender().
void input_vita_poll_and_inject(jobject unity_player);

// JNI object sentinels & accessors for unity_jni.c
jobject input_vita_get_device_obj(void);
jobject input_vita_get_motion_range_list_obj(void);
jobject input_vita_get_motion_range_iter_obj(void);
jobject input_vita_me_obtain(jobject src_me);

int   input_vita_is_motion_event(jobject obj);
int   input_vita_is_key_event(jobject obj);
int   input_vita_is_motion_range(jobject obj);

// InputDevice / MotionRange queries
int   input_vita_range_count(void);
jobject input_vita_range_get(int idx);
void  input_vita_iter_reset(void);
int   input_vita_iter_has_next(void);
jobject input_vita_iter_next(void);
int   input_vita_range_get_axis(jobject range_obj);
int   input_vita_range_get_source(jobject range_obj);
float input_vita_range_get_min(jobject range_obj);
float input_vita_range_get_max(jobject range_obj);
float input_vita_range_get_flat(jobject range_obj);
float input_vita_range_get_fuzz(jobject range_obj);

// MotionEvent queries (per-instance)
int     input_vita_me_get_action(jobject me_obj);
int     input_vita_me_get_action_masked(jobject me_obj);
int     input_vita_me_get_action_index(jobject me_obj);
int     input_vita_me_get_source(jobject me_obj);
int     input_vita_me_get_device_id(jobject me_obj);
int64_t input_vita_me_get_event_time(jobject me_obj);
int     input_vita_me_get_pointer_count(jobject me_obj);
int     input_vita_me_get_pointer_id(jobject me_obj, int pointer_idx);
float   input_vita_me_get_x(jobject me_obj, int pointer_idx);
float   input_vita_me_get_y(jobject me_obj, int pointer_idx);
float   input_vita_me_get_pressure(jobject me_obj, int pointer_idx);
int     input_vita_me_get_tool_type(jobject me_obj, int pointer_idx);
float   input_vita_me_get_axis_value(jobject me_obj, int axis, int pointer_idx);

// KeyEvent queries (per-instance)
int     input_vita_ke_get_action(jobject ke_obj);
int     input_vita_ke_get_key_code(jobject ke_obj);
int     input_vita_ke_get_scan_code(jobject ke_obj);
int     input_vita_ke_get_source(jobject ke_obj);
int     input_vita_ke_get_device_id(jobject ke_obj);
int64_t input_vita_ke_get_event_time(jobject ke_obj);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_INPUT_VITA_H
