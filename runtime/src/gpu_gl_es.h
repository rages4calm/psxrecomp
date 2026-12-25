/* gpu_gl_es.h: the OpenGL renderer on OpenGL ES 3.0 (PSX_GL_ES; docs/ANDROID.md).
 *
 * gpu_gl_renderer.c is written for desktop OpenGL 3.3. ES 3 has nearly all of
 * it. This header, included by that file alone, supplies the rest, so there is
 * one renderer and the desktop build does not change:
 *
 *   - every entry point is loaded at run time (no GL library is linked);
 *   - BGRA uploads and readbacks, RGB and 16-bit integer readbacks, and
 *     copies out of a window without alpha, none of which ES guarantees;
 *   - "#version 330" shaders become "#version 300 es" ones (es_shader_prefix).
 *
 * Two things a device may lack change what the renderer does:
 * es_has_dual_source() and es_has_float_target(). An extension whose shaders
 * the driver advertises and then refuses is dropped (es_drop_extension). */
#ifndef PSX_GPU_GL_ES_H
#define PSX_GPU_GL_ES_H

#ifndef APIENTRY
#define APIENTRY
#endif

#define ES_ENTRY_POINTS(X) \
    X(void, BindTexture, (GLenum, GLuint)) \
    X(void, Clear, (GLbitfield)) \
    X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, ClearDepthf, (GLfloat)) \
    X(void, ClearStencil, (GLint)) \
    X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
    X(void, CopyTexImage2D, (GLenum, GLint, GLenum, GLint, GLint, GLsizei, GLsizei, GLint)) \
    X(void, CopyTexSubImage2D, (GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei)) \
    X(void, DeleteTextures, (GLsizei, const GLuint *)) \
    X(void, DepthFunc, (GLenum)) \
    X(void, DepthMask, (GLboolean)) \
    X(void, Disable, (GLenum)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei)) \
    X(void, Enable, (GLenum)) \
    X(void, Finish, (void)) \
    X(void, Flush, (void)) \
    X(void, GenTextures, (GLsizei, GLuint *)) \
    X(void, GetBooleanv, (GLenum, GLboolean *)) \
    X(GLenum, GetError, (void)) \
    X(void, GetFloatv, (GLenum, GLfloat *)) \
    X(void, GetIntegerv, (GLenum, GLint *)) \
    X(const GLubyte *, GetString, (GLenum)) \
    X(void, GetTexParameteriv, (GLenum, GLenum, GLint *)) \
    X(GLboolean, IsEnabled, (GLenum)) \
    X(void, LineWidth, (GLfloat)) \
    X(void, PixelStorei, (GLenum, GLint)) \
    X(void, ReadBuffer, (GLenum)) \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) \
    X(void, Scissor, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, StencilFunc, (GLenum, GLint, GLuint)) \
    X(void, StencilMask, (GLuint)) \
    X(void, StencilOp, (GLenum, GLenum, GLenum)) \
    X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, TexParameterf, (GLenum, GLenum, GLfloat)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint)) \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) \
    /* used by the shims below */ \
    X(void, BindFramebuffer, (GLenum, GLuint)) \
    X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
    X(void, DeleteFramebuffers, (GLsizei, const GLuint *)) \
    X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(void, GenFramebuffers, (GLsizei, GLuint *)) \
    X(void, GetBufferParameteriv, (GLenum, GLenum, GLint *)) \
    X(void *, MapBufferRange, (GLenum, ptrdiff_t, ptrdiff_t, GLbitfield))

#define ES_DECLARE(ret, name, args) static ret (APIENTRY *es_##name) args;
ES_ENTRY_POINTS(ES_DECLARE)
#undef ES_DECLARE

static int s_es_dual_source, s_es_float_target, s_es_srgb_control, s_es_read_u16, s_es_linear;

static int es_has_dual_source(void) { return s_es_dual_source; }
static int es_has_float_target(void) { return s_es_float_target; }

/* Load everything for the context that is current. NULL, or why it is not a
 * usable ES 3.0. */
static const char *es_load(void) {
    static char why[64];
    const char *missing = NULL;
    GLint major = 0, minor = 0;
#define ES_LOAD(ret, name, args) \
    es_##name = (void *)SDL_GL_GetProcAddress("gl" #name); if (!es_##name && !missing) missing = "gl" #name;
    ES_ENTRY_POINTS(ES_LOAD)
#undef ES_LOAD
    if (missing) { snprintf(why, sizeof why, "%s is missing", missing); return why; }
    es_GetIntegerv(0x821B /* MAJOR_VERSION */, &major);
    es_GetIntegerv(0x821C /* MINOR_VERSION */, &minor);
    if (major < 3) return "OpenGL ES 3.0 is not available";
    s_es_dual_source = SDL_GL_ExtensionSupported("GL_EXT_blend_func_extended") ? 1 : 0;
    s_es_float_target = major * 10 + minor >= 32 ||
                        SDL_GL_ExtensionSupported("GL_EXT_color_buffer_float") ? 1 : 0;
    s_es_linear = SDL_GL_ExtensionSupported("GL_NV_shader_noperspective_interpolation") ? 1 : 0;
    s_es_srgb_control = SDL_GL_ExtensionSupported("GL_EXT_sRGB_write_control") ? 1 : 0;
    s_es_read_u16 = -1;
    {   /* Test the path of plainer devices on one that has these. */
        const char *e = getenv("PSX_GL_ES_PLAIN");
        if (e && *e && *e != '0') s_es_dual_source = s_es_linear = s_es_float_target = s_es_read_u16 = 0;
    }
    return NULL;
}

/* The driver refused a shader: leave out one optional extension and try
 * again. 0: none was in use. */
static int es_drop_extension(void) {
    if (s_es_dual_source) { s_es_dual_source = 0; return 1; }
    if (s_es_linear) { s_es_linear = 0; return 1; }
    return 0;
}

#define ES_FRAMEBUFFER_SRGB 0x8DB9
#define ES_READ_FB          0x8CA8
#define ES_DRAW_FB          0x8CA9
#define ES_COLOR0           0x8CE0

/* ES writes linear unless the extension adds the switch. */
static inline void es_enable(GLenum cap) {
    if (cap != ES_FRAMEBUFFER_SRGB || s_es_srgb_control) es_Enable(cap);
}
static inline void es_disable(GLenum cap) {
    if (cap != ES_FRAMEBUFFER_SRGB || s_es_srgb_control) es_Disable(cap);
}
static inline GLboolean es_is_enabled(GLenum cap) {
    return cap != ES_FRAMEBUFFER_SRGB || s_es_srgb_control ? es_IsEnabled(cap) : GL_FALSE;
}

/* BGRA texels are uploaded as RGBA and the texture swaps red and blue when it
 * is sampled. Such a texture is only ever sampled, never drawn to or copied. */
static void es_swizzle(GLenum target, int bgra) {
    es_TexParameteri(target, 0x8E42 /* TEXTURE_SWIZZLE_R */, bgra ? 0x1905 /* BLUE */ : 0x1903 /* RED */);
    es_TexParameteri(target, 0x8E44 /* TEXTURE_SWIZZLE_B */, bgra ? 0x1903 : 0x1905);
}
static void es_tex_image(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border,
                         GLenum format, GLenum type, const void *px) {
    if (level == 0) es_swizzle(target, format == GL_BGRA);
    if (format == GL_BGRA) format = GL_RGBA;
    if (internal == GL_RGB8 && format == GL_RGBA) internal = GL_RGBA8;
    es_TexImage2D(target, level, internal, w, h, border, format, type, px);
}
static void es_tex_sub_image(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h,
                             GLenum format, GLenum type, const void *px) {
    es_TexSubImage2D(target, level, x, y, w, h, format == GL_BGRA ? GL_RGBA : format, type, px);
}

/* Rows of the caller's buffer as its pixel-pack settings lay them out. */
typedef struct { GLint align, row, skip_rows, skip_px; } EsPack;
static void es_pack_take(EsPack *p) {
    es_GetIntegerv(GL_PACK_ALIGNMENT, &p->align);
    es_GetIntegerv(GL_PACK_ROW_LENGTH, &p->row);
    es_GetIntegerv(GL_PACK_SKIP_ROWS, &p->skip_rows);
    es_GetIntegerv(GL_PACK_SKIP_PIXELS, &p->skip_px);
    es_PixelStorei(GL_PACK_ALIGNMENT, 4);
    es_PixelStorei(GL_PACK_ROW_LENGTH, 0);
    es_PixelStorei(GL_PACK_SKIP_ROWS, 0);
    es_PixelStorei(GL_PACK_SKIP_PIXELS, 0);
}
static void es_pack_put(const EsPack *p) {
    es_PixelStorei(GL_PACK_ALIGNMENT, p->align);
    es_PixelStorei(GL_PACK_ROW_LENGTH, p->row);
    es_PixelStorei(GL_PACK_SKIP_ROWS, p->skip_rows);
    es_PixelStorei(GL_PACK_SKIP_PIXELS, p->skip_px);
}
static uint8_t *es_pack_row(const EsPack *p, void *out, GLsizei w, size_t bpp, GLsizei y) {
    size_t stride = (size_t)(p->row > 0 ? p->row : w) * bpp;
    stride = (stride + (size_t)p->align - 1) & ~((size_t)p->align - 1);
    return (uint8_t *)out + ((size_t)p->skip_rows + (size_t)y) * stride + (size_t)p->skip_px * bpp;
}

/* ES reads back RGBA bytes and 32-bit integer RGBA; anything else is up to
 * the driver. The other layouts the renderer asks for are made here. */
static void es_read_pixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void *out) {
    const int u16 = format == 0x8D94 /* RED_INTEGER */ && type == GL_UNSIGNED_SHORT;
    if (w <= 0 || h <= 0 || (format == GL_RGBA && type == GL_UNSIGNED_BYTE)) {
        es_ReadPixels(x, y, w, h, format, type, out);
        return;
    }
    if (u16) {
        const int first = s_es_read_u16 < 0;
        if (first) {
            GLint f = 0, t = 0;
            es_GetIntegerv(0x8B9B /* IMPLEMENTATION_COLOR_READ_FORMAT */, &f);
            es_GetIntegerv(0x8B9A /* IMPLEMENTATION_COLOR_READ_TYPE */, &t);
            s_es_read_u16 = f == (GLint)format && t == (GLint)type;
            while (es_GetError() != GL_NO_ERROR) {}
        }
        if (s_es_read_u16) {
            es_ReadPixels(x, y, w, h, format, type, out);
            /* Some drivers advertise the format and then refuse it. */
            if (!first || es_GetError() == GL_NO_ERROR) return;
            s_es_read_u16 = 0;
        }
    }
    {
        const size_t texel = u16 ? 16u : 4u;
        uint8_t *tmp = (uint8_t *)malloc((size_t)w * (size_t)h * texel);
        EsPack pack;
        if (!tmp) return;
        es_pack_take(&pack);
        es_ReadPixels(x, y, w, h, u16 ? 0x8D99 /* RGBA_INTEGER */ : GL_RGBA,
                      u16 ? GL_UNSIGNED_INT : GL_UNSIGNED_BYTE, tmp);
        es_pack_put(&pack);
        for (GLsizei row = 0; row < h; ++row) {
            const uint8_t *s = tmp + (size_t)row * (size_t)w * texel;
            uint8_t *d = es_pack_row(&pack, out, w, u16 ? 2u : format == GL_RGB ? 3u : 4u, row);
            if (u16) {
                const uint32_t *from = (const uint32_t *)(const void *)s;
                uint16_t *to = (uint16_t *)(void *)d;
                for (GLsizei i = 0; i < w; ++i) to[i] = (uint16_t)from[i * 4];
            } else if (format == GL_RGB) {
                for (GLsizei i = 0; i < w; ++i, s += 4, d += 3) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; }
            } else {   /* GL_BGRA */
                for (GLsizei i = 0; i < w; ++i, s += 4, d += 4) { d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = s[3]; }
            }
        }
        free(tmp);
    }
}

/* Attach a texture to a framebuffer for one operation. */
static GLuint es_attach(GLenum target, GLuint tex) {
    GLuint fbo = 0;
    es_GenFramebuffers(1, &fbo);
    es_BindFramebuffer(target, fbo);
    es_FramebufferTexture2D(target, ES_COLOR0, GL_TEXTURE_2D, tex, 0);
    return fbo;
}

/* A copy from a window without alpha into an RGBA texture is an error in ES;
 * a blit is not. Copies out of the renderer's own surfaces are plain copies. */
static void es_copy_tex_sub_image(GLenum target, GLint level, GLint dx, GLint dy, GLint x, GLint y,
                                  GLsizei w, GLsizei h) {
    GLint from = 0, draw = 0, tex = 0;
    GLboolean scissor;
    GLuint fbo;
    es_GetIntegerv(0x8CAA /* READ_FRAMEBUFFER_BINDING */, &from);
    if (from != 0) {
        es_CopyTexSubImage2D(target, level, dx, dy, x, y, w, h);
        return;
    }
    es_GetIntegerv(0x8CA6 /* DRAW_FRAMEBUFFER_BINDING */, &draw);
    es_GetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    scissor = es_IsEnabled(GL_SCISSOR_TEST);
    if (scissor) es_Disable(GL_SCISSOR_TEST);
    fbo = es_attach(ES_DRAW_FB, (GLuint)tex);
    es_BlitFramebuffer(x, y, x + w, y + h, dx, dy, dx + w, dy + h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    es_BindFramebuffer(ES_DRAW_FB, (GLuint)draw);
    es_DeleteFramebuffers(1, &fbo);
    if (scissor) es_Enable(GL_SCISSOR_TEST);
}
static void es_copy_tex_image(GLenum target, GLint level, GLenum internal, GLint x, GLint y,
                              GLsizei w, GLsizei h, GLint border) {
    es_tex_image(target, level, (GLint)internal, w, h, border, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    es_copy_tex_sub_image(target, level, 0, 0, x, y, w, h);
}

/* Level 0 of the bound 2D texture, w x h (ES 3.0 cannot say its size). */
static void es_get_tex_image(GLint w, GLint h, GLenum format, GLenum type, void *out) {
    GLint read = 0, tex = 0;
    GLuint fbo;
    es_GetIntegerv(0x8CAA, &read);
    es_GetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    fbo = es_attach(ES_READ_FB, (GLuint)tex);
    es_read_pixels(0, 0, w, h, format, type, out);
    es_BindFramebuffer(ES_READ_FB, (GLuint)read);
    es_DeleteFramebuffers(1, &fbo);
}

/* The whole buffer, for reading: the one use the renderer has. */
static void *APIENTRY es_map_buffer(GLenum target, GLenum access) {
    GLint size = 0;
    (void)access;
    es_GetBufferParameteriv(target, 0x8764 /* BUFFER_SIZE */, &size);
    return size > 0 ? es_MapBufferRange(target, 0, size, 0x0001 /* MAP_READ_BIT */) : NULL;
}

/* What replaces a shader's "#version 330" line: ES has no default precision
 * for these types. PSX_LINEAR_BY_W and PSX_DUAL_SOURCE: see PSX_LINEAR_GLSL
 * and PSX_DUAL_OUT_GLSL in the renderer. Only a shader that uses an extension
 * asks for it. */
static const char *es_shader_prefix(const char *src) {
    static char text[640];
    const int dual = s_es_dual_source && strstr(src, "PSX_DUAL_SOURCE");
    const int linear = s_es_linear && strstr(src, "PSX_LINEAR_BY_W");
    snprintf(text, sizeof text,
             "#version 300 es\n%s%s"
             "precision highp float; precision highp int;\n"
             "precision highp sampler2D; precision highp usampler2D;\n",
             dual ? "#extension GL_EXT_blend_func_extended : require\n"
                                "#define PSX_DUAL_SOURCE 1\n" : "",
             linear ? "#extension GL_NV_shader_noperspective_interpolation : require\n"
                         : "#define PSX_LINEAR_BY_W 1\n");
    return text;
}

/* From here on the renderer's desktop spellings mean the ES ones. */
#define glBindTexture            es_BindTexture
#define glClear                  es_Clear
#define glClearColor             es_ClearColor
#define glClearDepth(d)          es_ClearDepthf((GLfloat)(d))
#define glClearStencil           es_ClearStencil
#define glColorMask              es_ColorMask
#define glCopyTexImage2D         es_copy_tex_image
#define glCopyTexSubImage2D      es_copy_tex_sub_image
#define glDeleteTextures         es_DeleteTextures
#define glDepthFunc              es_DepthFunc
#define glDepthMask              es_DepthMask
#define glDisable                es_disable
#define glDrawArrays             es_DrawArrays
#define glEnable                 es_enable
#define glFinish                 es_Finish
#define glFlush                  es_Flush
#define glGenTextures            es_GenTextures
#define glGetBooleanv            es_GetBooleanv
#define glGetError               es_GetError
#define glGetFloatv              es_GetFloatv
#define glGetIntegerv            es_GetIntegerv
#define glGetString              es_GetString
/* Not in ES 3.0: a use must not reach a desktop library's. */
#define glGetTexImage            es_get_tex_image_needs_a_size
#define glGetTexLevelParameteriv es_needs_3_1
#define glGetTexParameteriv      es_GetTexParameteriv
#define glIsEnabled              es_is_enabled
#define glLineWidth              es_LineWidth
#define glPixelStorei            es_PixelStorei
#define glReadBuffer             es_ReadBuffer
#define glReadPixels             es_read_pixels
#define glScissor                es_Scissor
#define glStencilFunc            es_StencilFunc
#define glStencilMask            es_StencilMask
#define glStencilOp              es_StencilOp
#define glTexImage2D             es_tex_image
#define glTexParameterf          es_TexParameterf
#define glTexParameteri          es_TexParameteri
#define glTexSubImage2D          es_tex_sub_image
#define glViewport               es_Viewport

#endif
