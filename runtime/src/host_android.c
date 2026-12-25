/* host_android.c: the runtime as an Android app's library (host_android.h). */
#include "host_android.h"

#if defined(__ANDROID__)

#include <android/log.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gpu_gl_renderer.h"
#include "psx_fiber.h"

#define LOG_TAG "psxrecomp"

#define GAME_STACK  (64u << 20)   /* as the Windows builds */
#define FIBER_STACK (32u << 20)   /* 1 MB for each guest thread (traps.c) */

struct game_call {
    int (*game)(int, char **);
    int argc;
    char **argv;
    int result;
};

/* The memory stays this function's, below its frame and above the game's. */
static __attribute__((noinline)) void *game_thread(void *arg) {
    struct game_call *call = (struct game_call *)arg;
    char fibers[FIBER_STACK];
    psx_fiber_use_stack_memory(fibers, sizeof fibers);
    call->result = call->game(call->argc, call->argv);
    __asm__ volatile("" : : "r"(fibers) : "memory");
    return NULL;
}

int psx_android_run(int (*game)(int argc, char **argv), int argc, char **argv) {
    struct game_call call = { game, argc, argv, 1 };
    pthread_attr_t attr;
    pthread_t thread;
    int failed;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, (size_t)GAME_STACK + FIBER_STACK);
    failed = pthread_create(&thread, &attr, game_thread, &call);
    pthread_attr_destroy(&attr);
    if (failed) {
        __android_log_write(ANDROID_LOG_ERROR, LOG_TAG, "not enough memory to start the game");
        return 1;
    }
    pthread_join(thread, NULL);
    return call.result;
}

/* The same text in a file of the title's, for a player's problem report. Only
 * the log's own thread touches it. When it is full the start and the newest
 * half stay. */
#ifndef LOG_FILE_LIMIT
#define LOG_FILE_LIMIT (1 << 20)
#endif
static char s_log_path[1024];
static FILE *s_log_file;

void psx_android_log_file(const char *path) {
    if (strlen(path) < sizeof s_log_path) strcpy(s_log_path, path);
}

static void log_file_open(void) {
    char other[sizeof s_log_path + 16];
    char *slash = strrchr(s_log_path, '/'), *dot;
    if (!s_log_path[0]) return;
    if (slash) {
        *slash = '\0';
        mkdir(s_log_path, 0777);
        *slash = '/';
    }
    dot = strrchr(slash ? slash : s_log_path, '.');
    if (!dot) dot = s_log_path + strlen(s_log_path);
    snprintf(other, sizeof other, "%.*s-previous%s", (int)(dot - s_log_path), s_log_path, dot);
    rename(s_log_path, other);
    s_log_file = fopen(s_log_path, "w+b");
    if (!s_log_file) __android_log_write(ANDROID_LOG_WARN, LOG_TAG, "the log file cannot be written");
}

/* The start of the next line, if one is near. */
static long log_file_line(long at) {
    fseek(s_log_file, at, SEEK_SET);
    for (int n = 1; n <= 1024; ++n)
        if (getc(s_log_file) == '\n') return at + n;
    return at;
}

static void log_file_add(const char *text, size_t length) {
    static char newest[LOG_FILE_LIMIT / 2];
    long size, cut;
    size_t kept;
    if (!s_log_file) return;
    fseek(s_log_file, 0, SEEK_END);
    size = ftell(s_log_file);
    if (size + (long)length > LOG_FILE_LIMIT) {
        const long from = log_file_line(size - (long)sizeof newest);
        fseek(s_log_file, from, SEEK_SET);
        kept = fread(newest, 1, (size_t)(size - from), s_log_file);
        cut = log_file_line(LOG_FILE_LIMIT / 4);
        fseek(s_log_file, cut, SEEK_SET);
        fputs("[...]\n", s_log_file);
        fwrite(newest, 1, kept, s_log_file);
        fflush(s_log_file);
        ftruncate(fileno(s_log_file), ftell(s_log_file));
    }
    fwrite(text, 1, length, s_log_file);
    fflush(s_log_file);
}

/* Android sends an app's stdout and stderr nowhere. Hand each line to the
 * system log instead, where the desktop builds' messages can be read. */
static void *log_thread(void *arg) {
    const int fd = (int)(intptr_t)arg;
    char line[1024];
    size_t used = 0;
    log_file_open();
    for (;;) {
        const ssize_t got = read(fd, line + used, sizeof line - 1 - used);
        size_t start = 0;
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        log_file_add(line + used, (size_t)got);
        used += (size_t)got;
        for (size_t i = 0; i < used; ++i) {
            if (line[i] != '\n') continue;
            line[i] = '\0';
            if (i > start) __android_log_write(ANDROID_LOG_INFO, LOG_TAG, line + start);
            start = i + 1;
        }
        used -= start;
        memmove(line, line + start, used);
        if (used == sizeof line - 1) {   /* one very long line: send it in parts */
            line[used] = '\0';
            __android_log_write(ANDROID_LOG_INFO, LOG_TAG, line);
            used = 0;
        }
    }
    close(fd);
    if (s_log_file) fclose(s_log_file);
    s_log_file = NULL;
    return NULL;
}

void psx_android_log_start(void) {
    static int started;
    int fds[2];
    pthread_t thread;
    if (started) return;
    started = 1;
    if (pipe(fds) != 0) return;
    if (pthread_create(&thread, NULL, log_thread, (void *)(intptr_t)fds[0]) != 0) {
        close(fds[0]);
        close(fds[1]);
        return;
    }
    pthread_detach(thread);
    fflush(stdout);
    fflush(stderr);
    dup2(fds[1], STDOUT_FILENO);
    dup2(fds[1], STDERR_FILENO);
    close(fds[1]);
}

static void (*s_background)(void);
static void (*s_foreground)(int);
static atomic_int s_away, s_returned, s_context_lost, s_ending;
static int s_serving;

/* SDL calls this inside SDL_PumpEvents, before it puts the GL context away
 * and after it has it back. It holds the lock that Android's own thread needs
 * for every message, so the work of coming back waits for serve_return. */
static bool SDLCALL lifecycle_event(void *user, SDL_Event *event) {
    (void)user;
    switch (event->type) {
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        /* A new context that is not filled yet has nothing to save. */
        if (s_background && !s_serving && !s_context_lost) s_background();
        s_away = 1;
        break;
    case SDL_EVENT_RENDER_DEVICE_RESET:
        s_context_lost = 1;
        break;
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        if (s_away) s_returned = 1;
        s_away = 0;
        break;
    case SDL_EVENT_TERMINATING:
        s_ending = 1;
        s_away = 0;
        break;
    case SDL_EVENT_QUIT:          /* closed while away */
        s_away = 0;
        break;
    default:
        break;
    }
    return true;
}

void psx_android_lifecycle(void (*background)(void), void (*foreground)(int context_lost)) {
    s_background = background;
    s_foreground = foreground;
    SDL_AddEventWatch(lifecycle_event, NULL);
}

/* After SDL has returned. The player can leave and come back again meanwhile. */
static void serve_return(void) {
    if (s_serving || s_ending || !s_foreground) return;
    s_serving = 1;
    while (atomic_exchange(&s_returned, 0)) s_foreground(atomic_exchange(&s_context_lost, 0));
    if (!gl_renderer_repair_swap()) s_foreground(1);
    s_serving = 0;
}

void psx_android_pump_events(void) {
    do SDL_PumpEvents(); while (s_away);   /* waits in SDL, not here */
    serve_return();
}

int psx_android_poll_event(SDL_Event *event) {
    const int got = SDL_PollEvent(event) ? 1 : 0;
    if (s_away) psx_android_pump_events();
    else serve_return();
    return got;
}

/* A library cannot start its process again; the app can, and ends this one.
 * The message reaches it on another thread, so give it time before the caller
 * exits. */
void psx_android_request_restart(void) {
    if (s_ending) return;   /* the player closed the app meanwhile */
    if (SDL_SendAndroidMessage(PSX_ANDROID_MESSAGE_RESTART, 0)) SDL_Delay(5000);
    __android_log_write(ANDROID_LOG_WARN, LOG_TAG, "the app did not restart the game");
}

#else
typedef int psx_host_android_unused;   /* a file with no declaration is not ISO C */
#endif
