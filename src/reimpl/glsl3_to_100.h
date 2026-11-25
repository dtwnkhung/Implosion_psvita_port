#ifndef IMPLOSION_GLSL3_TO_100_H
#define IMPLOSION_GLSL3_TO_100_H

#include <vitaGL.h>

#ifdef __cplusplus
extern "C" {
#endif

// Translate a GLSL ES 3.00 (#version 300 es) shader into GLSL ES 1.00 compatible
// with vitaGL's built-in GLSL->Cg translator.
// Returns a newly malloc'd NUL-terminated string (caller frees), or NULL if no translation needed.
char *glsl3_to_100_translate(const char *src, GLenum shader_type);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_GLSL3_TO_100_H
