#ifndef IMPLOSION_VIDEO_VITA_H
#define IMPLOSION_VIDEO_VITA_H

#include <FalsoJNI.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// EasyMovieTexture MEDIAPLAYER_STATE enum
typedef enum {
    VIDEO_STATE_NOT_READY = 0,
    VIDEO_STATE_READY     = 1,
    VIDEO_STATE_END       = 2,
    VIDEO_STATE_PLAYING   = 3,
    VIDEO_STATE_PAUSED    = 4,
    VIDEO_STATE_STOPPED   = 5,
    VIDEO_STATE_ERROR     = 6,
} VitaVideoState;

// BlueDoveMediaRender native plugin entry points
void  video_vita_init_ndk(void);
void *video_vita_get_render_event_func(void);
int   video_vita_is_playing(void);

// EasyMovieTexture JNI instance lifecycle & queries
jobject  video_vita_create_obj(void);
int      video_vita_is_player_obj(jobject obj);
jint     video_vita_init_native(jobject obj);
void     video_vita_set_split_obb(jobject obj, int is_split, const char *obb_path);
void     video_vita_set_filename(jobject obj, const char *filename);
void     video_vita_set_not_ready(jobject obj);
jboolean video_vita_load(jobject obj);
void     video_vita_set_looping(jobject obj, int looping);
jint     video_vita_get_width(jobject obj);
jint     video_vita_get_height(jobject obj);
void     video_vita_set_unity_texture(jobject obj, jint tex_id);
void     video_vita_set_window_size(jobject obj);
jboolean video_vita_is_update_frame(jobject obj);
void     video_vita_update_texture(jobject obj);
jint     video_vita_get_status(jobject obj);
jint     video_vita_get_seek_pos(jobject obj);
void     video_vita_set_seek_pos(jobject obj, jint ms);
void     video_vita_play(jobject obj, jint ms);
void     video_vita_pause(jobject obj);
void     video_vita_replay(jobject obj);
void     video_vita_stop(jobject obj);
void     video_vita_reset(jobject obj);
void     video_vita_unload(jobject obj);
void     video_vita_destroy(jobject obj);
void     video_vita_set_volume(jobject obj, float vol);
jint     video_vita_get_duration(jobject obj);
jint     video_vita_get_seek_percent(jobject obj);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_VIDEO_VITA_H
