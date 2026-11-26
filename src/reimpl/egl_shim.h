#ifndef IMPLOSION_EGL_SHIM_H
#define IMPLOSION_EGL_SHIM_H

#include <stdint.h>
#include <vitaGL.h>

#ifdef __cplusplus
extern "C" {
#endif

void egl_shim_ensure_vgl_init(void);
void egl_shim_boot_progress(float progress01, const char *stage, const char *detail);
void egl_shim_toggle_perf_hud(void);
int  egl_shim_video_enabled(void);
int  egl_shim_get_display_width(void);
int  egl_shim_get_display_height(void);
void *egl_shim_get_proc_address(const char *procname);
void egl_shim_upload_video_rgba(GLuint tex_id, GLsizei w, GLsizei h, const void *rgba);

EGLDisplay egl_shim_GetDisplay(void *display_id);
EGLBoolean egl_shim_Initialize(EGLDisplay dpy, EGLint *major, EGLint *minor);
EGLBoolean egl_shim_Terminate(EGLDisplay dpy);
const char *egl_shim_QueryString(EGLDisplay dpy, EGLint name);
EGLBoolean egl_shim_ChooseConfig(EGLDisplay dpy, const EGLint *attrib_list, EGLConfig *configs, EGLint config_size, EGLint *num_config);
EGLBoolean egl_shim_GetConfigAttrib(EGLDisplay dpy, EGLConfig config, EGLint attribute, EGLint *value);
EGLSurface egl_shim_CreateWindowSurface(EGLDisplay dpy, EGLConfig config, void *win, const EGLint *attrib_list);
EGLSurface egl_shim_CreatePbufferSurface(EGLDisplay dpy, EGLConfig config, const EGLint *attrib_list);
EGLBoolean egl_shim_DestroySurface(EGLDisplay dpy, EGLSurface surface);
EGLBoolean egl_shim_QuerySurface(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint *value);
EGLContext egl_shim_CreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context, const EGLint *attrib_list);
EGLBoolean egl_shim_DestroyContext(EGLDisplay dpy, EGLContext ctx);
EGLBoolean egl_shim_MakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx);
EGLContext egl_shim_GetCurrentContext(void);
EGLSurface egl_shim_GetCurrentSurface(EGLint readdraw);
EGLBoolean egl_shim_SwapInterval(EGLDisplay dpy, EGLint interval);
EGLBoolean egl_shim_SwapBuffers(EGLDisplay dpy, EGLSurface surface);
EGLint egl_shim_GetError(void);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_EGL_SHIM_H
