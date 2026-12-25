/* host_android.c on a computer: the log file, and leaving the app and coming back, with SDL's
 * real event watchers and scripted events. The renderer must never be made
 * again inside a watcher: SDL holds a lock there that Android's own thread
 * needs while it holds the one the renderer waits for. */
#include "psx_sdl.h"
#include "gpu_gl_renderer.h"
#include "psx_fiber.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;
static void check(int ok, const char *what) {
    if (!ok) { fprintf(stderr, "FAIL %s\n", what); failures++; }
}

/* What SDL_PumpEvents finds in Android's queue: one call for each part. */
static const char *script = "";
static int in_sdl;
static void push(Uint32 type) {
    SDL_Event event;
    SDL_zero(event);
    event.type = type;
    SDL_PushEvent(&event);
}
static void pump(void) {
    in_sdl = 1;
    for (; *script && *script != ','; ++script)
        switch (*script) {
        case 'p': push(SDL_EVENT_WILL_ENTER_BACKGROUND); push(SDL_EVENT_DID_ENTER_BACKGROUND); break;
        case 'l': push(SDL_EVENT_RENDER_DEVICE_RESET); break;
        case 'r': push(SDL_EVENT_WILL_ENTER_FOREGROUND); push(SDL_EVENT_DID_ENTER_FOREGROUND); break;
        case 'd': push(SDL_EVENT_QUIT); push(SDL_EVENT_TERMINATING); break;
        default: break;
        }
    if (*script) ++script;
    in_sdl = 0;
}
static bool poll_event(SDL_Event *event) {
    pump();
    return SDL_PeepEvents(event, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0;
}
#define SDL_PumpEvents pump
#define SDL_PollEvent poll_event

static int swap_ok = 1;
int gl_renderer_repair_swap(void) { const int ok = swap_ok; swap_ok = 1; return ok; }
void psx_fiber_use_stack_memory(void *memory, size_t size) { (void)memory; (void)size; }
int __android_log_write(int level, const char *tag, const char *text) {
    (void)level; (void)tag; (void)text;
    return 1;
}
#if defined(_WIN32)
#include <windows.h>
#include <io.h>
#define pipe(fds) _pipe(fds, 65536, _O_BINARY)
#define mkdir(path, mode) (CreateDirectoryA(path, NULL) ? 0 : -1)
#define rename(from, to) (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) ? 0 : -1)
#endif
#define LOG_FILE_LIMIT 8192
#define SDL_SendAndroidMessage(command, param) ((void)(command), (void)(param), false)
#define __ANDROID__ 1
#include "../src/host_android.c"

static char calls[64];
static const char *during = "";   /* what happens while the picture is made again */
static void note(char what) { const size_t n = strlen(calls); if (n + 1 < sizeof calls) calls[n] = what; }
static void left(void) {
    check(in_sdl, "the app leaves before SDL puts the picture away");
    note('b');
}
static void back(int context_lost) {
    check(!in_sdl, "the picture is made again after SDL has let go");
    note(context_lost ? 'F' : 'f');
    if (*during) {               /* SDL_GL_CreateContext pumps by itself */
        const char *was = script;
        script = during;
        during = "";
        while (*script) pump();
        script = was;
        psx_android_pump_events();   /* and so may anything else */
    }
}
static void expect(int poll, const char *events, const char *wanted) {
    SDL_Event event;
    memset(calls, 0, sizeof calls);
    script = events;
    if (poll) while (psx_android_poll_event(&event)) { }
    else psx_android_pump_events();
    if (strcmp(calls, wanted) || *script) {
        fprintf(stderr, "FAIL %s \"%s\": \"%s\", expected \"%s\"\n",
                poll ? "poll" : "pump", events, calls, wanted);
        failures++;
    }
}

/* One run of the game: `lines` numbered lines through the log's own thread. */
static char logged[2 * LOG_FILE_LIMIT];
static const char *run(const char *name, int lines) {
    int fds[2];
    FILE *file;
    pthread_t thread;
    if (pipe(fds) != 0) { check(0, "pipe"); return ""; }
    pthread_create(&thread, NULL, log_thread, (void *)(intptr_t)fds[0]);
    for (int i = 0; i < lines; i++) {
        char line[64];
        const int n = snprintf(line, sizeof line, "%s line %06d\n", name, i);
        if (write(fds[1], line, (unsigned)n) != n) check(0, "write");
    }
    close(fds[1]);
    pthread_join(thread, NULL);
    memset(logged, 0, sizeof logged);
    file = fopen("host_android_logs/game.log", "rb");
    if (file) { if (!fread(logged, 1, sizeof logged - 1, file)) logged[0] = 0; fclose(file); }
    return logged;
}
static void log_file(void) {
    static const char *const files[] = { "host_android_logs/game.log", "host_android_logs/game-previous.log" };
    char old[64] = "";
    const char *text, *cut;
    FILE *file;
    int whole = 1;
    remove(files[0]); remove(files[1]); rmdir("host_android_logs");
    check(!*run("unnamed", 3), "no file without a name");
    psx_android_log_file(files[0]);
    check(!strcmp(run("first", 2), "first line 000000\nfirst line 000001\n"), "every line, in a new folder");
    text = run("second", 5000);
    check(strlen(text) > LOG_FILE_LIMIT / 2 && strlen(text) <= LOG_FILE_LIMIT, "the file stays small");
    check(!strncmp(text, "second line 000000\n", 19), "it has the start");
    check(strlen(text) > 19 && !strcmp(text + strlen(text) - 19, "second line 004999\n"), "and the end");
    cut = strstr(text, "\n[...]\n");
    check(cut && !strstr(cut + 7, "[...]"), "one mark where lines are missing");
    for (const char *line = text; *line; ) {
        const char *end = strchr(line, '\n');
        if (!end || (strncmp(line, "second line ", 12) && strncmp(line, "[...]\n", 6)) || end - line > 18) { whole = 0; break; }
        line = end + 1;
    }
    check(whole, "whole lines only");
    file = fopen(files[1], "rb");
    if (file) { if (!fread(old, 1, sizeof old - 1, file)) old[0] = 0; fclose(file); }
    check(!strcmp(old, "first line 000000\nfirst line 000001\n"), "the run before is kept");
    remove(files[0]); remove(files[1]); rmdir("host_android_logs");
}

int main(void) {
    log_file();
    check(SDL_Init(SDL_INIT_EVENTS) == 0, "SDL events");
    psx_android_lifecycle(left, back);
    for (int poll = 0; poll < 2; poll++) {
        expect(poll, "", "");
        expect(poll, "r", "");              /* the first start */
        expect(poll, "p,r", "bf");
        expect(poll, "p,,r", "bf");
        expect(poll, "p,lr", "bF");
        expect(poll, "p,lrp,r", "bF");      /* away again before it is filled */
        expect(poll, "p,r", "bf");          /* the loss is not remembered */
        during = "p,r";
        expect(poll, "p,lr", "bFf");        /* away while it is made */
        during = "p,lr";
        expect(poll, "p,lr", "bFF");
        swap_ok = 0;
        expect(poll, "", "F");              /* lost while it was on the screen */
    }
    swap_ok = 0;
    expect(1, "p,lrd", "b");                /* closed: nothing is made again */
    SDL_Quit();
    if (!failures) puts("PASS: the log file, leaving the app and coming back");
    return failures ? 1 : 0;
}
