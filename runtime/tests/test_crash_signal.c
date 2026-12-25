/* crash_signal.c: the first line of a crash, then the report, then whoever had
 * the signal before. The line is checked everywhere, the signals where there
 * are any. */
#if defined(__linux__)
#define _GNU_SOURCE
#endif
#include "crash_signal.h"
#include <stdio.h>
#include <string.h>

static int failures;
static void check(int ok, const char *what) {
    if (!ok) { printf("FAIL %s\n", what); failures++; }
}

static void check_line(struct psx_crash_place place, const char *expected) {
    char line[256];
    const size_t length = psx_crash_line(line, sizeof line - 1, &place);
    line[length] = '\0';
    if (strcmp(line, expected)) { printf("FAIL %s  is not %s", line, expected); failures++; }
}

#if !defined(_WIN32)
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

static void say(const char *text) { if (write(2, text, strlen(text)) < 0) _exit(9); }
static void before_us(int sig, siginfo_t *info, void *context) {
    (void)context;
    say(sig == SIGABRT ? "before: abort\n" :
        info->si_addr == (void *)16 ? "before: fault at 16\n" : "before: fault\n");
    _exit(3);
}
static volatile int *nowhere = (volatile int *)16;
static int crash_in_report;
static void report(int sig) {
    say(sig == SIGABRT ? "report: abort\n" : "report: fault\n");
    if (crash_in_report) abort();
}

/* What the child wrote to stderr; it must have ended in before_us. */
static void crash(char *out, size_t cap, void (*how)(void)) {
    int fds[2], status = 0;
    size_t used = 0;
    ssize_t got;
    pid_t child;
    out[0] = '\0';
    if (pipe(fds) != 0) { check(0, "pipe"); return; }
    child = fork();
    if (child == 0) {
        struct sigaction first;
        memset(&first, 0, sizeof first);
        first.sa_sigaction = before_us;
        first.sa_flags = SA_SIGINFO;
        sigaction(SIGSEGV, &first, NULL);
        sigaction(SIGABRT, &first, NULL);
        dup2(fds[1], 2);
        psx_crash_signals_install(report);
        how();
        _exit(0);
    }
    close(fds[1]);
    while (used < cap - 1 && (got = read(fds[0], out + used, cap - 1 - used)) > 0) used += (size_t)got;
    out[used] = '\0';
    close(fds[0]);
    waitpid(child, &status, 0);
    check(WIFEXITED(status) && WEXITSTATUS(status) == 3, "the handler before us ends the program");
}
static void fault(void) { *nowhere = 1; }
static void fault_twice(void) { crash_in_report = 1; *nowhere = 1; }
static void sent(void) { raise(SIGSEGV); }

static void signals(void) {
    char out[1024];
    crash(out, sizeof out, fault);
    check(strstr(out, "psxrecomp: crash: signal 11 code ") == out, "a fault: the line comes first");
    check(strstr(out, "report: fault\nbefore: fault at 16\n") != NULL, "a fault: report, then before us");
#if defined(__linux__) && (defined(__aarch64__) || defined(__x86_64__))
    check(strstr(out, " address 0x10 pc program+0x") != NULL, "a fault: where");
#endif
    crash(out, sizeof out, abort);
    check(strstr(out, "report: abort\nbefore: abort\n") != NULL, "abort: report, then before us");
    crash(out, sizeof out, sent);
    check(strstr(out, "report: fault\nbefore: fault\n") != NULL, "a sent signal: report, then before us");
    crash(out, sizeof out, fault_twice);
    check(strstr(out, "report: fault\nbefore: abort\n") != NULL, "a crash in the report goes before us");
}
#else
static void signals(void) {}
#endif

int main(void) {
    struct psx_crash_place place = { 11, 1, 0x10, 0x5000001234u, 0x4fffffffffu, 0x5000000000u, 0x5000100000u };
    char tight[24];
    check_line(place, "psxrecomp: crash: signal 11 code 1 address 0x10"
                      " pc program+0x1234 lr 0x4fffffffff\n");
    place.signal = 6; place.code = -6; place.address = 0; place.lr = 0; place.pc = place.end;
    check_line(place, "psxrecomp: crash: signal 6 code -6 address 0x0 pc 0x5000100000\n");
    check(psx_crash_line(tight, sizeof tight, &place) == sizeof tight && tight[sizeof tight - 1] == '\n',
          "a line that does not fit is cut");
    signals();
    if (!failures) puts("crash signals: passed");
    return failures != 0;
}
