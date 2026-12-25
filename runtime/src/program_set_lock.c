/* program_set_lock.c — see program_set_lock.h. */

#include "program_set_lock.h"

#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static HANDLE s_lock = INVALID_HANDLE_VALUE;
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>
static int s_lock = -1;
#endif

int psx_program_set_lock_acquire(const char *saves_dir)
{
    char path[1200];
    size_t n;

    if (!saves_dir || !saves_dir[0]) return -1;
    n = strlen(saves_dir);
    if (n + sizeof(PSX_PROGRAM_SET_LOCK_NAME) + 2u > sizeof(path)) return -1;
    snprintf(path, sizeof(path), "%s%s%s", saves_dir,
             (saves_dir[n - 1] == '/' || saves_dir[n - 1] == '\\') ? "" : "/",
             PSX_PROGRAM_SET_LOCK_NAME);

#if defined(_WIN32)
    if (s_lock != INVALID_HANDLE_VALUE) return 1;
    /* The lock is on a byte (past the end, so the file stays readable), not on
     * the open: a backup reading the file is not taken for a running game. The
     * file is not deleted on close: one about to go answers "access denied" to
     * the next start. */
    s_lock = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (s_lock == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_SHARING_VIOLATION ? 0 : -1;
    if (LockFile(s_lock, 0, 1, 1, 0)) return 1;
    {
        const int held = GetLastError() == ERROR_LOCK_VIOLATION;
        CloseHandle(s_lock);
        s_lock = INVALID_HANDLE_VALUE;
        return held ? 0 : -1;
    }
#else
    if (s_lock >= 0) return 1;
    int flags = O_CREAT | O_RDWR;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    s_lock = open(path, flags, 0644);
    if (s_lock < 0) return -1;
    /* A menu relaunch uses execv: the new process must acquire its own lock,
     * not inherit an untracked descriptor that makes it lock itself out. */
    if (fcntl(s_lock, F_SETFD, FD_CLOEXEC) == -1) {
        close(s_lock);
        s_lock = -1;
        return -1;
    }
    if (flock(s_lock, LOCK_EX | LOCK_NB) == 0) return 1;
    {
        const int held = (errno == EWOULDBLOCK);
        close(s_lock);
        s_lock = -1;
        return held ? 0 : -1;
    }
#endif
}

int psx_program_set_lock_wait(const char *saves_dir, unsigned wait_ms)
{
    for (;;) {
        const int result = psx_program_set_lock_acquire(saves_dir);
        const unsigned step = wait_ms < 50u ? wait_ms : 50u;
        if (result != 0 || step == 0) return result;
#if defined(_WIN32)
        Sleep(step);
#else
        const struct timespec pause = { 0, (long)step * 1000000L };
        nanosleep(&pause, NULL);
#endif
        wait_ms -= step;
    }
}

void psx_program_set_lock_release(void)
{
#if defined(_WIN32)
    if (s_lock != INVALID_HANDLE_VALUE) CloseHandle(s_lock);
    s_lock = INVALID_HANDLE_VALUE;
#else
    if (s_lock >= 0) close(s_lock);
    s_lock = -1;
#endif
}
