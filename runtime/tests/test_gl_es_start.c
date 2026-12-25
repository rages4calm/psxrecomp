/* The renderer's start on OpenGL ES (gpu_gl_es.h), on a real, hidden context,
 * with drivers made poorer than the real one: extensions missing, offered but
 * refused by the shader compiler, or offered and blending wrongly; a call, or
 * every shader, missing. It starts without what is optional and draws the same
 * picture, or it fails and gl_renderer_failure() says why. Original
 * source-owned scene; no retail payload. */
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
    const char *refuse[2];   /* shaders with either text do not compile */
    int bad_factor;          /* the second colour is ignored when blending */
    const char *missing;     /* this entry point does not exist */
} driver;
static int refused_now, asked_for_3_1;
static void (APIENTRY *real_source)(GLuint, GLsizei, const char *const *, const GLint *);
static void (APIENTRY *real_shader_iv)(GLuint, GLenum, GLint *);
static void (APIENTRY *real_log)(GLuint, GLsizei, GLsizei *, char *);
static void (APIENTRY *real_blend)(GLenum, GLenum, GLenum, GLenum);

static void APIENTRY fake_source(GLuint s, GLsizei n, const char *const *text, const GLint *len) {
    refused_now = 0;
    for (GLsizei i = 0; i < n; i++)
        for (int k = 0; k < 2; k++)
            if (driver.refuse[k] && strstr(text[i], driver.refuse[k])) refused_now = 1;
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
    if (driver.bad_factor && b == 0x8589 /* SRC1_ALPHA */) b = GL_ONE;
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

#define DUAL_EXT "GL_EXT_blend_func_extended"
#define LINEAR_EXT "GL_NV_shader_noperspective_interpolation"

static SDL_Window *win;

/* Opaque and semi-transparent texels of modes 0, 1 and 3 in one batch: the
 * draw that uses the second colour. */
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

/* Starts, draws and stops. `dual` / `linear`: the extensions in use after. */
static uint64_t starts(const char *what, int dual, int linear) {
    const int ok = gl_renderer_init_context(win);
    check(ok == 1, what);
    if (!ok) { printf("%s: %s\n", what, gl_renderer_failure()); return 0; }
    check(gl_renderer_failure()[0] == '\0', "no failure to report after a good start");
    check(s_dual_source == dual, "dual-source blending as expected");
    check(s_es_linear == linear, "noperspective as expected");
    const uint64_t picture = mixed();
    printf("%s: dual-source %d, noperspective %d, picture %016llx\n", what, s_dual_source,
           s_es_linear, (unsigned long long)picture);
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
    const int has_dual = s_dual_source, has_linear = s_es_linear;
    gl_renderer_shutdown();

    const uint64_t full = starts("the real driver", has_dual, has_linear);
    check(full != 0, "there is a picture to compare");
    if (has_dual) {   /* the scene is one that a wrong second colour spoils */
        check(gl_renderer_init_context(win) == 1, "start");
        driver.bad_factor = 1;
        check(mixed() != full, "wrong blending shows");
        driver.bad_factor = 0;
        gl_renderer_shutdown();
    }
    driver.refuse[0] = DUAL_EXT;
    check(starts("dual-source shaders refused", 0, has_linear) == full, "same picture");
    driver.refuse[1] = LINEAR_EXT;
    check(starts("both extensions refused", 0, 0) == full, "same picture");
    driver.refuse[0] = driver.refuse[1] = NULL;
    /* Refused only in the big program, after the test pixel passed. */
    driver.refuse[0] = "u_semimode";
    if (has_dual || has_linear) fails("a shader refused in every form", "refused by the test driver", 1);
    driver.refuse[0] = NULL;
    driver.bad_factor = 1;
    check(starts("dual-source blending wrong", 0, has_linear) == full, "same picture");
    driver.bad_factor = 0;
    driver.missing = "glClearDepthf";
    fails("a call of the ES part missing", "glClearDepthf is missing", 0);
    driver.missing = "glBlitFramebuffer";
    fails("a call missing", "glBlitFramebuffer is missing", 0);
    driver.missing = "glBlendColor";
    fails("a call of the renderer missing", "glBlendColor is missing", 1);
    driver.missing = NULL;
    check(starts("the real driver again", has_dual, has_linear) == full, "same picture");
    check(!asked_for_3_1, "nothing beyond OpenGL ES 3.0 is asked for");

    SDL_DestroyWindow(win);
    SDL_Quit();
    return failures ? 1 : 0;
}
