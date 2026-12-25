/* A Windows PC whose OpenGL cannot start still gets a picture for the software
 * renderer: the names given to SDL lead past OpenGL. A hidden window, and a
 * file that does not exist for OpenGL's library. */
#include "psx_sdl.h"
#include <stdio.h>
#include <string.h>

int main(void) {
    SDL_SetHint(SDL_HINT_OPENGL_LIBRARY, "no-such-library.dll");
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, PSX_SDL_RENDER_DRIVERS);
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SKIP no video\n"); return 77; }
    SDL_Window *plain = SDL_CreateWindow("hidden", 0, 0, 320, 240, SDL_WINDOW_HIDDEN);
    if (!plain) { fprintf(stderr, "SKIP no window\n"); return 77; }
    SDL_Renderer *renderer = SDL_CreateRenderer(plain, -1, 0);
    int failures = 0;
    if (!renderer) { fprintf(stderr, "FAIL no picture without OpenGL: %s\n", SDL_GetError()); failures++; }
    else printf("without OpenGL: %s\n", SDL_GetRendererName(renderer));
    if (strncmp(PSX_SDL_RENDER_DRIVERS, "opengl", 6)) { fprintf(stderr, "FAIL OpenGL comes first\n"); failures++; }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(plain);
    SDL_Quit();
    return failures ? 1 : 0;
}
