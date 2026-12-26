/* What a post-effect chain is told about its picture (gl_postfx.inc), on a real,
 * hidden OpenGL context, driven the way gpu.c drives the renderer.
 *   - a value set with psx_host_set_picture_uniform and u_proj are those of the
 *     picture on screen, though the title is a picture further: two buffers, one
 *     drawing area over both, render thread, native-wide
 *   - a value set with psx_host_set_post_uniform counts at once, as before
 *   - an in-between picture of smooth motion has the linear mix of its two
 *   - input title:<name>: the title's texture reaches the shader, asked for once
 *     per name and picture, with the picture's values at hand; what its GL calls
 *     change is put back; none or 0 leaves the picture alone
 *   - nothing is observed without a chain that needs it
 * Original source-owned scene; no retail payload. */
#define GL_PRESENT_TEST_HOOK(gen) window_hook()
static void window_hook(void);
#define MOTION_FIXTURE_ONLY
#include "test_gl_draw_list_motion.c"

/* The middle of the composed window, and all of it hashed. */
static struct { int n; uint8_t rgb[3]; uint64_t hash; } win_px;
static float win_seq[64];
static void window_hook(void) {
    int w, h;
    SDL_GL_GetDrawableSize(s_win, &w, &h);
    uint8_t *p = (uint8_t *)malloc((size_t)w * h * 3);
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, p);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    memcpy(win_px.rgb, p + ((size_t)(h / 2) * w + w / 2) * 3, 3);
    win_px.hash = fnv(p, (size_t)w * h * 3, 0xcbf29ce484222325ull);
    win_seq[win_px.n++ & 63] = win_px.rgb[0] / 255.0f;
    free(p);
}
static int near_value(int shown, float want) { return abs(shown - (int)(want * 255.0f + 0.5f)) <= 1; }
static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    check(f != NULL, path);
    if (f) { fputs(text, f); fclose(f); }
}

/* The title: a camera value and a projection for picture n. */
static void set_camera(float v) {
    psx_host_set_picture_uniform("u_cam", v, 0, 0, 0);
    fixture_projection = (GtePostfxProjection){ (int)(1000 * v), 160 * 65536, 120 * 65536 };
}
static int s_area_all;          /* the drawing area covers both buffers */
static GpuPictureTap s_tap;
static void draw_tap(int what, int x0, int y0, int x1, int y1) {
    fixture_display.display_x = (uint32_t)BX(s_buf); fixture_display.display_y = (uint32_t)BY(s_buf);
    if (what == GPU_PICTURE_DRAW && s_area_all) s_tap(what, 0, 0, 1023, 511);
    else s_tap(what, x0, y0, x1, y1);
}

/* Shown values against the picture's own, the title being one further. */
static void latched(int wide, int threaded, int all) {
    printf("-- wide %d thread %d area %d\n", wide, threaded, all);
    s_wide_on = wide; s_res = 1; s_buf = 0; s_on = 0; s_deep = 0;
    gl_renderer_step_internal_scale_now(1);
    if (wide) gr_wide_configure(WIDE, OFF); else { gr_wide_disable_target(); gr_wide_configure(0, 0); }
    gl_renderer_set_post_shader("");
    check(fixture_picture_tap == NULL, "no chain: nothing is observed");
    gl_renderer_set_post_shader("pp_values.pfx");
    check(gl_renderer_post_shader_loaded() && fixture_picture_tap, "a chain with values: observed");
    s_tap = fixture_picture_tap; fixture_picture_tap = draw_tap;
    s_area_all = all;
    if (threaded) check(gl_renderer_render_thread_start(2) == 1, "render thread started");
    psx_host_set_post_uniform("u_now", 0.1f, 0, 0, 0);
    for (int f = 0; f < 8; ++f) {
        const float mine = 0.30f + 0.05f * (float)f;
        set_camera(mine);
        picture(f * 4);
        set_camera(0.95f);                  /* the next picture's, before this one is shown */
        flip();
        if (f == 5) psx_host_set_post_uniform("u_now", 0.8f, 0, 0, 0);
        vblank();
        if (f < 2) continue;                /* both rectangles were presented by then */
        check(near_value(win_px.rgb[0], mine), "the picture's own value");
        check(near_value(win_px.rgb[1], f >= 5 ? 0.8f : 0.1f), "an immediate value counts at once");
        check(near_value(win_px.rgb[2], 240.0f / (float)(int)(1000 * mine) * 0.25f), "the picture's own projection");
    }
    float v[4] = { 0 };
    check(psx_host_get_post_uniform("u_cam", v) == 1 && v[0] == 0.95f, "outside the callback: the latest");
    check(!psx_host_get_post_uniform("u_proj", v) && !psx_host_get_post_uniform("u_none", v), "no such value");
    /* Drawn without a list: the value at that draw. */
    set_camera(0.4f);
    fixture_picture_tap(GPU_PICTURE_DRAW, BX(s_buf ^ 1), BY(s_buf ^ 1), BX(s_buf ^ 1) + W - 1, BY(s_buf ^ 1) + H - 1);
    set_camera(0.95f);
    flip(); vblank();
    if (!all) check(near_value(win_px.rgb[0], 0.4f), "drawn outside a list");
    /* The same name set the other way: at once again. */
    const int shown = win_px.n;
    vblank();
    check(win_px.n == shown, "an unchanged picture is not drawn again");
    set_camera(0.3f);
    picture(40);
    psx_host_set_post_uniform("u_cam", 0.6f, 0, 0, 0);
    flip(); vblank();
    check(win_px.n == shown + 1 && near_value(win_px.rgb[0], 0.6f), "the last call decides which kind it is");
    if (threaded) gl_renderer_render_thread_stop();
    gl_renderer_set_post_shader("pp_plain.pfx");
    check(fixture_picture_tap == NULL, "a chain without values: nothing is observed");
    gl_renderer_set_post_shader("");
}

/* Smooth motion: as drawn, half way, as drawn. */
static void mixed(int wide, int threaded) {
    printf("-- smooth motion, wide %d thread %d\n", wide, threaded);
    s_wide_on = wide; s_res = 1; s_buf = 0;
    if (wide) gr_wide_configure(WIDE, OFF); else { gr_wide_disable_target(); gr_wide_configure(0, 0); }
    gl_renderer_set_post_shader("pp_values.pfx");
    if (threaded) check(gl_renderer_render_thread_start(2) == 1, "render thread started");
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_60);
    psx_mod_draw_interpolation_config(0, 0, 0);
    psx_draw_list_vblank(0);
    for (int f = 0; f < 6; ++f) {
        set_camera(0.2f + 0.1f * (float)f);
        picture(f * 10);
        set_camera(0.95f);
        const int n = win_px.n;
        vblank(); vblank();                 /* the picture before it, then half way to it */
        if (f >= 4) {
            const float before = 0.1f + 0.1f * (float)f;
            printf("shown %.3f %.3f\n", win_seq[n & 63], win_seq[(n + 1) & 63]);
            check(win_px.n == n + 2, "two pictures reached the window");
            check(fabsf(win_seq[n & 63] - before) < 0.006f, "as drawn: its own value");
            check(fabsf(win_seq[(n + 1) & 63] - before - 0.05f) < 0.006f, "half way: the mix");
        }
        flip();
    }
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_OFF);
    psx_draw_list_vblank(0);
    if (threaded) gl_renderer_render_thread_stop();
    gl_renderer_set_post_shader("");
}

/* The title's texture: drawn into its own framebuffer with everything changed. */
typedef void (APIENTRY *GenSamplers)(GLsizei, GLuint *);
typedef void (APIENTRY *SamplerParam)(GLuint, GLenum, GLint);
static struct { int calls, none, wreck, bad; GLuint tex, fbo, sampler; char names[128]; int w, h; float cam, proj; } T;
static unsigned title_texture(const char *name, int w, int h, void *ctx) {
    float v[4] = { 0 };
    check(ctx == &T, "the title's own pointer");
    ++T.calls; T.w = w; T.h = h;
    if (strlen(T.names) + strlen(name) + 2 < sizeof T.names) { strcat(T.names, name); strcat(T.names, " "); }
    T.cam = psx_host_get_post_uniform("u_cam", v) ? v[0] : -1;
    T.proj = psx_host_get_post_uniform("u_proj", v) ? v[0] : -1;
    if (T.none && !strcmp(name, "models")) return 0;
    if (!T.tex) {
        glGenTextures(1, &T.tex);
        glBindTexture(GL_TEXTURE_2D, T.tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        p_glGenFramebuffers(1, &T.fbo);
        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, T.fbo);
        p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER, PSXGL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, T.tex, 0);
    }
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, T.fbo);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(T.cam, 0.5f, 0.25f, 1); glClear(GL_COLOR_BUFFER_BIT);
    if (T.wreck) {
        static const GLenum on[] = { GL_BLEND, GL_DEPTH_TEST, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_CULL_FACE, 0x8037, 0x809E };
        for (size_t i = 0; i < sizeof on / sizeof *on; ++i) glEnable(on[i]);
        glViewport(1, 1, 2, 2); glScissor(0, 0, 1, 1); glColorMask(0, 0, 0, 0); glDepthMask(0);
        glDepthFunc(GL_NEVER); glClearDepth(0.25); glClearStencil(3); glStencilFunc(GL_NEVER, 1, 1);
        p_glUseProgram(0); p_glBindVertexArray(0); p_glBindBuffer(PSXGL_ARRAY_BUFFER, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 8); glPixelStorei(PSXGL_UNPACK_ROW_LENGTH, 7); glPixelStorei(0x0CF3, 2);
        const PfxBindSampler bind = (PfxBindSampler)SDL_GL_GetProcAddress("glBindSampler");
        if (!T.sampler) {
            ((GenSamplers)SDL_GL_GetProcAddress("glGenSamplers"))(1, &T.sampler);
            ((SamplerParam)SDL_GL_GetProcAddress("glSamplerParameteri"))(T.sampler, 0x884C /* COMPARE_MODE */, 0x884E);
        }
        for (GLuint i = 0; i < 8; ++i) {
            p_glActiveTexture(PSXGL_TEXTURE0 + i); glBindTexture(GL_TEXTURE_2D, T.tex); bind(i, T.sampler);
        }
    }
    return T.tex;
}
static void title_input(int threaded) {
    printf("-- title texture, thread %d\n", threaded);
    s_wide_on = 0; s_res = 1; s_buf = 0;
    gr_wide_disable_target(); gr_wide_configure(0, 0);
    memset(&T, 0, sizeof T);
    gl_renderer_set_post_shader("pp_values.pfx");
    psx_host_set_post_texture_cb(title_texture, &T);
    if (threaded) check(gl_renderer_render_thread_start(2) == 1, "render thread started");
    for (int f = 0; f < 3; ++f) { set_camera(0.3f); picture(0); flip(); vblank(); }
    check(T.calls == 0, "a chain that reads none: not asked");
    gl_renderer_set_post_shader("");
    vblank(); flip(); vblank();
    if (threaded) rt_drain();
    const uint64_t plain = win_px.hash;
    gl_renderer_set_post_shader("pp_title.pfx");
    check(gl_renderer_post_shader_loaded(), "a chain with title textures loads");
    for (T.wreck = 0; T.wreck < 2; ++T.wreck) {
        for (int f = 0; f < 4; ++f) {
            const float mine = 0.2f + 0.1f * (float)f;
            set_camera(mine); picture(0); set_camera(0.95f); flip();
            T.calls = 0; T.names[0] = 0;
            vblank();
            if (threaded) rt_drain();
            if (f < 2) continue;
            check(T.calls == 2 && !strcmp(T.names, "sun models "), "asked once per name and picture");
            check(T.w == 640 && T.h == 480, "the size of the game picture");
            check(fabsf(T.cam - mine) < 1e-6f && fabsf(T.proj - 240.0f / (float)(int)(1000 * mine)) < 1e-6f,
                  "the callback knows the picture's values");
            check(near_value(win_px.rgb[0], mine) && near_value(win_px.rgb[1], 0.5f) && near_value(win_px.rgb[2], mine),
                  "the shader reads the title's textures");
        }
    }
    T.wreck = 1;
    /* The renderer draws the next pictures as if nothing had happened. */
    set_camera(0.3f);
    T.none = 1; T.calls = 0;
    picture(0); flip(); vblank();
    if (threaded) rt_drain();
    const uint64_t skipped = win_px.hash;
    gl_renderer_set_post_shader("");
    vblank();
    if (threaded) rt_drain();
    check(T.calls == 2 && skipped == win_px.hash, "a missing texture leaves the picture alone");
    psx_host_set_post_texture_cb(NULL, NULL);
    gl_renderer_set_post_shader("pp_title.pfx");
    vblank();
    if (threaded) rt_drain();
    check(win_px.hash == skipped && T.calls == 2, "without a callback the picture stays as it is");
    (void)plain;
    if (threaded) gl_renderer_render_thread_stop();
    /* Exactly what it was, state by state. */
    gl_renderer_set_post_shader("pp_title.pfx");
    T.none = 0;
    psx_host_set_post_texture_cb(title_texture, &T);
    set_camera(0.3f);
    picture(0); flip(); vblank();
    const PfxBindSampler bind = (PfxBindSampler)SDL_GL_GetProcAddress("glBindSampler");
    PfxTitleState a, b;
    for (int on = 0; on < 2; ++on) {
        PfxStage *st = &s_pfx[PFX_STAGE_USER];
        if (on) { glEnable(GL_BLEND); glEnable(GL_SCISSOR_TEST); glDepthFunc(GL_GREATER); glClearDepth(0.5); glPixelStorei(GL_UNPACK_ALIGNMENT, 2); }
        memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
        pfx_title_state_save(&a, bind != NULL);
        check(pfx_title_textures(st, 640, 480) == 1 && st->title[0] == T.tex, "both textures");
        pfx_title_state_save(&b, bind != NULL);
        check(!memcmp(&a, &b, sizeof a), "the state is what it was");
        glDisable(GL_BLEND); glDisable(GL_SCISSOR_TEST); glDepthFunc(GL_LEQUAL); glClearDepth(1); glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    }
    psx_host_set_post_texture_cb(NULL, NULL);
    gl_renderer_set_post_shader("");
}

int main(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SKIP no video\n"); return 77; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#if defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
    SDL_Window *win = SDL_CreateWindow("Post picture hidden test", 0, 0, 640, 480,
                                       SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win) { fprintf(stderr, "SKIP no window\n"); return 77; }
    gr_set_backend(GR_BACKEND_OPENGL);
    gr_init(vram);
    gr_set_scale(1);
    gl_renderer_set_dynamic_resolution(1);
    gl_renderer_set_swap_interval(0);
    if (!gl_renderer_init_context(win)) { fprintf(stderr, "SKIP no GL context\n"); return 77; }
    write_text("pp_values.glsl", "void main(){ o = vec4(u_cam, u_now, u_proj.x * 0.25, 1.0); }\n");
    write_text("pp_values.pfx", "pfx 1\npass v\n shader pp_values.glsl\n uniform u_cam 0\n uniform u_now 0\n");
    write_text("pp_plain.glsl", "void main(){ o = texelFetch(u_tex, ivec2(gl_FragCoord.xy) - u_org, 0); }\n");
    write_text("pp_plain.pfx", "pfx 1\npass p\n shader pp_plain.glsl\n input u_tex source\n");
    write_text("pp_title.glsl", "void main(){ o = vec4(texture(u_sun, v_uv).rg, texture(u_models, v_uv).r, 1.0); }\n");
    write_text("pp_title.pfx", "pfx 1\npass t\n shader pp_title.glsl\n input u_tex source\n input u_sun title:sun\n"
                               " input u_models title:models\n input u_again title:sun\n");
    for (s_below = 0; s_below < 2; ++s_below)
        for (int threaded = 0; threaded < 2; ++threaded) {
            latched(0, threaded, 0);
            latched(1, threaded, 0);
            latched(0, threaded, 1);
            mixed(0, threaded);
        }
    mixed(1, 1);
    title_input(0);
    title_input(1);
    check(glGetError() == GL_NO_ERROR, "GL errors");
    printf("checks=%d failures=%d\n", checks, failures);
    gl_renderer_shutdown(); SDL_DestroyWindow(win); SDL_Quit();
    return failures ? 1 : 0;
}
