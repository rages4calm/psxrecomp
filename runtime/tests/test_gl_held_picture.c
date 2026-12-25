/* The picture a paused game keeps on screen, on a real, hidden OpenGL context:
 * when the window or a picture setting changes meanwhile, it lies where the
 * game's next picture would, the right way up, with the side artwork round it,
 * and psx_host_picture() says where; changed back, it is the first picture
 * again to the byte. For a 4:3 and a wide picture, movies (short, cropped, a
 * replacement of another shape), with the render thread off and on, and after
 * a lost context. Original source-owned scene; no retail payload. */
#define PSX_TEST_SCENE_ONLY
#include "test_gl_dithering.c"

enum { FLAT, PINNED, WIDE, TRIMMED, MOVIE, SHORT_MOVIE, CUT_MOVIE, HD_MOVIE, SOURCES };
static const char *const NAME[SOURCES] = {"4:3", "pinned 4:3", "wide", "trimmed", "movie",
                                          "short movie", "cropped movie", "wide replacement movie"};
/* In a window of 900 x 560. */
static const int SHOWN[SOURCES][2] = {{746, 560}, {746, 560}, {900, 506}, {746, 560}, {746, 560},
                                     {746, 298}, {708, 560}, {900, 450}};
static SDL_Window *s_window;
typedef struct { int w, h, x0, y0, x1, y1, upright; uint64_t bytes; PsxHostPicture at; } Seen;
static Seen s_seen;

/* The window as the player gets it: everything that is not the blue artwork
 * is the picture; its top quarter is red, its left end green. */
static void look(int w, int h, void *ctx) {
    static uint8_t px[1000 * 800 * 4];
    (void)ctx;
    Seen s = { w, h, w, h, -1, -1 };
    if ((size_t)w * (size_t)h * 4 > sizeof px) { check(0, "window too big"); return; }
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t *p = px + ((size_t)y * w + x) * 4;
            if (p[2] > 200 && p[0] < 60 && p[1] < 60) continue;
            if (x < s.x0) s.x0 = x;
            if (x > s.x1) s.x1 = x;
            if (y < s.y0) s.y0 = y;
            if (y > s.y1) s.y1 = y;
        }
    if (s.x1 >= 0) {
        const int pw = s.x1 - s.x0 + 1, ph = s.y1 - s.y0 + 1;
        const uint8_t *top = px + ((size_t)(s.y1 - ph / 10) * w + s.x0 + pw * 3 / 4) * 4;
        const uint8_t *low = px + ((size_t)(s.y0 + ph / 10) * w + s.x0 + pw * 3 / 4) * 4;
        const uint8_t *left = px + ((size_t)(s.y0 + ph / 3) * w + s.x0 + pw / 50) * 4;
        s.upright = top[0] > 150 && top[1] < 60 && low[0] > 80 && low[1] > 80 &&
                    left[1] > 150 && left[0] < 60;
    }
    s.bytes = fnv(px, (size_t)w * h * 4, 0xcbf29ce484222325ull);
    s_seen = s;
}

static uint32_t s_movie[320 * 240];
static void draw_scene(void) {
    static const uint8_t blue[4] = {0, 0, 255, 255};
    gl_renderer_set_bezel(blue, 1, 1);
    gr_set_draw_area(0, 0, DW - 1, DH - 1);
    gr_wide_set_target(0);
    gr_fill_rect(0, 0, DW, DH, 0x4210);
    gr_wide_clear(0, 0, DH, 0x4210);
    gr_wide_clear_margins(0, 0, DH, 0x0320, 3);
    gr_draw_flat_rect(0, 0, 40, DH, 0x0320);
    gr_draw_flat_rect(0, 0, DW, 60, 0x0019);
    gl_renderer_render_thread_frame_boundary();
}
static void show(int source) {
    if (source == WIDE) check(gl_renderer_present_wide_fbo(0, 0, DH, 0) == 1, "wide picture");
    else if (source <= PINNED) gl_renderer_present_vram(0, 0, DW, DH, 0, source == PINNED);
    else if (source == TRIMMED) {
        gl_renderer_set_picture_origin(0, 8);
        gl_renderer_present_vram(0, 8, DW, DH - 16, 0, 1);
        gl_renderer_set_picture_origin(0, 0);
    } else if (source == HD_MOVIE) {
        static uint8_t rgba[64 * 32 * 4];
        for (int i = 0; i < 64 * 32; i++) {
            const uint32_t c = s_movie[(i / 64 * 240 / 32) * 320 + i % 64 * 5];
            rgba[i * 4] = (uint8_t)(c >> 16); rgba[i * 4 + 1] = (uint8_t)(c >> 8);
            rgba[i * 4 + 2] = (uint8_t)c; rgba[i * 4 + 3] = 255;
        }
        const FmvHdImage hd = { .rgba = rgba, .w = 64, .h = 32, .serial = 1 };
        present_fmv_hd(&hd, 320, 240);
    } else {
        const int h = source == SHORT_MOVIE ? 128 : 240;
        static uint32_t band[320 * 240];
        for (int y = 0; y < h; y++) memcpy(band + y * 320, s_movie + y * 240 / h * 320, 320 * 4);
        gl_renderer_present(band, 320, h, 0, 1, source == CUT_MOVIE ? 304 : 0, 0, 0, 0, 0, 0, 0, 0);
    }
    gl_renderer_render_thread_sync("held picture");
}
static Seen held(void) {
    memset(&s_seen, 0, sizeof s_seen);
    check(gl_renderer_present_hold_last() == 1, "a paused game has a picture");
    gl_renderer_render_thread_sync("held picture");
    Seen s = s_seen;
    if (!psx_host_picture(&s.at)) check(0, "the picture's place is known");
    return s;
}
static int near_enough(float a, float b) { return a > b - 0.01f && a < b + 0.01f; }
static void compare(int source, const char *what) {
    char line[160];
    const Seen h = held();
    gl_renderer_invalidate_present();
    show(source);
    Seen n = s_seen;
    check(psx_host_picture(&n.at) == 1, "the live picture's place is known");
    const int box = h.x0 == n.x0 && h.y0 == n.y0 && h.x1 == n.x1 && h.y1 == n.y1;
    const int place = memcmp(&h.at, &n.at, sizeof n.at) == 0 &&
        near_enough(n.at.x, (float)n.x0) && near_enough(n.at.w, (float)(n.x1 - n.x0 + 1)) &&
        near_enough(n.at.y, (float)(n.h - 1 - n.y1)) && near_enough(n.at.h, (float)(n.y1 - n.y0 + 1));
    snprintf(line, sizeof line, "%s, %s: held %dx%d at %d,%d%s, next %dx%d at %d,%d%s", NAME[source], what,
             h.x1 - h.x0 + 1, h.y1 - h.y0 + 1, h.x0, h.y0, h.upright ? "" : " (wrong way round)",
             n.x1 - n.x0 + 1, n.y1 - n.y0 + 1, n.x0, n.y0, place ? "" : ", place wrong");
    check(box && place && h.upright && n.upright, line);
}
static void size(int w, int h) { SDL_SetWindowSize(s_window, w, h); SDL_PumpEvents(); }

static void picture(int source) {
    const int wide = source == WIDE;
    gl_renderer_set_display_aspect(wide ? 16 : 4, wide ? 9 : 3);
    size(900, 560);
    gl_renderer_invalidate_present();
    show(source);
    const Seen first = s_seen, same_again = held();
    check(first.upright && first.x1 - first.x0 + 1 == SHOWN[source][0] &&
          first.y1 - first.y0 + 1 == SHOWN[source][1], NAME[source]);
    check(same_again.bytes == first.bytes, "nothing changed: the same picture");

    gl_renderer_set_integer_scaling(1); compare(source, "whole steps on");
    gl_renderer_set_integer_scaling(0); compare(source, "whole steps off");
    size(700, 700); compare(source, "a tall window");
    size(960, 400); compare(source, "a flat window");
    gl_renderer_set_integer_scaling(1); size(700, 560); compare(source, "whole steps, a smaller window");
    gl_renderer_set_integer_scaling(0); size(900, 560);
    if (!wide) {
        gl_renderer_set_base_aspect(8, 7); gl_renderer_set_display_aspect(8, 7);
        compare(source, "another picture shape");
        gl_renderer_set_base_aspect(16, 9); gl_renderer_set_display_aspect(16, 9);
        compare(source, "stretched to 16:9");
        PsxHostPicture at;
        check(psx_host_picture(&at) && at.x == 0.f && at.w == (source == CUT_MOVIE ? 855.f : 900.f),
              "stretched: the pointer's picture too");
        check(source == CUT_MOVIE || (s_seen.x0 == 0 && s_seen.x1 == 899), "stretched: the full width");
        gl_renderer_set_base_aspect(4, 3); gl_renderer_set_display_aspect(4, 3);
    } else {
        gl_renderer_set_display_aspect(4, 3);
        check(held().bytes == s_seen.bytes && s_seen.x1 - s_seen.x0 + 1 == SHOWN[WIDE][0] && s_seen.upright,
              "wide switched off: the wide picture is not squeezed");
        gl_renderer_set_display_aspect(16, 9);
    }
    if (source == PINNED || source == MOVIE) {
        gl_renderer_set_display_aspect(16, 9);
        gl_renderer_invalidate_present(); show(source);
        gl_renderer_set_fixed_frame(53, 426); compare(source, "fixed frame on");
        gl_renderer_set_fixed_frame(0, 0); compare(source, "fixed frame off");
        gl_renderer_set_display_aspect(4, 3);
    }

    /* There and back: never a copy of a copy. */
    gl_renderer_invalidate_present();
    show(source);
    const Seen before = s_seen;
    gl_renderer_set_integer_scaling(1); held();
    size(640, 640); held();
    gl_renderer_set_integer_scaling(0); size(900, 560);
    check(held().bytes == before.bytes, "changed back: the first picture again");
    gl_renderer_set_post_gamma(1.2f);
    check(held().bytes == before.bytes, "another brightness: still a picture");
    gl_renderer_set_post_gamma(1.0f);

    /* A context the driver took away in the pause. */
    gl_renderer_keep_picture();
    check(gl_renderer_restart_context() == 1, "new context");
    gl_renderer_present_blank();
    draw_scene();   /* the game's next frame, the artwork too */
    gl_renderer_invalidate_present();
    gl_renderer_restore_picture();
    size(640, 640);
    const Seen lost = held();
    show(source);
    check(lost.upright && lost.x0 == s_seen.x0 && lost.y0 == s_seen.y0 && lost.x1 == s_seen.x1 &&
          lost.y1 == s_seen.y1, "after a lost context, in another window");
}

int main(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SKIP no video\n"); return 77; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#if defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
    s_window = SDL_CreateWindow("Held picture hidden test", 0, 0, 900, 560,
                                SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
    if (!s_window) { fprintf(stderr, "SKIP no window\n"); return 77; }
    gr_set_backend(GR_BACKEND_OPENGL);
    gr_init(vram);
    gr_set_scale(1);
    gl_renderer_set_swap_interval(0);
    if (!gl_renderer_init_context(s_window)) { fprintf(stderr, "SKIP no GL context\n"); return 77; }
    psx_host_overlay_set_draw_cb(look, NULL);
    PsxHostPicture none;
    check(psx_host_picture(&none) == 0, "no picture yet");

    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++)
            s_movie[y * 320 + x] = y < 60 ? 0xffc80000u : x < 40 ? 0xff00c800u : 0xff808080u;
    gr_wide_configure(426, 53);
    draw_scene();

    for (int threaded = 0; threaded < 2; threaded++) {
        if (threaded) check(gl_renderer_render_thread_start(2) == 1, "render thread started");
        for (int source = 0; source < SOURCES; source++) picture(source);
        if (threaded) gl_renderer_render_thread_stop();
    }

    /* What the numbers mean: the display's own column and line. */
    PsxHostPicture p;
    size(900, 560);
    gl_renderer_set_display_aspect(16, 9); show(WIDE);
    check(psx_host_picture(&p) && p.column == -53.f && p.columns == 426.f && p.line == 0.f &&
          p.lines == 240.f, "a wide view starts left of the display");
    gl_renderer_set_display_aspect(4, 3); show(TRIMMED);
    check(psx_host_picture(&p) && p.column == 0.f && p.columns == 320.f && p.line == 8.f &&
          p.lines == 224.f, "a trimmed picture starts below the first line");
    show(CUT_MOVIE);
    check(psx_host_picture(&p) && p.columns == 304.f, "a cropped movie shows its first columns");
    gl_renderer_set_cpu_wide_shutter(65536u, 53, 426);
    static uint32_t doubled[852 * 480];
    gl_renderer_present(doubled, 852, 480, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    check(psx_host_picture(&p) && p.column == -53.f && p.columns == 426.f && p.lines == 240.f,
          "a wide picture read back at twice the size");
    gl_renderer_present_blank();
    check(psx_host_picture(&p) == 0, "a blank screen has no picture");
    check(gl_renderer_present_hold_last() == 1 && psx_host_picture(&p) == 0, "a held blank screen neither");
    printf("held picture: checks=%d failures=%d\n", checks, failures);
    gl_renderer_shutdown();
    SDL_DestroyWindow(s_window);
    SDL_Quit();
    return failures ? 1 : 0;
}
