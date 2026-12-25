/* crash_signal.c: a crash anywhere but on Windows (crash_signal.h). */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE 1   /* REG_RIP */
#endif
#include "crash_signal.h"

#if !defined(_WIN32)

#include <signal.h>
#include <string.h>
#include <unistd.h>
#if defined(__linux__)
#include <ucontext.h>
/* The linker's names for both ends of this program or library. */
extern const char psx_image_start __asm__("__ehdr_start") __attribute__((visibility("hidden")));
extern const char psx_image_end __asm__("_end") __attribute__((visibility("hidden")));
#endif

static const int kSignals[] = { SIGSEGV, SIGABRT };
static struct sigaction s_previous[sizeof kSignals / sizeof kSignals[0]];
static void (*s_report)(int sig);

static void crash_handler(int sig, siginfo_t *info, void *context) {
    struct psx_crash_place place;
    char line[256];
    const int sent = sig == SIGABRT || info->si_code <= 0 || info->si_code == SI_USER;
    size_t length, i;
    ssize_t written;
    memset(&place, 0, sizeof place);
    place.signal = sig;
    place.code = info->si_code;
    if (!sent) place.address = (uintptr_t)info->si_addr;
#if defined(__linux__)
    place.start = (uintptr_t)&psx_image_start;
    place.end = (uintptr_t)&psx_image_end;
#if defined(__aarch64__)
    place.pc = (uintptr_t)((const ucontext_t *)context)->uc_mcontext.pc;
    place.lr = (uintptr_t)((const ucontext_t *)context)->uc_mcontext.regs[30];
#elif defined(__x86_64__)
    place.pc = (uintptr_t)((const ucontext_t *)context)->uc_mcontext.gregs[REG_RIP];
#endif
#endif
    (void)context;
    length = psx_crash_line(line, sizeof line, &place);
    written = write(STDERR_FILENO, line, length);
    (void)written;

    /* Already now, so that a second crash inside the report goes there too. */
    for (i = 0; i < sizeof kSignals / sizeof kSignals[0]; ++i)
        sigaction(kSignals[i], &s_previous[i], NULL);
    s_report(sig);

    /* A real fault happens again on return, with its own address and
     * registers. abort() does not call a second handler, and a signal that was
     * sent does not come again: send it. */
    if (sent) raise(sig);
}

void psx_crash_signals_install(void (*report)(int sig)) {
    struct sigaction action;
    size_t i;
    s_report = report;
    memset(&action, 0, sizeof action);
    action.sa_sigaction = crash_handler;
    /* ONSTACK: a full stack is a crash too. NODEFER: see above. */
    action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&action.sa_mask);
    for (i = 0; i < sizeof kSignals / sizeof kSignals[0]; ++i)
        sigaction(kSignals[i], &action, &s_previous[i]);
}

#else
typedef int psx_crash_signal_unused;   /* a file with no declaration is not ISO C */
#endif
