#ifndef PSX_CRASH_SIGNAL_H
#define PSX_CRASH_SIGNAL_H

/* A crash on Linux, macOS and Android. The first line says where, and is
 * written before anything that could fail in a broken process. Then the run
 * report, then whoever had the signal before us: on Android that writes the
 * system's own crash record, with the call stack of every thread. */

#include <stddef.h>
#include <stdint.h>

struct psx_crash_place {
    int signal, code;
    uintptr_t address;       /* what the program tried to reach */
    uintptr_t pc, lr;        /* 0: not known on this system */
    uintptr_t start, end;    /* the program or library this code is in */
};

static inline size_t psx_crash_text(char *out, size_t at, size_t cap, const char *text) {
    while (*text && at < cap) out[at++] = *text++;
    return at;
}

static inline size_t psx_crash_number(char *out, size_t at, size_t cap,
                                      uintptr_t value, unsigned base) {
    char digits[2 * sizeof value + 8];
    size_t n = 0;
    do { digits[n++] = "0123456789abcdef"[value % base]; value /= base; } while (value);
    while (n && at < cap) out[at++] = digits[--n];
    return at;
}

/* An address in our own code as "program+0x..", the number addr2line takes. */
static inline size_t psx_crash_code(char *out, size_t at, size_t cap, const char *name,
                                    uintptr_t address, const struct psx_crash_place *place) {
    const int ours = address >= place->start && address < place->end;
    if (!address) return at;
    at = psx_crash_text(out, at, cap, name);
    at = psx_crash_text(out, at, cap, ours ? "program+0x" : "0x");
    return psx_crash_number(out, at, cap, ours ? address - place->start : address, 16);
}

/* The line, with its line end and without a terminating 0. Returns its length.
 * Uses only its arguments, so a signal handler may call it. */
static inline size_t psx_crash_line(char *out, size_t cap, const struct psx_crash_place *place) {
    size_t at = 0;
    if (!cap) return 0;
    --cap;                   /* for the line end */
    at = psx_crash_text(out, at, cap, "psxrecomp: crash: signal ");
    at = psx_crash_number(out, at, cap, (uintptr_t)place->signal, 10);
    at = psx_crash_text(out, at, cap, place->code < 0 ? " code -" : " code ");
    at = psx_crash_number(out, at, cap,
                          (uintptr_t)(place->code < 0 ? -place->code : place->code), 10);
    at = psx_crash_text(out, at, cap, " address 0x");
    at = psx_crash_number(out, at, cap, place->address, 16);
    at = psx_crash_code(out, at, cap, " pc ", place->pc, place);
    at = psx_crash_code(out, at, cap, " lr ", place->lr, place);
    out[at++] = '\n';
    return at;
}

#if !defined(_WIN32)
#ifdef __cplusplus
extern "C" {
#endif
/* Takes SIGSEGV and SIGABRT. `report` is called after the first line. */
void psx_crash_signals_install(void (*report)(int sig));
#ifdef __cplusplus
}
#endif
#endif

#endif
