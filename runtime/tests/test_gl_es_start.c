/* The renderer's start on OpenGL ES (gpu_gl_es.h), on a real, hidden context,
 * with drivers made poorer than the real one: every shader that asks for an
 * extension refused, a call missing, a shader refused in every form, or a
 * surface too big for the memory. It needs nothing beyond ES 3.0, or it fails
 * and gl_renderer_failure() says why. Then what the driver hears of framebuffer
 * bindings, and the pushes that phone drivers need.
 * Original source-owned scene; no retail payload. */
#define PSX_GL_ES 1
#include "psx_sdl.h"
#include <stdio.h>
#include <string.h>
#if defined(PSX_SDL3)
#include <SDL3/SDL_opengl.h>
#else
#include <SDL_opengl.h>
#endif

static struct {
    const char *refuse;      /* shaders with this text do not compile */
    const char *missing;     /* this entry point does not exist */
    int max_height;          /* a higher surface runs out of memory when it is cleared */
    int bad_fbo;             /* framebuffers are incomplete from this one on */
    int no_aniso;            /* no anisotropic filtering: asking for it is an error */
    int reads_u16;           /* it offers 16-bit integers, and writes between the rows it reads too */
    int reads_nothing;       /* a read leaves the memory as it is, as a lost context does */
} driver;
static int refused_now, asked_for_3_1, second_colour_used;
static void (APIENTRY *real_source)(GLuint, GLsizei, const char *const *, const GLint *);
static void (APIENTRY *real_shader_iv)(GLuint, GLenum, GLint *);
static void (APIENTRY *real_log)(GLuint, GLsizei, GLsizei *, char *);
static void (APIENTRY *real_blend)(GLenum, GLenum, GLenum, GLenum);
static void (APIENTRY *real_storage)(GLenum, GLenum, GLsizei, GLsizei);
static void (APIENTRY *real_clear)(GLbitfield);
static GLenum (APIENTRY *real_error)(void);
static GLenum (APIENTRY *real_status)(GLenum);
static void (APIENTRY *real_parameter_f)(GLenum, GLenum, GLfloat);
static int height_now, no_memory, bad_enum, fbos;

static void APIENTRY fake_source(GLuint s, GLsizei n, const char *const *text, const GLint *len) {
    refused_now = 0;
    for (GLsizei i = 0; i < n; i++)
        if (driver.refuse && strstr(text[i], driver.refuse)) refused_now = 1;
    real_source(s, n, text, len);
}
static void APIENTRY fake_shader_iv(GLuint s, GLenum what, GLint *v) {
    real_shader_iv(s, what, v);
    if (refused_now && what == 0x8B81 /* COMPILE_STATUS */) *v = 0;
}
static void APIENTRY fake_log(GLuint s, GLsizei cap, GLsizei *n, char *out) {
    if (refused_now) snprintf(out, (size_t)cap, "\n0:2: refused by\n\tthe test driver");
    else real_log(s, cap, n, out);
}
static void APIENTRY fake_blend(GLenum a, GLenum b, GLenum c, GLenum d) {
    if (b == 0x8589 /* SRC1_ALPHA */ || d == 0x8589) second_colour_used = 1;
    real_blend(a, b, c, d);
}
static void APIENTRY fake_storage(GLenum t, GLenum f, GLsizei w, GLsizei h) { height_now = h; real_storage(t, f, w, h); }
static void APIENTRY fake_clear(GLbitfield what) {
    if (driver.max_height && height_now > driver.max_height) no_memory = 1;
    real_clear(what);
}
static GLenum APIENTRY fake_error(void) {
    if (no_memory) { no_memory = 0; return 0x0505 /* OUT_OF_MEMORY */; }
    if (bad_enum) { bad_enum = 0; return 0x0500 /* INVALID_ENUM */; }
    return real_error();
}
static GLenum APIENTRY fake_status(GLenum t) {
    const GLenum status = real_status(t);
    return driver.bad_fbo && ++fbos >= driver.bad_fbo ? 0x8CDD /* UNSUPPORTED */ : status;
}
static void APIENTRY fake_parameter_f(GLenum t, GLenum what, GLfloat v) {
    if (driver.no_aniso && what == 0x84FE /* TEXTURE_MAX_ANISOTROPY */) bad_enum = 1;
    else real_parameter_f(t, what, v);
}
/* The driver's own bindings against the renderer's at each use, and how often
 * they change. */
static struct {
    int binds, passes, uses, wrong, pushes, unsent, late, waits;
    GLuint draw, read, before;
} fb;
static GLuint wanted(int read);
static void (APIENTRY *real_bind)(GLenum, GLuint);
static void (APIENTRY *real_draw)(GLenum, GLint, GLsizei);
static void (APIENTRY *real_blit)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
static void (APIENTRY *real_read)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
static void (APIENTRY *real_delete_fbo)(GLsizei, const GLuint *);
static void (APIENTRY *real_delete_rb)(GLsizei, const GLuint *);
static GLenum (APIENTRY *real_client_wait)(void *, GLbitfield, uint64_t);
static void (APIENTRY *real_wait)(void *, GLbitfield, uint64_t);
static void used(int read) {
    fb.uses++;
    if ((read ? fb.read : fb.draw) != wanted(read)) fb.wrong++;
}
static void APIENTRY fake_bind(GLenum t, GLuint f) {
    fb.binds++;
    if (t != 0x8CA8 /* READ */) { fb.before = fb.draw; fb.passes += f != fb.draw; fb.draw = f; }
    if (t != 0x8CA9 /* DRAW */) fb.read = f;
    real_bind(t, f);
}
static void APIENTRY fake_draw(GLenum m, GLint a, GLsizei n) { used(0); fb.unsent = 1; real_draw(m, a, n); }
static void APIENTRY fake_blit(GLint a, GLint b, GLint c, GLint d, GLint e, GLint f, GLint g, GLint h, GLbitfield m, GLenum l) {
    used(0); used(1); fb.unsent = 1;
    real_blit(a, b, c, d, e, f, g, h, m, l);
}
static void (APIENTRY *real_get)(GLenum, GLint *);
static void APIENTRY fake_get(GLenum what, GLint *v) {
    if (driver.reads_u16 && what == 0x8B9B /* COLOR_READ_FORMAT */) *v = 0x8D94;
    else if (driver.reads_u16 && what == 0x8B9A /* COLOR_READ_TYPE */) *v = GL_UNSIGNED_SHORT;
    else real_get(what, v);
}
static int u16_reads;
static void read_u16(GLint x, GLint y, GLsizei w, GLsizei h, uint16_t *out) {
    static uint32_t px[1024 * 512 * 4];
    GLint row = 0, align = 4;
    real_get(0x0D02 /* PACK_ROW_LENGTH */, &row);
    real_get(GL_PACK_ALIGNMENT, &align);
    const size_t texels = (((size_t)(row ? row : w) * 2 + (size_t)align - 1) & ~((size_t)align - 1)) / 2;
    u16_reads++;
    if (driver.reads_nothing) return;
    glPixelStorei(0x0D02, 0);
    real_read(x, y, w, h, 0x8D99 /* RGBA_INTEGER */, GL_UNSIGNED_INT, px);
    glPixelStorei(0x0D02, row);
    for (GLsizei r = 0; r < h; r++)
        for (size_t i = 0; i < (r < h - 1 ? texels : (size_t)w); i++)
            out[(size_t)r * texels + i] = i < (size_t)w ? (uint16_t)px[((size_t)r * w + i) * 4] : 0x5a5a;
}
static void APIENTRY fake_read(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *p) {
    used(1);
    fb.late += fb.read && fb.unsent;
    if (driver.reads_u16 && f == 0x8D94 /* RED_INTEGER */) { read_u16(x, y, w, h, p); return; }
    real_read(x, y, w, h, f, t, p);
}
static void APIENTRY fake_delete_fbo(GLsizei n, const GLuint *f) {
    fb.late += fb.unsent;
    for (GLsizei i = 0; i < n; i++) fb.wrong += f[i] && (f[i] == fb.draw || f[i] == fb.read || f[i] == fb.before);
    real_delete_fbo(n, f);
}
static void APIENTRY fake_delete_rb(GLsizei n, const GLuint *r) { fb.late += fb.unsent; real_delete_rb(n, r); }
static GLenum APIENTRY fake_client_wait(void *s, GLbitfield flags, uint64_t ns) {
    if (flags & 1) { fb.pushes++; fb.unsent = 0; }
    return real_client_wait(s, flags, ns);
}
static void APIENTRY fake_wait(void *s, GLbitfield flags, uint64_t ns) { fb.waits++; real_wait(s, flags, ns); }

static int driver_has(const char *extension) {
    return !(driver.no_aniso && strstr(extension, "anisotropic")) && SDL_GL_ExtensionSupported(extension);
}
static void *driver_proc(const char *name) {
    void *p = (void *)SDL_GL_GetProcAddress(name);
    if (driver.missing && !strcmp(name, driver.missing)) return NULL;
    if (!strcmp(name, "glGetTexLevelParameteriv")) asked_for_3_1 = 1;
    if (!strcmp(name, "glShaderSource")) { real_source = p; return fake_source; }
    if (!strcmp(name, "glGetShaderiv")) { real_shader_iv = p; return fake_shader_iv; }
    if (!strcmp(name, "glGetShaderInfoLog")) { real_log = p; return fake_log; }
    if (!strcmp(name, "glBlendFuncSeparate")) { real_blend = p; return fake_blend; }
    if (!strcmp(name, "glRenderbufferStorage")) { real_storage = p; return fake_storage; }
    if (!strcmp(name, "glClear")) { real_clear = p; return fake_clear; }
    if (!strcmp(name, "glGetError")) { real_error = p; return fake_error; }
    if (!strcmp(name, "glCheckFramebufferStatus")) { real_status = p; return fake_status; }
    if (!strcmp(name, "glTexParameterf")) { real_parameter_f = p; return fake_parameter_f; }
    if (!strcmp(name, "glBindFramebuffer")) { real_bind = p; return fake_bind; }
    if (!strcmp(name, "glDrawArrays")) { real_draw = p; return fake_draw; }
    if (!strcmp(name, "glBlitFramebuffer")) { real_blit = p; return fake_blit; }
    if (!strcmp(name, "glGetIntegerv")) { real_get = p; return fake_get; }
    if (!strcmp(name, "glReadPixels")) { real_read = p; return fake_read; }
    if (!strcmp(name, "glDeleteFramebuffers")) { real_delete_fbo = p; return fake_delete_fbo; }
    if (!strcmp(name, "glDeleteRenderbuffers")) { real_delete_rb = p; return fake_delete_rb; }
    if (!strcmp(name, "glClientWaitSync")) { real_client_wait = p; return fake_client_wait; }
    if (!strcmp(name, "glWaitSync")) { real_wait = p; return fake_wait; }
    return p;
}
#undef SDL_GL_GetProcAddress
#define SDL_GL_GetProcAddress(name) driver_proc(name)
#undef SDL_GL_ExtensionSupported
#define SDL_GL_ExtensionSupported(name) driver_has(name)

#define PSX_TEST_SCENE_ONLY
#include "test_gl_dithering.c"
#include "host_overlay.h"

static SDL_Window *win;
static GLuint wanted(int read) { return s_es_want[read]; }

/* Opaque and semi-transparent texels of modes 0, 1 and 3 in one batch: the
 * draw that uses a second colour on the desktop. */
static uint64_t mixed(void) {
    gr_fill_rect(0, 0, 320, 240, 0x294a);
    gr_set_draw_area(0, 0, 319, 239);
    gr_set_draw_offset(0, 0);
    gr_set_mask_bits(0, 0);
    gr_set_color_modulation(128, 128, 128, 1);
    static uint16_t page[64 * 64];
    for (int i = 0; i < 64 * 64; i++) page[i] = (uint16_t)((i & 8 ? 0x8000 : 0) | (0x1084 + (i & 63)));
    gr_vram_transfer_in(512, 0, 64, 64, page);
    const int modes[3] = { 0, 1, 3 };
    for (int i = 0; i < 3; i++) {
        gr_set_semi_transparency(1, modes[i]);
        const uint16_t tp = (uint16_t)(8 | (2 << 7) | (modes[i] << 5));
        gr_draw_textured_triangle(20 + i * 30, 20, 0, 0, 80 + i * 30, 20, 60, 0,
                                  20 + i * 30, 80, 0, 60, 0, 0, tp);
    }
    gr_set_semi_transparency(0, 0);
    gl_renderer_sync_cpu();
    gr_vram_transfer_out(0, 0, 320, 240, nat);
    return fnv(nat, 320 * 240 * 2, 0xcbf29ce484222325ull);
}

/* Starts, draws and stops. */
static uint64_t starts(const char *what) {
    const int ok = gl_renderer_init_context(win);
    check(ok == 1, what);
    if (!ok) { printf("%s: %s\n", what, gl_renderer_failure()); return 0; }
    check(gl_renderer_failure()[0] == '\0', "no failure to report after a good start");
    const uint64_t picture = mixed();
    printf("%s: picture %016llx\n", what, (unsigned long long)picture);
    gl_renderer_shutdown();
    return picture;
}
static void fails(const char *what, const char *reason, int names_driver) {
    fbos = 0;
    check(gl_renderer_init_context(win) == 0, what);
    const char *why = gl_renderer_failure();
    printf("%s: %s\n", what, why);
    check(strstr(why, reason) != NULL, "the reason is the first problem");
    /* A message box shows one line and may cut it. */
    check(!names_driver || (why[0] == '[' && strstr(why, "OpenGL ES") != NULL), "the driver is named first");
    check(strlen(why) < 199, "the reason is short");
    for (const char *p = why; *p; p++) check((unsigned char)*p >= 32, "the reason is one line");
    check(SDL_GL_GetCurrentContext() == NULL, "no context is left behind");
}

/* A replacement picture is uploaded once, also where anisotropic filtering is
 * missing or an older error is still waiting. */
static void uploads_once(const char *what) {
    static const uint8_t rgba[4 * 4 * 4];
    GpuHdTextureImage image = { .rgba = rgba, .width = 4, .height = 4, .stride = 16, .cache_key = 7, .generation = 1,
                                .source_width = 4, .source_height = 4, .alpha_mode = 1 };
    check(gl_renderer_init_context(win) == 1, what);
    gl_renderer_set_texture_lod(0, 8);
    bad_enum = 1;
    const GLuint first = hd_gl_texture(&image);
    check(first != 0 && hd_gl_texture(&image) == first, what);
    check(glGetError() == GL_NO_ERROR, "no error is left");
    gl_renderer_set_texture_lod(0, 1);
    gl_renderer_shutdown();
}

/* A tile-based GPU ends a pass at each new binding. Batches that follow one
 * another stay in one pass, the driver is never behind at a use, and the
 * pictures copied out of the window need no new framebuffer. */
static void bindings(void) {
    const uint16_t tp = (uint16_t)(8 | (2 << 7));
    static uint8_t window[320 * 240 * 4];
    memset(&fb, 0, sizeof fb);
    check(gl_renderer_init_context(win) == 1, "start");
    const uint64_t first = mixed();
    gr_set_draw_area(0, 0, 319, 239);
    gr_fill_rect(0, 0, 320, 240, 0);
    fb.binds = fb.passes = fb.uses = 0;
    for (int i = 0; i < 40; i++) {
        gr_set_semi_transparency(i & 1, i & 3);      /* each one a batch of its own */
        gr_draw_textured_triangle(i, 20, 0, 0, 60 + i, 20, 60, 0, i, 80, 0, 60, 0, 0, tp);
        gr_draw_line(i, 0, 100, i, 0x7fff);
    }
    flush_flat_batch(); flush_tex_batch();
    printf("40 batches: %d draws, %d binds, %d passes\n", fb.uses, fb.binds, fb.passes);
    check(fb.uses >= 40 && fb.passes <= 1, "one pass for batches that follow one another");
    gr_set_semi_transparency(0, 0);

    /* Presents: what is made in the first two is there for all. */
    for (int i = 0; i < 2; i++) gl_renderer_present_vram(0, 0, 320, 240, 0, 1);
    GLuint before = 0, after = 0;
    es_GenFramebuffers(1, &before);
    for (int i = 0; i < 20; i++) {
        gr_fill_rect(i, 0, 8, 8, 0x1f);
        gl_renderer_present_vram(0, 0, 320, 240, 0, 1);
    }
    es_GenFramebuffers(1, &after);
    check(after == before + 1, "a present makes no framebuffer");
    check(fb.draw == 0 && fb.read == 0, "the window is bound at a swap");

    /* The title's own drawing sees the bindings, and may leave its own. */
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, s_raw_fbo);
    es_fb_out();
    check(fb.draw == s_raw_fbo && fb.read == s_raw_fbo, "bindings are handed over");
    fake_bind(0x8D40, 0);
    es_fb_in();
    check(s_es_want[0] == 0 && s_es_want[1] == 0, "bindings are taken back");

    /* Another sharpness makes new surfaces. The picture is the same after it. */
    gl_renderer_set_internal_scale_live(3);
    check(mixed() == first, "same picture at 3x");
    gl_renderer_set_internal_scale_live(1);
    check(mixed() == first, "same picture at 1x again");
    glReadPixels(0, 0, 320, 240, GL_RGBA, GL_UNSIGNED_BYTE, window);
    check(fb.waits == 0, "no wait between passes on this driver");
    s_es_powervr = 1;
    check(mixed() == first && fb.waits > 0, "the wait between passes changes nothing");
    check(glGetError() == GL_NO_ERROR, "no error is left");
    gl_renderer_shutdown();
    printf("bindings: %d uses, %d wrong, %d pushes, %d late, %d waits\n", fb.uses, fb.wrong, fb.pushes, fb.late, fb.waits);
    check(fb.uses > 100 && fb.wrong == 0, "the driver's binding is right at each use");
    check(fb.late == 0, "drawing is sent off before a surface is read back or deleted");
}

/* The title's menu or HUD reads the console's video memory while it draws: the
 * renderer then packs and reads back its own surfaces in between. What the
 * title draws next, with GL calls of its own, still goes where it went before,
 * with the settings it had made. */
static struct { int runs, reads; GLuint own; } title;
static void title_draws(int w, int h, void *ctx) {
    static const GLfloat magenta[4] = {1, 0, 1, 1};
    GLint view[4];
    uint8_t px[4] = {0};
    (void)ctx;
    title.runs++;
    for (int own = 0; own < 2; own++) {
        const GLuint target = own ? title.own : 0;
        const int binds = fb.binds;
        fake_bind(0x8D40, target);
        es_Viewport(1, 2, w - 1, h - 2);
        es_Enable(GL_BLEND);
        es_Disable(GL_SCISSOR_TEST);
        s_gpu_dirty = 1;        /* as after drawing that nothing has read yet */
        rect_add(&s_pack_dirty, 0, 0, 319, 239);
        check(gr_vram_read(5, 5) == 0x001f, "video memory is read");
        title.reads += fb.binds > binds + 1;
        check(fb.draw == target && fb.read == target, "the title's framebuffer is bound after the read");
        es_GetIntegerv(GL_VIEWPORT, view);
        check(view[0] == 1 && view[1] == 2 && view[2] == w - 1 && view[3] == h - 2, "the title's viewport is kept");
        check(es_IsEnabled(GL_BLEND) && !es_IsEnabled(GL_SCISSOR_TEST), "the title's blending is kept");
        es_ClearColor(magenta[0], magenta[1], magenta[2], magenta[3]);
        es_Clear(GL_COLOR_BUFFER_BIT);
        fake_bind(0x8D40, target);
        real_read(5, 5, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        check(px[0] == 255 && px[1] == 0 && px[2] == 255, "the title's drawing is in its framebuffer");
    }
    es_Disable(GL_BLEND);
    fake_bind(0x8D40, 0);
}
static void title_reads(void) {
    GLuint tex = 0;
    memset(&fb, 0, sizeof fb);
    check(gl_renderer_init_context(win) == 1, "start");
    es_GenTextures(1, &tex);
    es_BindTexture(GL_TEXTURE_2D, tex);
    es_TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    es_GenFramebuffers(1, &title.own);
    fake_bind(0x8D40, title.own);
    es_FramebufferTexture2D(0x8D40, 0x8CE0, GL_TEXTURE_2D, tex, 0);
    fake_bind(0x8D40, 0);
    psx_host_overlay_set_draw_cb(title_draws, NULL);
    for (int i = 0; i < 3; i++) {
        gr_fill_rect(0, 0, 320, 240, 0x001f);
        gl_renderer_present_vram(0, 0, 320, 240, 0, 1);
        check(gr_vram_read(5, 5) == 0x001f, "the title drew nothing into the console's picture");
        s_gpu_dirty = 1;
        gr_vram_transfer_out(0, 0, 320, 240, nat);
        for (int p = 0; p < 320 * 240; p++) if (nat[p] != 0x001f) { check(0, "the picture is whole"); break; }
    }
    psx_host_overlay_set_draw_cb(NULL, NULL);
    printf("title: %d runs, %d reads, %d wrong\n", title.runs, title.reads, fb.wrong);
    check(title.runs == 3 && title.reads == 6 && fb.wrong == 0, "the title read while it drew");
    check(glGetError() == GL_NO_ERROR, "no error is left");
    gl_renderer_shutdown();
}

/* A part of video memory is read back between columns that stay as they are,
 * also by a driver that writes there. */
static void reads_only_its_part(void) {
    static uint16_t whole[1024 * 512];
    int beside = 0, inside = 0;
    driver.reads_u16 = 1;
    u16_reads = 0;
    check(gl_renderer_init_context(win) == 1, "start");
    for (int i = 0; i < 1024 * 512; i++) whole[i] = (uint16_t)(i * 7 + (i >> 10));
    gr_vram_transfer_in(0, 0, 1024, 512, whole);
    gl_renderer_sync_cpu();
    for (int part = 0; part < 2; part++) {
        const int x = part ? 101 : 0, y = part ? 33 : 0, w = part ? 77 : 320, h = part ? 50 : 480;
        const uint16_t colour = part ? 0x03e0 : 0x001f;
        gr_set_draw_area(0, 0, 1023, 511);
        flush_flat_batch(); flush_tex_batch();
        flush_cpu_upload();
        p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, 0);
        gr_fill_rect(x, y, w, h, colour);
        rect_clear(&s_cpu_dirty);
        rect_add(&s_cpu_dirty, x, y, x + w - 1, y + h - 1);
        s_gpu_dirty = 1;
        const int before = u16_reads;
        gl_renderer_sync_cpu();
        check(u16_reads == before + 1, "it was read as 16-bit integers");
        for (int r = y; r < y + h; r++) for (int c = x; c < x + w; c++) whole[r * 1024 + c] = colour;
        for (int i = 0; i < 1024 * 512; i++) {
            const int c = i & 1023, r = i >> 10;
            if (vram[i] == whole[i]) continue;
            if (c >= x && c < x + w && r >= y && r < y + h) inside++; else beside++;
        }
    }
    printf("read back in part: %d reads, %d wrong inside, %d wrong beside\n", u16_reads, inside, beside);
    check(inside == 0, "the part read is right");
    check(beside == 0, "nothing beside it changes");

    /* A context lost before the read: the console's memory stays as it is. */
    driver.reads_nothing = 1;
    rect_add(&s_cpu_dirty, 0, 0, 319, 479);
    s_gpu_dirty = 1;
    gl_renderer_sync_cpu();
    driver.reads_nothing = 0;
    check(memcmp(vram, whole, sizeof whole) == 0, "a read that brings nothing changes nothing");
    check(glGetError() == GL_NO_ERROR, "no error is left");
    gl_renderer_shutdown();
    driver.reads_u16 = 0;
}

int main(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SKIP no video\n"); return 77; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    win = SDL_CreateWindow("ES start hidden test", 0, 0, 320, 240,
                           SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win) { fprintf(stderr, "SKIP no OpenGL ES window\n"); return 77; }
    gr_set_backend(GR_BACKEND_OPENGL);
    gr_init(vram);
    gl_renderer_set_swap_interval(0);
    if (!gl_renderer_init_context(win)) {
        fprintf(stderr, "SKIP no OpenGL ES 3.0: %s\n", gl_renderer_failure());
        return 77;
    }
    gl_renderer_shutdown();

    const uint64_t full = starts("the real driver");
    check(full != 0, "there is a picture to compare");
    /* Phone drivers offer extensions and then refuse the shaders that use them. */
    driver.refuse = "#extension";
    check(starts("shaders with extensions refused") == full, "same picture");
    check(!second_colour_used, "no blending with a second colour");
    driver.refuse = "u_semimode";
    fails("the textured shader refused", "refused by  the test driver", 1);
    driver.refuse = NULL;
    driver.missing = "glClearDepthf";
    fails("a call of the ES part missing", "glClearDepthf is missing", 1);
    driver.missing = "glBlitFramebuffer";
    fails("a call missing", "glBlitFramebuffer is missing", 1);
    driver.missing = "glGetString";
    fails("not even the driver's name", "glGetString is missing", 0);
    driver.missing = "glBlendColor";
    fails("a call of the renderer missing", "glBlendColor is missing", 1);
    driver.missing = NULL;
    /* Memory runs out when a surface is first used, not when it is made. */
    gr_set_scale(4);
    driver.max_height = 512 * 2;
    check(starts("no memory above 2x") == full && gr_scale() == 2, "it goes on at 2x");
    gr_set_scale(4);
    driver.bad_fbo = 5;      /* two at 4x, two at 3x; from 2x on none is complete */
    fails("no memory, then no surface", "GL FBO incomplete (0x8CDD)", 1);
    driver.bad_fbo = 0;
    driver.max_height = 1;
    fails("no memory at all", "GL surface 1024x512 refused (0x505)", 1);
    driver.max_height = 0;
    gr_set_scale(1);
    check(gl_renderer_no_window("no surface") == 0 && strstr(gl_renderer_failure(), "no surface"),
          "the window's own error is the reason");
    check(starts("the real driver again") == full, "same picture");
    uploads_once("replacement pictures with anisotropic filtering");
    driver.no_aniso = 1;
    uploads_once("replacement pictures without it");
    driver.no_aniso = 0;
    bindings();
    title_reads();
    reads_only_its_part();
    check(!asked_for_3_1, "nothing beyond OpenGL ES 3.0 is asked for");

    SDL_DestroyWindow(win);
    SDL_Quit();
    return failures ? 1 : 0;
}
