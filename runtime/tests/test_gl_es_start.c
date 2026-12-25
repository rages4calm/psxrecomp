/* The renderer's start on OpenGL ES (gpu_gl_es.h), on a real, hidden context,
 * with drivers made poorer than the real one: every shader that asks for an
 * extension refused, a call missing, or a shader refused in every form. It
 * needs nothing beyond ES 3.0, or it fails and gl_renderer_failure() says why.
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
} driver;
static int refused_now, asked_for_3_1, second_colour_used;
static void (APIENTRY *real_source)(GLuint, GLsizei, const char *const *, const GLint *);
static void (APIENTRY *real_shader_iv)(GLuint, GLenum, GLint *);
static void (APIENTRY *real_log)(GLuint, GLsizei, GLsizei *, char *);
static void (APIENTRY *real_blend)(GLenum, GLenum, GLenum, GLenum);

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
    if (refused_now) snprintf(out, (size_t)cap, "0:2: refused by the test driver");
    else real_log(s, cap, n, out);
}
static void APIENTRY fake_blend(GLenum a, GLenum b, GLenum c, GLenum d) {
    if (b == 0x8589 /* SRC1_ALPHA */ || d == 0x8589) second_colour_used = 1;
    real_blend(a, b, c, d);
}
static void *driver_proc(const char *name) {
    void *p = (void *)SDL_GL_GetProcAddress(name);
    if (driver.missing && !strcmp(name, driver.missing)) return NULL;
    if (!strcmp(name, "glGetTexLevelParameteriv")) asked_for_3_1 = 1;
    if (!strcmp(name, "glShaderSource")) { real_source = p; return fake_source; }
    if (!strcmp(name, "glGetShaderiv")) { real_shader_iv = p; return fake_shader_iv; }
    if (!strcmp(name, "glGetShaderInfoLog")) { real_log = p; return fake_log; }
    if (!strcmp(name, "glBlendFuncSeparate")) { real_blend = p; return fake_blend; }
    return p;
}
#undef SDL_GL_GetProcAddress
#define SDL_GL_GetProcAddress(name) driver_proc(name)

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
    check(gl_renderer_init_context(win) == 0, what);
    const char *why = gl_renderer_failure();
    printf("%s: %s\n", what, why);
    check(strstr(why, reason) != NULL, "the reason is the first problem");
    check(!names_driver || strstr(why, "OpenGL ES") != NULL, "the driver is named");
    check(SDL_GL_GetCurrentContext() == NULL, "no context is left behind");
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
    fails("the textured shader refused", "refused by the test driver", 1);
    driver.refuse = NULL;
    driver.missing = "glClearDepthf";
    fails("a call of the ES part missing", "glClearDepthf is missing", 0);
    driver.missing = "glBlitFramebuffer";
    fails("a call missing", "glBlitFramebuffer is missing", 0);
    driver.missing = "glBlendColor";
    fails("a call of the renderer missing", "glBlendColor is missing", 1);
    driver.missing = NULL;
    check(starts("the real driver again") == full, "same picture");
    check(!asked_for_3_1, "nothing beyond OpenGL ES 3.0 is asked for");

    SDL_DestroyWindow(win);
    SDL_Quit();
    return failures ? 1 : 0;
}
