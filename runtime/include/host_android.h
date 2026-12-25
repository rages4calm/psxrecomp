#ifndef PSX_HOST_ANDROID_H
#define PSX_HOST_ANDROID_H

/* What differs when the runtime is an Android library (libmain.so) that SDL's
 * SDLActivity loads, instead of a program the system starts (docs/ANDROID.md).
 * Empty on every other system. */
#if defined(__ANDROID__)

#include "psx_sdl.h"
#include <dlfcn.h>
#include <string.h>

/* The file this code was loaded from. /proc/self/exe is Android's own process
 * host there, the same for every app. A library mapped straight out of the
 * package is named "<package>.apk!/lib/..."; the package is the file. */
static inline int psx_android_program_file(char *out, size_t cap) {
    static const char here = 0;
    Dl_info info;
    size_t n;
    const char *inside;
    if (!out || !cap) return 0;
    out[0] = '\0';
    if (!dladdr(&here, &info) || !info.dli_fname) return 0;
    inside = strstr(info.dli_fname, "!/");
    n = inside ? (size_t)(inside - info.dli_fname) : strlen(info.dli_fname);
    if (n == 0 || n >= cap) return 0;
    memcpy(out, info.dli_fname, n);
    out[n] = '\0';
    return 1;
}

#ifdef __cplusplus
extern "C" {
#endif

/* Run the game on a thread of its own and return what it returns. SDL's has
 * the 1 MB stack Android gives every app thread; the game needs what the
 * desktop builds have, and its guest threads' stacks (psx_fiber.h) as well. */
int psx_android_run(int (*game)(int argc, char **argv), int argc, char **argv);

/* Send stdout and stderr to the system log (tag "psxrecomp"). */
void psx_android_log_start(void);
/* Before psx_android_log_start: write them to this file as well (--log-file).
 * The file of the run before is kept as "<name>-previous.<ending>". */
void psx_android_log_file(const char *path);

/* Leaving the app and coming back. Both run on the thread that polls SDL's
 * events: `background` inside SDL, as the app leaves the screen; `foreground`
 * after SDL has returned, when the app is back, with 1 when the graphics
 * context did not survive. It is also called with 1 when the context is lost
 * on the screen (gl_renderer_repair_swap). */
void psx_android_lifecycle(void (*background)(void), void (*foreground)(int context_lost));
/* SDL_PollEvent / SDL_PumpEvents for that thread. SDL returns once more after
 * it has put the picture away, for a last look at the events; these return
 * only when the picture is back, so nothing is drawn in between. */
int psx_android_poll_event(SDL_Event *event);
void psx_android_pump_events(void);

/* SDLActivity.onUnhandledMessage(PSX_ANDROID_MESSAGE_RESTART, 0): the player
 * chose Restart, and everything is saved. The app starts the game activity
 * again and ends this process; if it does not within five seconds, the game
 * just ends. */
#define PSX_ANDROID_MESSAGE_RESTART 0x8001
void psx_android_request_restart(void);

#ifdef __cplusplus
}
#endif

#endif
#endif
