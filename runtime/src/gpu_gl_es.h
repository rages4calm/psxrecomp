/* gpu_gl_es.h: the OpenGL renderer on OpenGL ES 3.0 (PSX_GL_ES; docs/ANDROID.md).
 *
 * gpu_gl_renderer.c is written for desktop OpenGL 3.3. ES 3 has nearly all of
 * it. This header, included by that file alone, supplies the rest, so there is
 * one renderer and the desktop build does not change:
 *
 *   - every entry point is loaded at run time (no GL library is linked);
 *   - BGRA uploads and readbacks, RGB and 16-bit integer readbacks, and
 *     copies out of a window without alpha, none of which ES guarantees;
 *   - "#version 330" shaders become "#version 300 es" ones (ES_SHADER_PREFIX);
 *   - a framebuffer is bound when something uses it, and the drawing is pushed
 *     out where a phone driver is known to need it.
 *
 * Dual-source blending and noperspective are in desktop GL 3.3, but in ES only
 * as extensions. Many phones lack them, and Qualcomm's compiler offers
 * noperspective and then refuses it in a "#version 300 es" shader. The renderer
 * does without both on every device: tex_draw_mixed, PSX_LINEAR_GLSL. One thing
 * a device may lack changes what it does: es_has_float_target(). */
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
    X(GLenum, CheckFramebufferStatus, (GLenum)) \
    X(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) \
    X(void, RenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)) \
    X(void, DeleteRenderbuffers, (GLsizei, const GLuint *)) \
    X(void *, FenceSync, (GLenum, GLbitfield)) \
    X(GLenum, ClientWaitSync, (void *, GLbitfield, uint64_t)) \
    X(void, WaitSync, (void *, GLbitfield, uint64_t)) \
    X(void, DeleteSync, (void *)) \
    X(void, GetBufferParameteriv, (GLenum, GLenum, GLint *)) \
    X(void *, MapBufferRange, (GLenum, ptrdiff_t, ptrdiff_t, GLbitfield))

#define ES_DECLARE(ret, name, args) static ret (APIENTRY *es_##name) args;
ES_ENTRY_POINTS(ES_DECLARE)
#undef ES_DECLARE

static int s_es_float_target, s_es_srgb_control, s_es_read_u16;

static int es_has_float_target(void) { return s_es_float_target; }

#define ES_FB       0x8D40
#define ES_READ_FB  0x8CA8
#define ES_DRAW_FB  0x8CA9
#define ES_COLOR0   0x8CE0

/* A tile-based GPU writes its tiles to memory when another framebuffer is
 * bound, and some do so at the bind itself. The renderer binds the window after
 * every batch; the driver only hears of a binding that something uses. */
static GLuint s_es_want[2], s_es_bound[2];   /* draw, read */
static int s_es_title;   /* the title's code draws now: es_title_begin */
static void es_fb_use(int read) {
    if (s_es_bound[read] == s_es_want[read]) return;
    es_BindFramebuffer(read ? ES_READ_FB : ES_DRAW_FB, s_es_want[read]);
    s_es_bound[read] = s_es_want[read];
}
static void APIENTRY es_bind_framebuffer(GLenum target, GLuint fbo) {
    if (target != ES_READ_FB) s_es_want[0] = fbo;
    if (target != ES_DRAW_FB) s_es_want[1] = fbo;
    if (!s_es_title) return;
    es_BindFramebuffer(target, fbo);
    if (target != ES_READ_FB) s_es_bound[0] = fbo;
    if (target != ES_DRAW_FB) s_es_bound[1] = fbo;
}
/* Before other code uses GL, such as a swap: the driver's bindings are the
 * renderer's, and the other way round. */
static void es_fb_out(void) { es_fb_use(0); es_fb_use(1); }
static void es_fb_in(void) {
    GLint draw = 0, read = 0;
    es_GetIntegerv(0x8CA6 /* DRAW_FRAMEBUFFER_BINDING */, &draw);
    es_GetIntegerv(0x8CAA /* READ_FRAMEBUFFER_BINDING */, &read);
    s_es_want[0] = s_es_bound[0] = (GLuint)draw;
    s_es_want[1] = s_es_bound[1] = (GLuint)read;
}
/* Around the title's own drawing (its menu). That may call the renderer, for
 * example to read video memory, and goes on with GL calls that nothing here
 * sees: until the end a binding is made at once and asked of the driver. */
static void es_title_begin(void) { es_fb_out(); s_es_title = 1; }
static void es_title_end(void) { s_es_title = 0; es_fb_in(); }
/* After a shim bound something for itself. */
static void es_title_settle(void) { if (s_es_title) es_fb_out(); }
static void es_get_integerv(GLenum name, GLint *out) {
    if (s_es_title) es_GetIntegerv(name, out);
    else if (name == 0x8CA6) *out = (GLint)s_es_want[0];
    else if (name == 0x8CAA) *out = (GLint)s_es_want[1];
    else es_GetIntegerv(name, out);
}

/* Send the drawing off now. glFlush alone may be put off (ANGLE's
 * forcefullyFlush). Adreno drivers need it before a surface that was drawn to
 * is deleted or gets new storage, PowerVR ones before such a surface is read
 * back (ANGLE b46274b25c08, 5f8a2dd957fe). */
static void es_push(void) {
    void *sync = es_FenceSync(0x9117 /* SYNC_GPU_COMMANDS_COMPLETE */, 0);
    if (!sync) { es_Flush(); return; }
    es_ClientWaitSync(sync, 0x0001 /* SYNC_FLUSH_COMMANDS_BIT */, 0);
    es_DeleteSync(sync);
}

/* PowerVR drivers may start a pass before the one whose picture it samples has
 * ended (PPSSPP bdf3f3683373). Elsewhere the wait would only cut a pass in two. */
static int s_es_powervr;
static void es_wait_for_passes(void) {
    void *sync = s_es_powervr ? es_FenceSync(0x9117, 0) : NULL;
    if (!sync) return;
    es_Flush();
    es_WaitSync(sync, 0, ~(uint64_t)0 /* TIMEOUT_IGNORED */);
    es_DeleteSync(sync);
}

/* The textures that are or were drawn to. A full list counts every one. */
static GLuint s_es_drawn[64];
static int s_es_drawn_n;
static int es_was_drawn(GLuint tex) {
    for (int i = 0; i < s_es_drawn_n; ++i) if (s_es_drawn[i] == tex) return 1;
    return s_es_drawn_n == (int)(sizeof s_es_drawn / sizeof *s_es_drawn);
}
static void APIENTRY es_framebuffer_texture(GLenum target, GLenum at, GLenum kind, GLuint tex, GLint level) {
    if (tex && !es_was_drawn(tex)) s_es_drawn[s_es_drawn_n++] = tex;
    es_fb_use(target == ES_READ_FB);
    es_FramebufferTexture2D(target, at, kind, tex, level);
}
static void APIENTRY es_framebuffer_renderbuffer(GLenum target, GLenum at, GLenum kind, GLuint buffer) {
    es_fb_use(target == ES_READ_FB);
    es_FramebufferRenderbuffer(target, at, kind, buffer);
}
static GLenum APIENTRY es_check_framebuffer(GLenum target) {
    es_fb_use(target == ES_READ_FB);
    return es_CheckFramebufferStatus(target);
}
static void APIENTRY es_renderbuffer_storage(GLenum target, GLenum format, GLsizei w, GLsizei h) {
    es_push();
    es_RenderbufferStorage(target, format, w, h);
}
static void APIENTRY es_delete_renderbuffers(GLsizei n, const GLuint *buffers) {
    es_push();
    es_fb_out();
    es_DeleteRenderbuffers(n, buffers);
}
/* PowerVR drivers keep the framebuffer that was bound before the current one,
 * also when it is deleted (ANGLE 4ec9d79e3b15): make that one a lasting one. */
static GLuint s_es_spare_fbo;
static void APIENTRY es_delete_framebuffers(GLsizei n, const GLuint *fbos) {
    es_push();
    if (!s_es_spare_fbo) es_GenFramebuffers(1, &s_es_spare_fbo);
    es_BindFramebuffer(ES_FB, s_es_spare_fbo);
    es_BindFramebuffer(ES_FB, 0);
    s_es_bound[0] = s_es_bound[1] = 0;
    for (GLsizei i = 0; i < n; ++i)
        for (int k = 0; k < 2; ++k) if (s_es_want[k] == fbos[i]) s_es_want[k] = 0;
    es_DeleteFramebuffers(n, fbos);
    es_title_settle();
}
static void APIENTRY es_blit_framebuffer(GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0,
                                         GLint dx1, GLint dy1, GLbitfield mask, GLenum filter) {
    es_fb_out();
    es_BlitFramebuffer(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter);
}
static void es_clear(GLbitfield mask) { es_fb_use(0); es_Clear(mask); }
static void es_draw_arrays(GLenum mode, GLint first, GLsizei count) { es_fb_use(0); es_DrawArrays(mode, first, count); }
static void es_read_buffer(GLenum from) { es_fb_use(1); es_ReadBuffer(from); }

/* Lasting framebuffers for textures that a picture is copied into or read out
 * of, which happens at every present. */
static struct { GLuint tex, fbo; } s_es_copy[4];
static int s_es_copy_next;
static GLuint es_fbo_of(GLuint tex) {
    const int n = (int)(sizeof s_es_copy / sizeof *s_es_copy);
    const GLuint draw = s_es_want[0];
    int i = 0;
    while (i < n && !(s_es_copy[i].fbo && s_es_copy[i].tex == tex)) ++i;
    if (i < n) return s_es_copy[i].fbo;
    i = s_es_copy_next;
    s_es_copy_next = (i + 1) % n;
    if (!s_es_copy[i].fbo) es_GenFramebuffers(1, &s_es_copy[i].fbo);
    s_es_copy[i].tex = tex;
    s_es_want[0] = s_es_copy[i].fbo;
    es_framebuffer_texture(ES_DRAW_FB, ES_COLOR0, GL_TEXTURE_2D, tex, 0);
    s_es_want[0] = draw;
    return s_es_copy[i].fbo;
}
static void es_delete_textures(GLsizei n, const GLuint *tex) {
    int drawn = 0;
    for (GLsizei i = 0; i < n; ++i) {
        if (!tex[i]) continue;
        drawn |= es_was_drawn(tex[i]);
        for (int k = 0; k < (int)(sizeof s_es_copy / sizeof *s_es_copy); ++k)
            if (s_es_copy[k].fbo && s_es_copy[k].tex == tex[i]) {
                es_delete_framebuffers(1, &s_es_copy[k].fbo);
                s_es_copy[k].fbo = s_es_copy[k].tex = 0;
            }
        for (int k = 0; k < s_es_drawn_n; ++k)
            if (s_es_drawn[k] == tex[i]) { s_es_drawn[k] = s_es_drawn[--s_es_drawn_n]; break; }
    }
    if (drawn) { es_push(); es_fb_out(); }
    es_DeleteTextures(n, tex);
}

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
    s_es_float_target = major * 10 + minor >= 32 ||
                        SDL_GL_ExtensionSupported("GL_EXT_color_buffer_float") ? 1 : 0;
    s_es_srgb_control = SDL_GL_ExtensionSupported("GL_EXT_sRGB_write_control") ? 1 : 0;
    s_es_read_u16 = -1;
    memset(s_es_want, 0, sizeof s_es_want);
    memset(s_es_bound, 0, sizeof s_es_bound);
    memset(s_es_copy, 0, sizeof s_es_copy);
    s_es_copy_next = s_es_drawn_n = s_es_title = 0;
    s_es_spare_fbo = 0;
    {
        const char *vendor = (const char *)es_GetString(GL_VENDOR);
        s_es_powervr = vendor && strstr(vendor, "Imagination") != NULL;
    }
    {   /* Test the path of plainer devices on one that has these. */
        const char *e = getenv("PSX_GL_ES_PLAIN");
        if (e && *e && *e != '0') s_es_float_target = s_es_read_u16 = 0;
    }
    return NULL;
}

#define ES_FRAMEBUFFER_SRGB 0x8DB9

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
    {
        GLint tex = 0;
        es_GetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
        if (es_was_drawn((GLuint)tex)) es_push();
    }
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
    if (s_es_want[1]) es_push();
    es_fb_use(1);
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
            /* Rows with a gap between them go through a buffer without one.
             * With the GL of LDPlayer 9 the memory in the gaps did not stay as
             * it was: old pictures stood beside the area read. */
            const size_t line = ((size_t)w * 2u + 3u) & ~(size_t)3u;
            EsPack pack = { 4, 0, 0, 0 };
            uint8_t *rows = NULL;
            es_pack_take(&pack);
            if (pack.row > 0 && pack.row != w) rows = (uint8_t *)malloc(line * (size_t)h);
            if (!rows) {
                es_pack_put(&pack);
                es_ReadPixels(x, y, w, h, format, type, out);
            } else {
                /* Filled first: a read that fails leaves the caller what it has. */
                for (GLsizei r = 0; r < h; ++r) memcpy(rows + (size_t)r * line, es_pack_row(&pack, out, w, 2, r), (size_t)w * 2u);
                es_ReadPixels(x, y, w, h, format, type, rows);
                es_pack_put(&pack);
                for (GLsizei r = 0; r < h; ++r) memcpy(es_pack_row(&pack, out, w, 2, r), rows + (size_t)r * line, (size_t)w * 2u);
                free(rows);
            }
            /* Some drivers advertise the format and then refuse it. */
            if (!first || es_GetError() == GL_NO_ERROR) return;
            s_es_read_u16 = 0;
        }
    }
    {
        const size_t texel = u16 ? 16u : 4u;
        uint8_t *tmp = (uint8_t *)calloc((size_t)w * (size_t)h, texel);
        EsPack pack = { 4, 0, 0, 0 };   /* a lost context fills in nothing */
        if (!tmp) return;
        es_pack_take(&pack);
        es_ReadPixels(x, y, w, h, u16 ? 0x8D99 /* RGBA_INTEGER */ : GL_RGBA,
                      u16 ? GL_UNSIGNED_INT : GL_UNSIGNED_BYTE, tmp);
        es_pack_put(&pack);
        /* Alpha of an integer read is 1: 0 is a lost context, and the caller keeps what it has. */
        if (u16 && !((const uint32_t *)(const void *)tmp)[3]) { free(tmp); return; }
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

/* A copy from a window without alpha into an RGBA texture is an error in ES;
 * a blit is not. Copies out of the renderer's own surfaces are plain copies. */
static void es_copy_tex_sub_image(GLenum target, GLint level, GLint dx, GLint dy, GLint x, GLint y,
                                  GLsizei w, GLsizei h) {
    const GLuint draw = s_es_want[0];
    GLint tex = 0;
    GLboolean scissor;
    if (s_es_want[1] != 0) {
        es_fb_use(1);
        es_CopyTexSubImage2D(target, level, dx, dy, x, y, w, h);
        return;
    }
    es_GetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    scissor = es_IsEnabled(GL_SCISSOR_TEST);
    if (scissor) es_Disable(GL_SCISSOR_TEST);
    s_es_want[0] = es_fbo_of((GLuint)tex);
    es_blit_framebuffer(x, y, x + w, y + h, dx, dy, dx + w, dy + h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    s_es_want[0] = draw;
    es_title_settle();
    if (scissor) es_Enable(GL_SCISSOR_TEST);
}
static void es_copy_tex_image(GLenum target, GLint level, GLenum internal, GLint x, GLint y,
                              GLsizei w, GLsizei h, GLint border) {
    es_tex_image(target, level, (GLint)internal, w, h, border, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    es_copy_tex_sub_image(target, level, 0, 0, x, y, w, h);
}

/* Level 0 of the bound 2D texture, w x h (ES 3.0 cannot say its size). */
static void es_get_tex_image(GLint w, GLint h, GLenum format, GLenum type, void *out) {
    const GLuint read = s_es_want[1];
    GLint tex = 0;
    es_GetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    s_es_want[1] = es_fbo_of((GLuint)tex);
    es_read_pixels(0, 0, w, h, format, type, out);
    s_es_want[1] = read;
    es_title_settle();
}

/* The whole buffer, for reading: the one use the renderer has. */
static void *APIENTRY es_map_buffer(GLenum target, GLenum access) {
    GLint size = 0;
    (void)access;
    es_GetBufferParameteriv(target, 0x8764 /* BUFFER_SIZE */, &size);
    return size > 0 ? es_MapBufferRange(target, 0, size, 0x0001 /* MAP_READ_BIT */) : NULL;
}

/* What replaces a shader's "#version 330" line: ES has no default precision
 * for these types. */
#define ES_SHADER_PREFIX \
    "#version 300 es\n" \
    "precision highp float; precision highp int;\n" \
    "precision highp sampler2D; precision highp usampler2D;\n"

/* From here on the renderer's desktop spellings mean the ES ones. */
#define glBindTexture            es_BindTexture
#define glClear                  es_clear
#define glClearColor             es_ClearColor
#define glClearDepth(d)          es_ClearDepthf((GLfloat)(d))
#define glClearStencil           es_ClearStencil
#define glColorMask              es_ColorMask
#define glCopyTexImage2D         es_copy_tex_image
#define glCopyTexSubImage2D      es_copy_tex_sub_image
#define glDeleteTextures         es_delete_textures
#define glDepthFunc              es_DepthFunc
#define glDepthMask              es_DepthMask
#define glDisable                es_disable
#define glDrawArrays             es_draw_arrays
#define glEnable                 es_enable
#define glFinish                 es_Finish
#define glFlush                  es_Flush
#define glGenTextures            es_GenTextures
#define glGetBooleanv            es_GetBooleanv
#define glGetError               es_GetError
#define glGetFloatv              es_GetFloatv
#define glGetIntegerv            es_get_integerv
#define glGetString              es_GetString
/* Not in ES 3.0: a use must not reach a desktop library's. */
#define glGetTexImage            es_get_tex_image_needs_a_size
#define glGetTexLevelParameteriv es_needs_3_1
#define glGetTexParameteriv      es_GetTexParameteriv
#define glIsEnabled              es_is_enabled
#define glPixelStorei            es_PixelStorei
#define glReadBuffer             es_read_buffer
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
