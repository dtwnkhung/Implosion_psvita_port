#include "reimpl/glsl3_to_100.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_init(StrBuf *sb, size_t init_cap) {
    sb->cap = init_cap > 256 ? init_cap : 256;
    sb->data = (char *)malloc(sb->cap);
    sb->len = 0;
    if (sb->data) sb->data[0] = '\0';
}

static void sb_reserve(StrBuf *sb, size_t extra) {
    if (!sb->data) return;
    if (sb->len + extra + 1 <= sb->cap) return;
    size_t ncap = sb->cap * 2;
    while (ncap < sb->len + extra + 1) ncap *= 2;
    char *nd = (char *)realloc(sb->data, ncap);
    if (!nd) return;
    sb->data = nd;
    sb->cap = ncap;
}

static void sb_append_n(StrBuf *sb, const char *s, size_t n) {
    if (!s || n == 0) return;
    sb_reserve(sb, n);
    if (!sb->data) return;
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_append(StrBuf *sb, const char *s) {
    if (s) sb_append_n(sb, s, strlen(s));
}

static void sb_append_ch(StrBuf *sb, char c) {
    sb_reserve(sb, 1);
    if (!sb->data) return;
    sb->data[sb->len++] = c;
    sb->data[sb->len] = '\0';
}

static int is_ident_ch(char c) {
    return isalnum((unsigned char)c) || c == '_';
}

#define MAX_SAMPLERS 32
typedef struct {
    char cube_names[MAX_SAMPLERS][64];
    int num_cubes;
    char shadow_names[MAX_SAMPLERS][64];
    int num_shadows;
} SamplerInfo;

static void collect_samplers(const char *src, SamplerInfo *info) {
    info->num_cubes = 0;
    info->num_shadows = 0;
    const char *p = src;
    while ((p = strstr(p, "samplerCube")) != NULL) {
        if (p > src && is_ident_ch(p[-1])) { p += 11; continue; }
        p += 11;
        if (is_ident_ch(*p)) continue;
        while (*p && isspace((unsigned char)*p)) p++;
        const char *start = p;
        while (*p && is_ident_ch(*p)) p++;
        size_t n = (size_t)(p - start);
        if (n > 0 && n < 64 && info->num_cubes < MAX_SAMPLERS) {
            memcpy(info->cube_names[info->num_cubes], start, n);
            info->cube_names[info->num_cubes][n] = '\0';
            info->num_cubes++;
        }
    }
    p = src;
    while ((p = strstr(p, "sampler2DShadow")) != NULL) {
        if (p > src && is_ident_ch(p[-1])) { p += 15; continue; }
        p += 15;
        if (is_ident_ch(*p)) continue;
        while (*p && isspace((unsigned char)*p)) p++;
        const char *start = p;
        while (*p && is_ident_ch(*p)) p++;
        size_t n = (size_t)(p - start);
        if (n > 0 && n < 64 && info->num_shadows < MAX_SAMPLERS) {
            memcpy(info->shadow_names[info->num_shadows], start, n);
            info->shadow_names[info->num_shadows][n] = '\0';
            info->num_shadows++;
        }
    }
}

static int is_cube_sampler(const SamplerInfo *info, const char *name, size_t len) {
    for (int i = 0; i < info->num_cubes; i++) {
        if (strlen(info->cube_names[i]) == len && memcmp(info->cube_names[i], name, len) == 0) {
            return 1;
        }
    }
    return 0;
}

static int is_shadow_sampler(const SamplerInfo *info, const char *name, size_t len) {
    for (int i = 0; i < info->num_shadows; i++) {
        if (strlen(info->shadow_names[i]) == len && memcmp(info->shadow_names[i], name, len) == 0) {
            return 1;
        }
    }
    return 0;
}

// Extract the declared variable identifier before ';' (or '[' / '=')
static int extract_decl_name(const char *line, size_t len, char *out, size_t out_sz) {
    size_t end = len;
    while (end > 0 && (line[end - 1] == '\r' || line[end - 1] == '\n' ||
                       isspace((unsigned char)line[end - 1]) || line[end - 1] == ';')) {
        end--;
    }
    // Strip trailing array brackets [N]
    if (end > 0 && line[end - 1] == ']') {
        while (end > 0 && line[end - 1] != '[') end--;
        if (end > 0) end--;
        while (end > 0 && isspace((unsigned char)line[end - 1])) end--;
    }
    size_t start = end;
    while (start > 0 && is_ident_ch(line[start - 1])) start--;
    size_t n = end - start;
    if (n == 0 || n >= out_sz) return 0;
    memcpy(out, line + start, n);
    out[n] = '\0';
    return 1;
}

static const char *skip_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    return p;
}

static int starts_kw(const char *p, const char *end, const char *kw) {
    size_t kl = strlen(kw);
    if ((size_t)(end - p) < kl) return 0;
    if (memcmp(p, kw, kl) != 0) return 0;
    if ((size_t)(end - p) > kl && is_ident_ch(p[kl])) return 0;
    return 1;
}

// Rewrite GLES3 texture*() calls within a line
static void emit_rewritten_expr(StrBuf *sb, const char *p, const char *end, const SamplerInfo *si) {
    while (p < end) {
        if (is_ident_ch(*p)) {
            // Check boundary before identifier
            const char *id_start = p;
            while (p < end && is_ident_ch(*p)) p++;
            size_t id_len = (size_t)(p - id_start);

            // Replace sampler2DShadow type with sampler2D for GLSL ES 1.00 / Cg
            if (id_len == 15 && memcmp(id_start, "sampler2DShadow", 15) == 0) {
                sb_append(sb, "sampler2D");
                continue;
            }

            // Check if followed by optional whitespace + '('
            const char *q = skip_ws(p, end);
            if (q < end && *q == '(' &&
                ((id_len == 7 && memcmp(id_start, "texture", 7) == 0) ||
                 (id_len == 10 && memcmp(id_start, "textureLod", 10) == 0) ||
                 (id_len == 11 && memcmp(id_start, "textureProj", 11) == 0))) {
                // Peek first argument identifier to detect samplerCube / sampler2DShadow
                const char *arg = skip_ws(q + 1, end);
                const char *arg_end = arg;
                while (arg_end < end && is_ident_ch(*arg_end)) arg_end++;
                int cube = is_cube_sampler(si, arg, (size_t)(arg_end - arg));
                int shadow = is_shadow_sampler(si, arg, (size_t)(arg_end - arg));
                if (shadow) {
                    // Replace entire shadow lookup call `texture*(shadowSamp, ...)` with `1.0`
                    // (vitaGL FBOs do not support depth-texture attachments for shadow maps).
                    const char *r = q + 1;
                    int depth = 1;
                    while (r < end && depth > 0) {
                        if (*r == '(') depth++;
                        else if (*r == ')') depth--;
                        r++;
                    }
                    sb_append(sb, "1.0");
                    p = r;
                    continue;
                } else if (id_len == 7) {
                    sb_append(sb, cube ? "textureCube" : "texture2D");
                } else if (id_len == 10) {
                    sb_append(sb, cube ? "textureCubeLod" : "texture2DLod");
                } else {
                    sb_append(sb, "texture2DProj");
                }
                continue;
            }
            sb_append_n(sb, id_start, id_len);
            continue;
        }
        sb_append_ch(sb, *p++);
    }
}

char *glsl3_to_100_translate(const char *src, GLenum shader_type) {
    if (!src) return NULL;
    // Only translate if #version 300 es is present
    if (strstr(src, "#version 300") == NULL && strstr(src, "#version 310") == NULL) {
        return NULL;
    }

    SamplerInfo si;
    collect_samplers(src, &si);

    size_t slen = strlen(src);
    StrBuf sb;
    sb_init(&sb, slen + 512);

    // Optional GLES3 built-in helper macros if referenced
    if (strstr(src, "roundEven(") != NULL) {
        sb_append(&sb, "#define roundEven(x) floor((x) + 0.5)\n");
    }
    if (strstr(src, "trunc(") != NULL) {
        sb_append(&sb, "#define trunc(x) (sign(x) * floor(abs(x)))\n");
    }
    if (strstr(src, "textureGrad(") != NULL) {
        sb_append(&sb, "#define textureGrad(s, uv, ddx, ddy) texture2D((s), (uv))\n");
    }

    int brace_depth = 0;
    int frag_out_bound = 0;
    int in_ubo_block = 0;

    const char *cur = src;
    while (*cur) {
        const char *nl = strchr(cur, '\n');
        const char *line_end = nl ? (nl + 1) : (cur + strlen(cur));
        const char *trim_end = line_end;
        while (trim_end > cur && (trim_end[-1] == '\n' || trim_end[-1] == '\r')) trim_end--;

        const char *p = skip_ws(cur, trim_end);

        // Compute brace delta for this line (to track top-level vs function body)
        int line_depth_before = brace_depth;
        for (const char *c = p; c < trim_end; c++) {
            if (*c == '{') brace_depth++;
            else if (*c == '}') brace_depth--;
        }

        // 1. Strip #version directive
        if (starts_kw(p, trim_end, "#version")) {
            sb_append(&sb, "// stripped #version 300 es\n");
            cur = line_end;
            continue;
        }

        // 2. Unity internal blit shader #define macros
        if (p < trim_end && *p == '#') {
            if (strstr(p, "ATTRIBUTE_IN in") && strstr(p, "ATTRIBUTE_IN in") < trim_end) {
                sb_append(&sb, "#define ATTRIBUTE_IN attribute\n");
                cur = line_end; continue;
            }
            if (strstr(p, "VARYING_IN in") && strstr(p, "VARYING_IN in") < trim_end) {
                sb_append(&sb, "#define VARYING_IN varying\n");
                cur = line_end; continue;
            }
            if (strstr(p, "VARYING_OUT out") && strstr(p, "VARYING_OUT out") < trim_end) {
                sb_append(&sb, "#define VARYING_OUT varying\n");
                cur = line_end; continue;
            }
            if (strstr(p, "DECLARE_FRAG_COLOR out") && strstr(p, "DECLARE_FRAG_COLOR out") < trim_end) {
                sb_append(&sb, "#define DECLARE_FRAG_COLOR\n");
                cur = line_end; continue;
            }
            if (strstr(p, "FRAG_COLOR fragColor") && strstr(p, "FRAG_COLOR fragColor") < trim_end) {
                sb_append(&sb, "#define FRAG_COLOR gl_FragColor\n");
                cur = line_end; continue;
            }
            if (strstr(p, "SAMPLE_TEXTURE_2D texture") && strstr(p, "SAMPLE_TEXTURE_2D texture") < trim_end) {
                sb_append(&sb, "#define SAMPLE_TEXTURE_2D texture2D\n");
                cur = line_end; continue;
            }
            sb_append_n(&sb, cur, (size_t)(line_end - cur));
            cur = line_end;
            continue;
        }

        // 3. Top-level declarations (brace_depth == 0 before line)
        if (line_depth_before == 0 && !in_ubo_block) {
            const char *q = p;
            int has_layout = 0;
            int layout_loc = -1;
            int is_std140 = 0;

            if (starts_kw(q, trim_end, "layout")) {
                const char *lp = strchr(q, '(');
                const char *rp = lp ? strchr(lp, ')') : NULL;
                if (lp && rp && rp < trim_end) {
                    has_layout = 1;
                    const char *locp = strstr(lp, "location");
                    if (locp && locp < rp) {
                        const char *eq = strchr(locp, '=');
                        if (eq && eq < rp) layout_loc = atoi(eq + 1);
                    }
                    const char *s140 = strstr(lp, "std140");
                    if (s140 && s140 < rp) is_std140 = 1;
                    q = skip_ws(rp + 1, trim_end);
                }
            }

            // Strip interpolation qualifiers
            while (starts_kw(q, trim_end, "flat") || starts_kw(q, trim_end, "centroid") ||
                   starts_kw(q, trim_end, "smooth") || starts_kw(q, trim_end, "noperspective")) {
                while (q < trim_end && is_ident_ch(*q)) q++;
                q = skip_ws(q, trim_end);
            }

            // Handle UBO block: layout(std140) uniform BlockName { ... };
            if (is_std140 && starts_kw(q, trim_end, "uniform")) {
                // Convert UBO members into plain global uniforms for GLSL 100 / vitaGL
                in_ubo_block = 1;
                sb_append(&sb, "// flattened UBO block\n");
                cur = line_end;
                continue;
            }

            // Top-level 'in ...'
            if (starts_kw(q, trim_end, "in")) {
                q = skip_ws(q + 2, trim_end);
                if (shader_type == GL_VERTEX_SHADER) {
                    sb_append(&sb, "attribute ");
                } else {
                    sb_append(&sb, "varying ");
                }
                sb_append_n(&sb, q, (size_t)(trim_end - q));
                sb_append_ch(&sb, '\n');
                cur = line_end;
                continue;
            }

            // Top-level 'out ...'
            if (starts_kw(q, trim_end, "out")) {
                q = skip_ws(q + 3, trim_end);
                if (shader_type == GL_VERTEX_SHADER) {
                    sb_append(&sb, "varying ");
                    sb_append_n(&sb, q, (size_t)(trim_end - q));
                    sb_append_ch(&sb, '\n');
                } else {
                    char out_name[64];
                    if (extract_decl_name(q, (size_t)(trim_end - q), out_name, sizeof(out_name))) {
                        if ((has_layout && layout_loc == 0) || (!has_layout && !frag_out_bound)) {
                            frag_out_bound = 1;
                            sb_append(&sb, "#define ");
                            sb_append(&sb, out_name);
                            sb_append(&sb, " gl_FragColor\n");
                        } else {
                            // Secondary MRT output -> dummy global variable
                            sb_append_n(&sb, q, (size_t)(trim_end - q));
                            sb_append_ch(&sb, '\n');
                        }
                    }
                }
                cur = line_end;
                continue;
            }

            if (has_layout) {
                emit_rewritten_expr(&sb, q, trim_end, &si);
                sb_append_ch(&sb, '\n');
                cur = line_end;
                continue;
            }
        } else if (in_ubo_block) {
            if (p < trim_end && *p == '}') {
                in_ubo_block = 0;
                sb_append(&sb, "// end UBO block\n");
            } else if (p < trim_end && *p != '{') {
                sb_append(&sb, "uniform ");
                sb_append_n(&sb, p, (size_t)(trim_end - p));
                sb_append_ch(&sb, '\n');
            }
            cur = line_end;
            continue;
        }

        // 4. General line (function body or plain declaration): rewrite texture*() calls
        emit_rewritten_expr(&sb, cur, trim_end, &si);
        sb_append_ch(&sb, '\n');
        cur = line_end;
    }

    return sb.data;
}
