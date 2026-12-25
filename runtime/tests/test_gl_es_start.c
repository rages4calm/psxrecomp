/* The renderer's start on OpenGL ES (gpu_gl_es.h), on a real, hidden context,
 * with drivers made poorer than the real one: every shader that asks for an
 * extension refused, a call missing, a shader refused in every form, or a
 * surface too big for the memory. It needs nothing beyond ES 3.0, or it fails
 * and gl_renderer_failure() says why.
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
    return p;
}
#undef SDL_GL_GetProcAddress
#define SDL_GL_GetProcAddress(name) driver_proc(name)
#undef SDL_GL_ExtensionSupported
#define SDL_GL_ExtensionSupported(name) driver_has(name)

#define PSX_TEST_SCENE_ONLY
#include "test_gl_dithering.c"

static SDL_Window *win;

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
    GpuHdTextureImage image = { rgba, 4, 4, 16, 7, 1, 0, 0, 4, 4, 1, NULL };
    check(gl_renderer_init_context(win) == 1, what);
    gl_renderer_set_texture_lod(0, 8);
    bad_enum = 1;
    const GLuint first = hd_gl_texture(&image);
    check(first != 0 && hd_gl_texture(&image) == first, what);
    check(glGetError() == GL_NO_ERROR, "no error is left");
    gl_renderer_set_texture_lod(0, 1);
    gl_renderer_shutdown();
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
    check(!asked_for_3_1, "nothing beyond OpenGL ES 3.0 is asked for");

    SDL_DestroyWindow(win);
    SDL_Quit();
    return failures ? 1 : 0;
}
