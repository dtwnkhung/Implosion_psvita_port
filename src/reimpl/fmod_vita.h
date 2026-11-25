#ifndef IMPLOSION_FMOD_VITA_H
#define IMPLOSION_FMOD_VITA_H

#include <jni.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Lifecycle hooks called from org/fmod/FMODAudioDevice JNI methods
void fmod_vita_start(jobject fmod_device_obj);
void fmod_vita_stop(void);
void fmod_vita_close(void);
int  fmod_vita_is_running(void);

// Direct ByteBuffer backing for FMOD fmodProcess(ByteBuffer)
jobject fmod_vita_get_buffer_obj(void);
void   *fmod_vita_get_buffer_addr(void);
jlong   fmod_vita_get_buffer_capacity(void);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_FMOD_VITA_H
