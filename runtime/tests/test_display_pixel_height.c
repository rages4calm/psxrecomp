/* "Match display" counts the display's shorter side: a phone held upright
 * reports its long side as the height. The display is a stand-in. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#if defined(PSX_SDL3)
#define SDL_ENABLE_OLD_NAMES   /* as psx_sdl.h includes it */
#define SDL_FUNCTION_POINTER_IS_VOID_POINTER
#include <SDL3/SDL.h>
static SDL_DisplayMode s_mode;
static const SDL_DisplayMode *test_mode(SDL_DisplayID id) { (void)id; return &s_mode; }
static SDL_DisplayID test_display(void) { return 1; }
#define SDL_GetPrimaryDisplay test_display
#else
#include <SDL.h>
static SDL_DisplayMode s_mode;
static int test_mode(int index, SDL_DisplayMode *mode) { (void)index; *mode = s_mode; return 0; }
#endif
#define SDL_GetCurrentDisplayMode test_mode
#include "psx_sdl.h"
#include <assert.h>
#include <stdio.h>

static int lines(int w, int h) {
    s_mode.w = w;
    s_mode.h = h;
    return psx_sdl_display_pixel_height(NULL);
}

int main(void) {
    assert(lines(1920, 1080) == 1080 && lines(3440, 1440) == 1440);
    assert(lines(1440, 3120) == 1440 && lines(1080, 1920) == 1080);
    assert(lines(1024, 1024) == 1024);
    assert(lines(0, 1080) == 0 && lines(1920, 0) == 0);
#if defined(PSX_SDL3)
    s_mode.pixel_density = 2.0f;   /* points: a Retina panel */
    assert(lines(1512, 982) == 1964 && lines(982, 1512) == 1964);
#endif
    puts("display_pixel_height: ok");
    return 0;
}
