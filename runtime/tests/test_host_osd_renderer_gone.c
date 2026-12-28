/* The software picture's SDL renderer is destroyed and made again (a phone
 * comes back to the game, a rematch) while messages are on the screen: every
 * layer of host_osd.c must show the same pixels on the new renderer. An
 * unattended capture shows none of them, only the game's picture. Software
 * renderer on SDL's dummy video driver; no window appears. */
#include "host_osd.h"
#include "psx_sdl.h"
#include <stdio.h>
#include <stdlib.h>

enum { W = 640, H = 480, STRIP_H = 96 };
#define MENU 0xFF0000C0u
#define STRIP 0xFFC00000u
#define GAME 0xFF00A000u

static uint32_t menu[W * H], strip[W * STRIP_H];
static int menu_on, strip_on, capture_on;
int psx_capture_active(void) { return capture_on; }
int psx_rewind_overlay_image(const uint32_t **p, int *w, int *h) { *p = strip; *w = W; *h = STRIP_H; return strip_on; }
float psx_rewind_slide(void) { return 1.0f; }
int psx_rewind_needs_present(void) { return 0; }
int psx_savestate_menu_needs_present(void) { return 0; }
int psx_host_menu_overlay_image(const uint32_t **p, int *w, int *h) { *p = menu; *w = W; *h = H; return menu_on; }

static SDL_Window *window;
static SDL_Renderer *renderer;
static SDL_Texture *picture;

static void fail(const char *what) {
    fprintf(stderr, "FAIL %s: %s\n", what, SDL_GetError());
    exit(1);
}

/* The renderer and the game's picture, in the order of main.cpp. */
static void make(void) {
    static uint32_t game[W * H];
    for (int i = 0; i < W * H; i++) game[i] = GAME;
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) fail("renderer");
    SDL_RenderSetLogicalSize(renderer, W, H);
    picture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);
    if (!picture) fail("picture");
    SDL_UpdateTexture(picture, NULL, game, W * 4);
}

typedef struct { int menu, strip, white, game; } Seen;

static Seen draw(void) {
    static uint32_t px[W * H];
    Seen n = {0};
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, picture, NULL, NULL);
    host_osd_draw_sdl(renderer);
#if defined(PSX_SDL3)
    SDL_Surface *got = SDL_RenderReadPixels(renderer, NULL);
    if (!got) fail("read back");
    SDL_ConvertPixels(W, H, got->format, got->pixels, got->pitch, SDL_PIXELFORMAT_ARGB8888, px, W * 4);
    SDL_DestroySurface(got);
#else
    if (SDL_RenderReadPixels(renderer, NULL, SDL_PIXELFORMAT_ARGB8888, px, W * 4) != 0) fail("read back");
#endif
    for (int i = 0; i < W * H; i++) {
        const uint32_t v = px[i] | 0xFF000000u;
        n.menu += v == MENU; n.strip += v == STRIP; n.white += v == 0xFFFFFFFFu; n.game += v == GAME;
    }
    SDL_RenderPresent(renderer);
    return n;
}

static void show_all(Seen out[3]) {
    out[0] = draw();                       /* the message and the volume bar */
    strip_on = 1; out[1] = draw(); strip_on = 0;
    menu_on = 1; out[2] = draw(); menu_on = 0;
}

int main(void) {
    int failures = 0;
    for (int i = 0; i < W * H; i++) menu[i] = MENU;
    for (int i = 0; i < W * STRIP_H; i++) strip[i] = STRIP;
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
#if defined(PSX_SDL3)
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) fail("video");
#else
    if (SDL_VideoInit("dummy") != 0) fail("video");
#endif
    window = SDL_CreateWindow("osd", 0, 0, W, H, SDL_WINDOW_HIDDEN);
    if (!window) fail("window");
    make();
    host_osd_push("Saved to slot 1", 24 * 3600 * 1000);
    host_osd_show_volume(50, 24 * 3600 * 1000);
    Seen before[3], after[3];
    show_all(before);
    if (!before[0].white || !before[1].strip || before[2].menu != W * H) fail("the first renderer shows them");
    capture_on = 1;
    show_all(after);
    capture_on = 0;
    for (int i = 0; i < 3; i++)
        if (after[i].game != W * H) {
            fprintf(stderr, "FAIL a capture shows only the game: picture %d has %d of %d\n", i, after[i].game, W * H);
            ++failures;
        }
    /* What a kept texture's address holds next depends on the heap: ask often. */
    for (int round = 0; round < 20; round++) {
        SDL_DestroyTexture(picture);
        host_osd_sdl_renderer_gone();
        SDL_DestroyRenderer(renderer);
        make();
        show_all(after);
        for (int i = 0; i < 3; i++)
            if (before[i].menu != after[i].menu || before[i].strip != after[i].strip ||
                before[i].white != after[i].white || before[i].game != after[i].game) {
                fprintf(stderr, "FAIL renderer %d, picture %d: menu %d of %d, strip %d of %d, text %d of %d, game %d of %d\n",
                        round + 2, i, after[i].menu, before[i].menu, after[i].strip, before[i].strip,
                        after[i].white, before[i].white, after[i].game, before[i].game);
                ++failures;
            }
    }
    host_osd_sdl_renderer_gone();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    if (!failures) puts("host osd: every layer survives a new renderer PASS");
    return failures ? 1 : 0;
}
