#include "reimpl/egl_shim.h"
#include "reimpl/logger.h"

#include <stdlib.h>
#include <string.h>

static int g_vgl_inited = 0;
static EGLContext g_cur_ctx = (EGLContext)0x5151;
static EGLSurface g_cur_surf = (EGLSurface)0x5252;

void egl_shim_ensure_vgl_init(void) {
    if (g_vgl_inited) return;
    g_vgl_inited = 1;
    LOGI("Initializing vitaGL (960x544, ram=24MB, cdram=100MB, phycont=16MB)...");
    vglSetSemanticBindingMode(VGL_MODE_POSTPONED);
    vglInitWithCustomSizes(
        0x800000,           // legacy pool 8 MB
        960, 544,
        24 * 1024 * 1024,   // RAM pool
        100 * 1024 * 1024,  // CDRAM pool
        16 * 1024 * 1024,   // phycont pool
        0,
        SCE_GXM_MULTISAMPLE_NONE
    );
    LOGI("vitaGL initialized: renderer=\"%s\"", (const char *)glGetString(GL_RENDERER));
}

// Report OpenGL ES 3.0 so Unity 2018.4 loads platform-9 (#version 300 es) shaders!
// Do NOT advertise GL_KHR_texture_compression_astc_ldr so Unity uses its built-in CPU ASTC decoder.
static const GLubyte *gl_shim_GetString(GLenum name) {
    switch (name) {
        case GL_VERSION:
            return (const GLubyte *)"OpenGL ES 3.0 vitaGL";
        case GL_SHADING_LANGUAGE_VERSION:
            return (const GLubyte *)"OpenGL ES GLSL ES 3.00";
        case GL_VENDOR:
            return (const GLubyte *)"Imagination Technologies";
        case GL_RENDERER:
            return (const GLubyte *)"PowerVR SGX 543MP4+ (vitaGL)";
        case GL_EXTENSIONS:
            return (const GLubyte *)"GL_OES_compressed_ETC1_RGB8_texture GL_OES_depth24 GL_OES_depth_texture "
                                    "GL_OES_packed_depth_stencil GL_OES_rgb8_rgba8 GL_OES_standard_derivatives "
                                    "GL_OES_texture_npot GL_OES_vertex_half_float GL_OES_vertex_array_object "
                                    "GL_EXT_texture_filter_anisotropic GL_EXT_discard_framebuffer "
                                    "GL_EXT_color_buffer_half_float GL_EXT_texture_rg";
        default:
            return glGetString(name);
    }
}

static const GLubyte *gl_shim_GetStringi(GLenum name, GLuint index) {
    if (name == GL_EXTENSIONS) {
        static const char *exts[] = {
            "GL_OES_compressed_ETC1_RGB8_texture",
            "GL_OES_depth24",
            "GL_OES_depth_texture",
            "GL_OES_packed_depth_stencil",
            "GL_OES_rgb8_rgba8",
            "GL_OES_standard_derivatives",
            "GL_OES_texture_npot",
            "GL_OES_vertex_half_float",
            "GL_OES_vertex_array_object",
            "GL_EXT_texture_filter_anisotropic",
            "GL_EXT_discard_framebuffer",
            "GL_EXT_color_buffer_half_float",
            "GL_EXT_texture_rg"
        };
        if (index < sizeof(exts) / sizeof(exts[0])) return (const GLubyte *)exts[index];
        return NULL;
    }
    return glGetStringi(name, index);
}

static void gl_shim_GetIntegerv(GLenum pname, GLint *params) {
    if (!params) return;
    switch (pname) {
        case 0x821B: // GL_MAJOR_VERSION
            *params = 3; return;
        case 0x821C: // GL_MINOR_VERSION
            *params = 0; return;
        case 0x821D: // GL_NUM_EXTENSIONS
            *params = 13; return;
        case 0x8B4A: // GL_MAX_VERTEX_UNIFORM_COMPONENTS
            *params = 1024; return;
        case 0x8B49: // GL_MAX_FRAGMENT_UNIFORM_COMPONENTS
            *params = 1024; return;
        case 0x8A2B: // GL_MAX_VERTEX_UNIFORM_BLOCKS
        case 0x8A2D: // GL_MAX_FRAGMENT_UNIFORM_BLOCKS
        case 0x8A2E: // GL_MAX_COMBINED_UNIFORM_BLOCKS
        case 0x8A2F: // GL_MAX_UNIFORM_BUFFER_BINDINGS
            *params = 12; return;
        case 0x8A30: // GL_MAX_UNIFORM_BLOCK_SIZE
            *params = 16384; return;
        case 0x8A34: // GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT
            *params = 16; return;
        case 0x8824: // GL_MAX_DRAW_BUFFERS
        case 0x8CDF: // GL_MAX_COLOR_ATTACHMENTS
            *params = 1; return;
        case 0x8D57: // GL_MAX_SAMPLES
            *params = 0; return;
        case 0x88FF: // GL_MAX_ARRAY_TEXTURE_LAYERS
            *params = 256; return;
        case 0x8073: // GL_MAX_3D_TEXTURE_SIZE
            *params = 256; return;
        default:
            glGetIntegerv(pname, params);
            return;
    }
}

static void gl_shim_DrawBuffers(GLsizei n, const GLenum *bufs) { (void)n; (void)bufs; }
static void gl_shim_InvalidateFramebuffer(GLenum target, GLsizei numAttachments, const GLenum *attachments) {
    (void)target; (void)numAttachments; (void)attachments;
}
static void gl_shim_DiscardFramebufferEXT(GLenum target, GLsizei numAttachments, const GLenum *attachments) {
    (void)target; (void)numAttachments; (void)attachments;
}
static void gl_shim_TexStorage2D(GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height) {
    (void)levels;
    GLenum fmt = GL_RGBA, type = GL_UNSIGNED_BYTE;
    if (internalformat == GL_RGB || internalformat == 0x8051) fmt = GL_RGB;
    glTexImage2D(target, 0, (GLint)fmt, width, height, 0, fmt, type, NULL);
}
static void gl_shim_TexImage3D(GLenum target, GLint level, GLint internalformat, GLsizei w, GLsizei h, GLsizei d,
                               GLint border, GLenum format, GLenum type, const void *data) {
    (void)target; (void)level; (void)internalformat; (void)w; (void)h; (void)d;
    (void)border; (void)format; (void)type; (void)data;
}
static void gl_shim_TexSubImage3D(GLenum target, GLint level, GLint xo, GLint yo, GLint zo,
                                  GLsizei w, GLsizei h, GLsizei d, GLenum format, GLenum type, const void *data) {
    (void)target; (void)level; (void)xo; (void)yo; (void)zo;
    (void)w; (void)h; (void)d; (void)format; (void)type; (void)data;
}
static void gl_shim_RenderbufferStorageMultisample(GLenum target, GLsizei samples, GLenum internalformat, GLsizei width, GLsizei height) {
    (void)samples;
    glRenderbufferStorage(target, internalformat, width, height);
}
static void *gl_shim_FenceSync(GLenum condition, GLbitfield flags) { (void)condition; (void)flags; return (void *)1; }
static void gl_shim_DeleteSync(void *sync) { (void)sync; }
static GLenum gl_shim_ClientWaitSync(void *sync, GLbitfield flags, uint64_t timeout) {
    (void)sync; (void)flags; (void)timeout;
    return 0x911A; // GL_ALREADY_SIGNALED
}
static void gl_shim_WaitSync(void *sync, GLbitfield flags, uint64_t timeout) { (void)sync; (void)flags; (void)timeout; }
static void gl_shim_ReadBuffer(GLenum mode) { (void)mode; }
static void gl_shim_VertexAttribDivisor(GLuint index, GLuint divisor) { (void)index; (void)divisor; }
static void gl_shim_VertexAttribIPointer(GLuint index, GLint size, GLenum type, GLsizei stride, const void *pointer) {
    glVertexAttribPointer(index, size, type, GL_FALSE, stride, pointer);
}
static void gl_shim_ProgramBinary(GLuint prog, GLenum fmt, const void *bin, GLsizei len) { (void)prog; (void)fmt; (void)bin; (void)len; }
static void gl_shim_GetProgramBinary(GLuint prog, GLsizei bufSize, GLsizei *len, GLenum *fmt, void *bin) {
    (void)prog; (void)bufSize; (void)fmt; (void)bin;
    if (len) *len = 0;
}
static void gl_shim_ProgramParameteri(GLuint prog, GLenum pname, GLint value) { (void)prog; (void)pname; (void)value; }

static void gl_shim_GetShaderPrecisionFormat(GLenum shadertype, GLenum precisiontype, GLint *range, GLint *precision) {
    (void)shadertype;
    if (precisiontype >= 0x8DF3 && precisiontype <= 0x8DF5) { // LOW_INT..HIGH_INT
        if (range) { range[0] = 31; range[1] = 30; }
        if (precision) *precision = 0;
    } else { // LOW_FLOAT..HIGH_FLOAT
        if (range) { range[0] = 127; range[1] = 127; }
        if (precision) *precision = 23;
    }
}
static void gl_shim_DetachShader(GLuint program, GLuint shader) { (void)program; (void)shader; }
static void gl_shim_ValidateProgram(GLuint program) { (void)program; }
static void gl_shim_GetActiveUniformBlockiv(GLuint prog, GLuint idx, GLenum pname, GLint *params) {
    (void)prog; (void)idx; (void)pname;
    if (params) *params = 0;
}
static void gl_shim_GetActiveUniformBlockName(GLuint prog, GLuint idx, GLsizei bufSize, GLsizei *length, GLchar *name) {
    (void)prog; (void)idx;
    if (length) *length = 0;
    if (name && bufSize > 0) name[0] = '\0';
}
static void gl_shim_GetActiveUniformsiv(GLuint prog, GLsizei count, const GLuint *indices, GLenum pname, GLint *params) {
    (void)prog; (void)indices; (void)pname;
    if (params) {
        for (GLsizei i = 0; i < count; i++) params[i] = 0;
    }
}
static void gl_shim_GetUniformIndices(GLuint prog, GLsizei count, const GLchar *const *names, GLuint *indices) {
    (void)prog; (void)names;
    if (indices) {
        for (GLsizei i = 0; i < count; i++) indices[i] = 0xFFFFFFFFu;
    }
}
static void gl_shim_GetUniformiv(GLuint prog, GLint loc, GLint *params) { (void)prog; (void)loc; if (params) *params = 0; }
static void gl_shim_GetIntegeri_v(GLenum target, GLuint index, GLint *data) { (void)target; (void)index; if (data) *data = 0; }
static void gl_shim_GetInternalformativ(GLenum target, GLenum fmt, GLenum pname, GLsizei bufSize, GLint *params) {
    (void)target; (void)fmt; (void)pname;
    if (params && bufSize > 0) params[0] = 0;
}
static void gl_shim_GetRenderbufferParameteriv(GLenum target, GLenum pname, GLint *params) { (void)target; (void)pname; if (params) *params = 0; }
static void gl_shim_GetTexParameteriv(GLenum target, GLenum pname, GLint *params) { (void)target; (void)pname; if (params) *params = 0; }
static void gl_shim_Uniform1uiv(GLint loc, GLsizei count, const GLuint *v) { glUniform1iv(loc, count, (const GLint *)v); }
static void gl_shim_Uniform2uiv(GLint loc, GLsizei count, const GLuint *v) { glUniform2iv(loc, count, (const GLint *)v); }
static void gl_shim_Uniform3uiv(GLint loc, GLsizei count, const GLuint *v) { glUniform3iv(loc, count, (const GLint *)v); }
static void gl_shim_Uniform4uiv(GLint loc, GLsizei count, const GLuint *v) { glUniform4iv(loc, count, (const GLint *)v); }
static void gl_shim_CompressedTexSubImage2D(GLenum t, GLint l, GLint xo, GLint yo, GLsizei w, GLsizei h, GLenum f, GLsizei sz, const void *d) {
    (void)t; (void)l; (void)xo; (void)yo; (void)w; (void)h; (void)f; (void)sz; (void)d;
}
static void gl_shim_CompressedTexSubImage3D(GLenum t, GLint l, GLint xo, GLint yo, GLint zo, GLsizei w, GLsizei h, GLsizei dep, GLenum f, GLsizei sz, const void *d) {
    (void)t; (void)l; (void)xo; (void)yo; (void)zo; (void)w; (void)h; (void)dep; (void)f; (void)sz; (void)d;
}
static void gl_shim_CopyBufferSubData(GLenum rt, GLenum wt, GLintptr ro, GLintptr wo, GLsizeiptr sz) {
    (void)rt; (void)wt; (void)ro; (void)wo; (void)sz;
}
static void gl_shim_FramebufferTextureLayer(GLenum t, GLenum a, GLuint tex, GLint l, GLint layer) {
    (void)layer;
    glFramebufferTexture2D(t, a, GL_TEXTURE_2D, tex, l);
}
static void gl_shim_TexStorage3D(GLenum t, GLsizei l, GLenum f, GLsizei w, GLsizei h, GLsizei d) {
    (void)t; (void)l; (void)f; (void)w; (void)h; (void)d;
}
static GLboolean gl_shim_IsVertexArray(GLuint arr) { return arr != 0 ? GL_TRUE : GL_FALSE; }
static void gl_shim_nop_void(void) {}
static void gl_shim_GenDummy(GLsizei n, GLuint *ids) {
    static GLuint next_id = 1;
    if (ids) for (GLsizei i = 0; i < n; i++) ids[i] = next_id++;
}

static uint32_t g_shader_src_cnt = 0;
static uint32_t g_shader_cmp_cnt = 0;
static uint32_t g_prog_link_cnt  = 0;
static uint32_t g_draw_cnt       = 0;
static uint32_t g_swap_cnt       = 0;

static void gl_shim_ShaderSource(GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length) {
    uint32_t idx = ++g_shader_src_cnt;
    if (idx <= 5) {
        char preview[160] = {0};
        if (count > 0 && string && string[0]) {
            size_t len = (length && length[0] >= 0) ? (size_t)length[0] : strlen(string[0]);
            if (len >= sizeof(preview)) len = sizeof(preview) - 1;
            memcpy(preview, string[0], len);
            for (size_t i = 0; i < len; i++) {
                if (preview[i] == '\n' || preview[i] == '\r') preview[i] = ' ';
            }
        }
        LOGI("[GL] glShaderSource #%u (shader=%u, count=%d): \"%.120s\"", idx, shader, (int)count, preview);
    }
    glShaderSource(shader, count, (const GLchar **)string, length);
}

static void gl_shim_CompileShader(GLuint shader) {
    uint32_t idx = ++g_shader_cmp_cnt;
    if (idx <= 5) {
        LOGI("[GL] glCompileShader #%u (shader=%u) begin...", idx, shader);
    }
    glCompileShader(shader);
    if (idx <= 5) {
        GLint ok = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char logbuf[256] = {0};
            glGetShaderInfoLog(shader, sizeof(logbuf) - 1, NULL, logbuf);
            LOGW("[GL] glCompileShader #%u FAILED: %.200s", idx, logbuf);
        } else {
            LOGI("[GL] glCompileShader #%u OK", idx);
        }
    }
}

static void gl_shim_LinkProgram(GLuint program) {
    uint32_t idx = ++g_prog_link_cnt;
    glLinkProgram(program);
    if (idx <= 5) {
        GLint ok = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        LOGI("[GL] glLinkProgram #%u (prog=%u) status=%d", idx, program, (int)ok);
    }
}

static void gl_shim_DrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) {
    uint32_t idx = ++g_draw_cnt;
    if (idx <= 3 || (idx % 500) == 0) {
        LOGI("[GL] glDrawElements #%u (mode=0x%x, count=%d)", idx, mode, (int)count);
    }
    glDrawElements(mode, count, type, indices);
}

static void gl_shim_DrawArrays(GLenum mode, GLint first, GLsizei count) {
    uint32_t idx = ++g_draw_cnt;
    if (idx <= 3 || (idx % 500) == 0) {
        LOGI("[GL] glDrawArrays #%u (mode=0x%x, count=%d)", idx, mode, (int)count);
    }
    glDrawArrays(mode, first, count);
}

// Softfp (AAPCS) trampolines for GL functions taking float args
#define SFP __attribute__((pcs("aapcs")))
static SFP void sfp_glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { glClearColor(r, g, b, a); }
static SFP void sfp_glClearDepthf(GLfloat d) { glClearDepthf(d); }
static SFP void sfp_glDepthRangef(GLfloat n, GLfloat f) { glDepthRangef(n, f); }
static SFP void sfp_glBlendColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { (void)r; (void)g; (void)b; (void)a; }
static SFP void sfp_glLineWidth(GLfloat w) { glLineWidth(w); }
static SFP void sfp_glPolygonOffset(GLfloat f, GLfloat u) { glPolygonOffset(f, u); }
static SFP void sfp_glSampleCoverage(GLfloat v, GLboolean inv) { (void)v; (void)inv; }
static SFP void sfp_glTexParameterf(GLenum t, GLenum p, GLfloat v) { glTexParameterf(t, p, v); }
static SFP void sfp_glSamplerParameterf(GLuint s, GLenum p, GLfloat v) { glSamplerParameterf(s, p, v); }
static SFP void sfp_glUniform1f(GLint l, GLfloat v0) { glUniform1f(l, v0); }
static SFP void sfp_glUniform2f(GLint l, GLfloat v0, GLfloat v1) { glUniform2f(l, v0, v1); }
static SFP void sfp_glUniform3f(GLint l, GLfloat v0, GLfloat v1, GLfloat v2) { glUniform3f(l, v0, v1, v2); }
static SFP void sfp_glUniform4f(GLint l, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) { glUniform4f(l, v0, v1, v2, v3); }
static SFP void sfp_glVertexAttrib1f(GLuint i, GLfloat v0) { glVertexAttrib1f(i, v0); }
static SFP void sfp_glVertexAttrib2f(GLuint i, GLfloat v0, GLfloat v1) { glVertexAttrib2f(i, v0, v1); }
static SFP void sfp_glVertexAttrib3f(GLuint i, GLfloat v0, GLfloat v1, GLfloat v2) { glVertexAttrib3f(i, v0, v1, v2); }
static SFP void sfp_glVertexAttrib4f(GLuint i, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) { glVertexAttrib4f(i, v0, v1, v2, v3); }

void *egl_shim_get_proc_address(const char *procname) {
    if (!procname) return NULL;
    if (strcmp(procname, "glClearColor") == 0) return (void *)sfp_glClearColor;
    if (strcmp(procname, "glClearDepthf") == 0) return (void *)sfp_glClearDepthf;
    if (strcmp(procname, "glDepthRangef") == 0) return (void *)sfp_glDepthRangef;
    if (strcmp(procname, "glBlendColor") == 0) return (void *)sfp_glBlendColor;
    if (strcmp(procname, "glLineWidth") == 0) return (void *)sfp_glLineWidth;
    if (strcmp(procname, "glPolygonOffset") == 0) return (void *)sfp_glPolygonOffset;
    if (strcmp(procname, "glSampleCoverage") == 0) return (void *)sfp_glSampleCoverage;
    if (strcmp(procname, "glTexParameterf") == 0) return (void *)sfp_glTexParameterf;
    if (strcmp(procname, "glSamplerParameterf") == 0) return (void *)sfp_glSamplerParameterf;
    if (strcmp(procname, "glUniform1f") == 0) return (void *)sfp_glUniform1f;
    if (strcmp(procname, "glUniform2f") == 0) return (void *)sfp_glUniform2f;
    if (strcmp(procname, "glUniform3f") == 0) return (void *)sfp_glUniform3f;
    if (strcmp(procname, "glUniform4f") == 0) return (void *)sfp_glUniform4f;
    if (strcmp(procname, "glVertexAttrib1f") == 0) return (void *)sfp_glVertexAttrib1f;
    if (strcmp(procname, "glVertexAttrib2f") == 0) return (void *)sfp_glVertexAttrib2f;
    if (strcmp(procname, "glVertexAttrib3f") == 0) return (void *)sfp_glVertexAttrib3f;
    if (strcmp(procname, "glVertexAttrib4f") == 0) return (void *)sfp_glVertexAttrib4f;
    if (strcmp(procname, "glShaderSource") == 0) return (void *)gl_shim_ShaderSource;
    if (strcmp(procname, "glCompileShader") == 0) return (void *)gl_shim_CompileShader;
    if (strcmp(procname, "glLinkProgram") == 0) return (void *)gl_shim_LinkProgram;
    if (strcmp(procname, "glDrawElements") == 0) return (void *)gl_shim_DrawElements;
    if (strcmp(procname, "glDrawArrays") == 0) return (void *)gl_shim_DrawArrays;
    if (strcmp(procname, "glGetString") == 0) return (void *)gl_shim_GetString;
    if (strcmp(procname, "glGetStringi") == 0) return (void *)gl_shim_GetStringi;
    if (strcmp(procname, "glGetIntegerv") == 0) return (void *)gl_shim_GetIntegerv;
    if (strcmp(procname, "glDrawBuffers") == 0) return (void *)gl_shim_DrawBuffers;
    if (strcmp(procname, "glInvalidateFramebuffer") == 0) return (void *)gl_shim_InvalidateFramebuffer;
    if (strcmp(procname, "glDiscardFramebufferEXT") == 0) return (void *)gl_shim_DiscardFramebufferEXT;
    if (strcmp(procname, "glTexStorage2D") == 0) return (void *)gl_shim_TexStorage2D;
    if (strcmp(procname, "glTexImage3D") == 0) return (void *)gl_shim_TexImage3D;
    if (strcmp(procname, "glTexSubImage3D") == 0) return (void *)gl_shim_TexSubImage3D;
    if (strcmp(procname, "glRenderbufferStorageMultisample") == 0) return (void *)gl_shim_RenderbufferStorageMultisample;
    if (strcmp(procname, "glFenceSync") == 0) return (void *)gl_shim_FenceSync;
    if (strcmp(procname, "glDeleteSync") == 0) return (void *)gl_shim_DeleteSync;
    if (strcmp(procname, "glClientWaitSync") == 0) return (void *)gl_shim_ClientWaitSync;
    if (strcmp(procname, "glWaitSync") == 0) return (void *)gl_shim_WaitSync;
    if (strcmp(procname, "glReadBuffer") == 0) return (void *)gl_shim_ReadBuffer;
    if (strcmp(procname, "glVertexAttribDivisor") == 0) return (void *)gl_shim_VertexAttribDivisor;
    if (strcmp(procname, "glVertexAttribIPointer") == 0) return (void *)gl_shim_VertexAttribIPointer;
    if (strcmp(procname, "glProgramBinary") == 0 || strcmp(procname, "glProgramBinaryOES") == 0) return (void *)gl_shim_ProgramBinary;
    if (strcmp(procname, "glGetProgramBinary") == 0 || strcmp(procname, "glGetProgramBinaryOES") == 0) return (void *)gl_shim_GetProgramBinary;
    if (strcmp(procname, "glProgramParameteri") == 0) return (void *)gl_shim_ProgramParameteri;
    if (strcmp(procname, "glGetShaderPrecisionFormat") == 0) return (void *)gl_shim_GetShaderPrecisionFormat;
    if (strcmp(procname, "glDetachShader") == 0) return (void *)gl_shim_DetachShader;
    if (strcmp(procname, "glValidateProgram") == 0) return (void *)gl_shim_ValidateProgram;
    if (strcmp(procname, "glGetActiveUniformBlockiv") == 0) return (void *)gl_shim_GetActiveUniformBlockiv;
    if (strcmp(procname, "glGetActiveUniformBlockName") == 0) return (void *)gl_shim_GetActiveUniformBlockName;
    if (strcmp(procname, "glGetActiveUniformsiv") == 0) return (void *)gl_shim_GetActiveUniformsiv;
    if (strcmp(procname, "glGetUniformIndices") == 0) return (void *)gl_shim_GetUniformIndices;
    if (strcmp(procname, "glGetUniformiv") == 0) return (void *)gl_shim_GetUniformiv;
    if (strcmp(procname, "glGetIntegeri_v") == 0) return (void *)gl_shim_GetIntegeri_v;
    if (strcmp(procname, "glGetInternalformativ") == 0) return (void *)gl_shim_GetInternalformativ;
    if (strcmp(procname, "glGetRenderbufferParameteriv") == 0) return (void *)gl_shim_GetRenderbufferParameteriv;
    if (strcmp(procname, "glGetTexParameteriv") == 0 || strcmp(procname, "glGetTextureParameteriv") == 0) return (void *)gl_shim_GetTexParameteriv;
    if (strcmp(procname, "glUniform1uiv") == 0) return (void *)gl_shim_Uniform1uiv;
    if (strcmp(procname, "glUniform2uiv") == 0) return (void *)gl_shim_Uniform2uiv;
    if (strcmp(procname, "glUniform3uiv") == 0) return (void *)gl_shim_Uniform3uiv;
    if (strcmp(procname, "glUniform4uiv") == 0) return (void *)gl_shim_Uniform4uiv;
    if (strcmp(procname, "glCompressedTexSubImage2D") == 0) return (void *)gl_shim_CompressedTexSubImage2D;
    if (strcmp(procname, "glCompressedTexSubImage3D") == 0) return (void *)gl_shim_CompressedTexSubImage3D;
    if (strcmp(procname, "glCopyBufferSubData") == 0) return (void *)gl_shim_CopyBufferSubData;
    if (strcmp(procname, "glFramebufferTextureLayer") == 0 || strcmp(procname, "glFramebufferTexture3D") == 0) return (void *)gl_shim_FramebufferTextureLayer;
    if (strcmp(procname, "glTexStorage3D") == 0 || strcmp(procname, "glTexStorage3DEXT") == 0) return (void *)gl_shim_TexStorage3D;
    if (strcmp(procname, "glTexStorage2DEXT") == 0) return (void *)gl_shim_TexStorage2D;
    if (strcmp(procname, "glTexImage3DOES") == 0) return (void *)gl_shim_TexImage3D;
    if (strcmp(procname, "glTexSubImage3DOES") == 0) return (void *)gl_shim_TexSubImage3D;
    if (strcmp(procname, "glBindVertexArrayOES") == 0) return (void *)glBindVertexArray;
    if (strcmp(procname, "glGenVertexArraysOES") == 0) return (void *)glGenVertexArrays;
    if (strcmp(procname, "glDeleteVertexArraysOES") == 0) return (void *)glDeleteVertexArrays;
    if (strcmp(procname, "glIsVertexArray") == 0) return (void *)gl_shim_IsVertexArray;
    if (strcmp(procname, "glDrawBuffersEXT") == 0 || strcmp(procname, "glDrawBuffersNV") == 0) return (void *)gl_shim_DrawBuffers;
    if (strcmp(procname, "glReadBufferNV") == 0) return (void *)gl_shim_ReadBuffer;
    if (strcmp(procname, "glBlitFramebufferNV") == 0) return (void *)glBlitFramebuffer;
    if (strcmp(procname, "glMapBufferOES") == 0) return (void *)glMapBuffer;
    if (strcmp(procname, "glMapBufferRangeEXT") == 0) return (void *)glMapBufferRange;
    if (strcmp(procname, "glFlushMappedBufferRangeEXT") == 0) return (void *)glFlushMappedBufferRange;
    if (strcmp(procname, "glUnmapBufferOES") == 0 || strcmp(procname, "glUnmapBufferEXT") == 0) return (void *)glUnmapBuffer;
    if (strcmp(procname, "glRenderbufferStorageMultisampleEXT") == 0 ||
        strcmp(procname, "glRenderbufferStorageMultisampleIMG") == 0 ||
        strcmp(procname, "glRenderbufferStorageMultisampleNV") == 0 ||
        strcmp(procname, "glRenderbufferStorageMultisampleAPPLE") == 0) return (void *)gl_shim_RenderbufferStorageMultisample;
    if (strcmp(procname, "glGenTransformFeedbacks") == 0) return (void *)gl_shim_GenDummy;
    if (strcmp(procname, "glDeleteTransformFeedbacks") == 0 ||
        strcmp(procname, "glBindTransformFeedback") == 0 ||
        strcmp(procname, "glBeginTransformFeedback") == 0 ||
        strcmp(procname, "glEndTransformFeedback") == 0 ||
        strcmp(procname, "glTransformFeedbackVaryings") == 0) return (void *)gl_shim_nop_void;
    void *p = vglGetProcAddress(procname);
    if (!p) {
        LOGW("[EGL] UNRESOLVED glProc(\"%s\") -> NULL", procname);
    }
    return p;
}

EGLDisplay egl_shim_GetDisplay(void *display_id) {
    (void)display_id;
    LOGI("[EGL] eglGetDisplay(%p)", display_id);
    return (EGLDisplay)0x5050;
}

EGLBoolean egl_shim_Initialize(EGLDisplay dpy, EGLint *major, EGLint *minor) {
    (void)dpy;
    LOGI("[EGL] eglInitialize(%p)", dpy);
    egl_shim_ensure_vgl_init();
    if (major) *major = 1;
    if (minor) *minor = 4;
    return EGL_TRUE;
}

EGLBoolean egl_shim_Terminate(EGLDisplay dpy) { (void)dpy; return EGL_TRUE; }

const char *egl_shim_QueryString(EGLDisplay dpy, EGLint name) {
    (void)dpy;
    switch (name) {
        case EGL_VENDOR: return "vitaGL";
        case EGL_VERSION: return "1.4 vitaGL";
        case EGL_EXTENSIONS: return "EGL_KHR_create_context EGL_KHR_image_base EGL_KHR_gl_texture_2D_image";
        case EGL_CLIENT_APIS: return "OpenGL_ES";
        default: return "";
    }
}

EGLBoolean egl_shim_ChooseConfig(EGLDisplay dpy, const EGLint *attrib_list, EGLConfig *configs,
                                 EGLint config_size, EGLint *num_config) {
    (void)dpy; (void)attrib_list;
    if (configs && config_size > 0) configs[0] = (EGLConfig)0x5353;
    if (num_config) *num_config = 1;
    return EGL_TRUE;
}

EGLBoolean egl_shim_GetConfigAttrib(EGLDisplay dpy, EGLConfig config, EGLint attribute, EGLint *value) {
    (void)dpy; (void)config;
    if (!value) return EGL_FALSE;
    switch (attribute) {
        case EGL_RED_SIZE:
        case EGL_GREEN_SIZE:
        case EGL_BLUE_SIZE:
        case EGL_ALPHA_SIZE:
        case EGL_STENCIL_SIZE:
            *value = 8; break;
        case EGL_BUFFER_SIZE:
            *value = 32; break;
        case EGL_DEPTH_SIZE:
            *value = 24; break;
        case EGL_SURFACE_TYPE:
            *value = EGL_WINDOW_BIT | 0x0001; break; // | EGL_PBUFFER_BIT
        case EGL_RENDERABLE_TYPE:
            *value = EGL_OPENGL_ES2_BIT | 0x0040; // | EGL_OPENGL_ES3_BIT_KHR
            break;
        case EGL_CONFIG_ID:
            *value = 1; break;
        case EGL_CONFIG_CAVEAT:
            *value = EGL_NONE; break;
        case EGL_COLOR_BUFFER_TYPE:
            *value = EGL_RGB_BUFFER; break;
        case EGL_NATIVE_VISUAL_ID:
            *value = 1; break;
        default:
            *value = 0; break;
    }
    return EGL_TRUE;
}

EGLSurface egl_shim_CreateWindowSurface(EGLDisplay dpy, EGLConfig config, void *win, const EGLint *attrib_list) {
    (void)dpy; (void)config; (void)win; (void)attrib_list;
    LOGI("[EGL] eglCreateWindowSurface(win=%p)", win);
    egl_shim_ensure_vgl_init();
    g_cur_surf = (EGLSurface)0x5252;
    return g_cur_surf;
}

EGLSurface egl_shim_CreatePbufferSurface(EGLDisplay dpy, EGLConfig config, const EGLint *attrib_list) {
    (void)dpy; (void)config; (void)attrib_list;
    return (EGLSurface)0x5253;
}

EGLBoolean egl_shim_DestroySurface(EGLDisplay dpy, EGLSurface surface) { (void)dpy; (void)surface; return EGL_TRUE; }

EGLBoolean egl_shim_QuerySurface(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint *value) {
    (void)dpy; (void)surface;
    if (!value) return EGL_FALSE;
    switch (attribute) {
        case EGL_WIDTH: *value = 960; break;
        case EGL_HEIGHT: *value = 544; break;
        case EGL_CONFIG_ID: *value = 1; break;
        case EGL_RENDER_BUFFER: *value = EGL_BACK_BUFFER; break;
        default: *value = 0; break;
    }
    return EGL_TRUE;
}

EGLContext egl_shim_CreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context, const EGLint *attrib_list) {
    (void)dpy; (void)config; (void)share_context; (void)attrib_list;
    LOGI("[EGL] eglCreateContext(share=%p)", share_context);
    egl_shim_ensure_vgl_init();
    g_cur_ctx = (EGLContext)0x5151;
    return g_cur_ctx;
}

EGLBoolean egl_shim_DestroyContext(EGLDisplay dpy, EGLContext ctx) { (void)dpy; (void)ctx; return EGL_TRUE; }

EGLBoolean egl_shim_MakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    (void)dpy; (void)read;
    g_cur_surf = draw;
    g_cur_ctx = ctx;
    return EGL_TRUE;
}

EGLContext egl_shim_GetCurrentContext(void) { return g_cur_ctx; }
EGLSurface egl_shim_GetCurrentSurface(EGLint readdraw) { (void)readdraw; return g_cur_surf; }
EGLBoolean egl_shim_SwapInterval(EGLDisplay dpy, EGLint interval) {
    (void)dpy;
    vglWaitVblankStart(interval > 0 ? GL_TRUE : GL_FALSE);
    return EGL_TRUE;
}
EGLBoolean egl_shim_SwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    (void)dpy; (void)surface;
    uint32_t idx = ++g_swap_cnt;
    if (idx <= 3 || (idx % 60) == 0) {
        LOGI("[EGL] eglSwapBuffers #%u (shaders=%u, progs=%u, draws=%u)",
             idx, g_shader_cmp_cnt, g_prog_link_cnt, g_draw_cnt);
    }
    vglSwapBuffers(GL_FALSE);
    return EGL_TRUE;
}
EGLint egl_shim_GetError(void) { return EGL_SUCCESS; }
