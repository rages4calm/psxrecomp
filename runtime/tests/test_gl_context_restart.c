/* A GL context the driver took away (Android, while the app is off the screen)
 * and its replacement, on a real, hidden OpenGL context: the guest's VRAM is
 * the same right after, the same scene gives the same pixels as before, at
 * 1x / 4x / native-wide, a dynamic-resolution level and the picture a paused
 * game holds stay, with the render thread off and on, whether the old context
 * is healthy or gone. A title's HUD layer and the values its post effects read
 * go on too. And a window whose surface was replaced behind the context:
 * pictures reach it again after gl_renderer_repair_swap. Original source-owned
 * scene; no retail payload. */
#include "psx_sdl.h"
static struct {
    int stale;       /* the context is still on the window's old surface */
    int gone;        /* ... and cannot be made current any more */
    int shown;       /* pictures that reached the window */
    uint64_t ms;
} window;
static bool window_swap(SDL_Window *win) {
    if (window.stale) return SDL_SetError("the surface is not the current one");
    window.shown++;
    return SDL_GL_SwapWindow(win);
}
static int window_make_current(SDL_Window *win, SDL_GLContext ctx) {
    if (ctx && window.gone) return -1;
    if (!ctx) window.stale = 0;
    return SDL_GL_MakeCurrent(win, ctx);
}
#define SDL_GL_SwapWindow window_swap
#undef SDL_GL_MakeCurrent
#define SDL_GL_MakeCurrent window_make_current
#define SDL_GetTicks() window.ms
#define PSX_TEST_SCENE_ONLY
#include "test_gl_dithering.c"

/* The picture a paused game holds: its bytes, and how many pixels are not black. */
static uint64_t held(int *lit) {
    *lit = 0;
    gl_renderer_keep_picture();
    if (!s_hold_kept.px) return 0;
    const size_t n = (size_t)s_hold_kept.w * (size_t)s_hold_kept.h;
    for (size_t i = 0; i < n; i++)
        *lit += s_hold_kept.px[i * 4] || s_hold_kept.px[i * 4 + 1] || s_hold_kept.px[i * 4 + 2];
    return fnv(s_hold_kept.px, n * 4, 0xcbf29ce484222325ull);
}

static int hud_draws;
static void hud(int w, int h, void *ctx) { (void)w; (void)h; ++*(int *)ctx; }
/* One more picture; how many reached the window. */
static int show(int n) {
    const int before = window.shown;
    scene(1, n);
    gl_renderer_present_vram(0, 0, DW, DH, 0, 0);
    return window.shown - before;
}

static void replaced_surface(void) {
    window.ms += 5000;
    check(show(1) == 1, "a picture reaches the window");
    check(gl_renderer_repair_swap() == 1, "nothing to repair");
    window.stale = 1;
    check(show(2) == 0 && show(3) == 0, "no picture reaches a replaced surface");
    check(gl_renderer_repair_swap() == 1 && !window.stale, "the context is on the new surface");
    check(show(4) == 1, "the next picture is seen");
    window.stale = 1;
    show(5);
    window.ms += 500;
    check(gl_renderer_repair_swap() == 1 && window.stale, "not more than once a second");
    window.ms += 500;
    check(gl_renderer_repair_swap() == 1 && !window.stale, "but then again");
    check(show(6) == 1, "the next picture is seen again");

    window.stale = window.gone = 1;
    show(7);
    window.ms += 1000;
    check(gl_renderer_repair_swap() == 0, "a context that is gone is reported");
    window.gone = 0;
    check(gl_renderer_restart_context() == 1, "and made again");
    gl_renderer_restage_vram_after_savestate();
    static uint16_t before[1024 * 512];
    gr_vram_transfer_out(0, 0, 1024, 512, before);
    scene(1, 7);
    gr_vram_transfer_out(0, 0, 1024, 512, nat);
    check(memcmp(before, nat, sizeof before) == 0, "with everything drawn until then");
}

#if defined(PSX_GL_ES)
/* A context lost on screen, on a driver that reads 16-bit integers back only as
 * 32-bit ones: nothing is read, and the uploaded textures stay. */
static void nothing_to_read(void) {
    static uint16_t before[1024 * 512];
    scene(1, 0);
    gr_vram_transfer_out(0, 0, 1024, 512, before);
    scene(1, 7);
    s_es_read_u16 = 0;
    SDL_GL_MakeCurrent(s_win, NULL);
    window.stale = 1;
    s_swap_failed = 1;
    window.ms += 1000;
    gl_renderer_repair_swap();
    int changed = 0;
    for (int y = 0; y < 512; y++)
        for (int x = 512; x < 1024; x++) changed += vram[y * 1024 + x] != before[y * 1024 + x];
    check(changed == 0, "a lost context leaves the uploaded textures alone");
    printf("read without a context: %d texture words changed\n", changed);
}
#endif

static unsigned own_texture(const char *name, int w, int h, void *ctx) {
    (void)name; (void)w; (void)h; (void)ctx;
    return 5;
}

int main(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SKIP no video\n"); return 77; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#if defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
    SDL_Window *win = SDL_CreateWindow("Context restart hidden test", 0, 0, 320, 240,
                                       SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win) { fprintf(stderr, "SKIP no window\n"); return 77; }
    gr_set_backend(GR_BACKEND_OPENGL);
    gr_init(vram);
    gr_set_scale(k_test_scale);
    gl_renderer_set_dynamic_resolution(1);
    gl_renderer_set_swap_interval(0);
    if (!gl_renderer_init_context(win)) { fprintf(stderr, "SKIP no GL context\n"); return 77; }
    textures();
    gr_wide_configure(426, 53);
    gl_renderer_set_bloom(0.5f);
    psx_host_set_hud_draw_cb(hud, &hud_draws);
    psx_host_set_post_texture_cb(own_texture, NULL);
    check(psx_host_gl_context_number() == 1, "the first context");
    static uint16_t before[1024 * 512];

    for (int pass = 0; pass < 8; pass++) {
        const int lost = pass & 1, threaded = (pass >> 1) & 1;
        const int level = pass & 4 ? 2 : k_test_scale;   /* the ceiling, or below it */
        char what[80];
        snprintf(what, sizeof what, "%s context, render thread %s, level %dx",
                 lost ? "lost" : "healthy", threaded ? "on" : "off", level);
        if (threaded) check(gl_renderer_render_thread_start(2) == 1, "render thread started");
        check(gl_renderer_step_internal_scale_now(level) == 1, "level set");
        scene(1, 0);
        gl_renderer_present_vram(0, 0, DW, DH, 0, 0);
        const Shot a = shot();
        memcpy(before, nat, sizeof before);
        int lit_a = 0, lit_b = 0;
        gl_renderer_sync_cpu();          /* what leaving the app does */
        const uint64_t held_a = held(&lit_a);
        check(lit_a > 0, "there is a held picture to compare");
        if (!lost) hold_kept_drop();     /* a healthy context keeps it by itself */
        if (lost) {
            /* SDL makes a new context and leaves it current. */
            SDL_GLContext fresh = SDL_GL_CreateContext(win);
            check(fresh && SDL_GL_MakeCurrent(win, fresh) == 0, "replacement context");
        }
        check(gl_renderer_restart_context() == 1, what);
        check(psx_host_gl_context_number() == (uint32_t)pass + 2, "a HUD can tell it is a new context");
        check(fixture_projection_on, "post effects still get the camera's values");
        gl_renderer_restage_vram_after_savestate();
        gl_renderer_invalidate_present();
        gl_renderer_restore_picture();
        check(held(&lit_b) == held_a, "the held picture survives");
        check(gl_renderer_present_hold_last() == 1, "the held picture is shown");
        gr_vram_transfer_out(0, 0, 1024, 512, nat);
        int diff = 0;
        for (int i = 0; i < 1024 * 512; i++) diff += nat[i] != before[i];
        check(diff == 0, "guest VRAM survives");
        check(gr_scale() == level, "level survives");
        check(gl_renderer_dynamic_resolution_ceiling() == k_test_scale, "ceiling survives");
        check(a.wide != 0, "there is a native-wide picture to compare");
        if (threaded) check(gl_renderer_render_thread_start(2) == 1, "render thread starts again");
        scene(1, 0);
        if (threaded) gl_renderer_render_thread_sync("restart");
        const Shot b = shot();
        hud_draws = 0;
        gl_renderer_present_vram(0, 0, DW, DH, 0, 0);
        if (threaded) gl_renderer_render_thread_stop();
        check(hud_draws == 1, "the HUD layer is drawn again");
        check(psx_host_post_texture("t", 1, 1) == 5, "the title's effect textures are asked for again");
        printf("%s: vram words changed=%d, scene native %d hires %d wide %d, held picture lit %d -> %d\n",
               what, diff, a.native == b.native, a.hires == b.hires, a.wide == b.wide, lit_a, lit_b);
        check(same(a, b), "the scene draws the same");
    }
    replaced_surface();
#if defined(PSX_GL_ES)
    nothing_to_read();
#endif
    gl_renderer_shutdown();
    check(psx_host_post_texture("t", 1, 1) == 0, "the end of the session drops the callback");
    SDL_DestroyWindow(win);
    SDL_Quit();
    return failures ? 1 : 0;
}
