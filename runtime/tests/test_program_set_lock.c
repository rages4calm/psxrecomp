/* test_program_set_lock.c — two running copies must not share a saves folder.
 *
 * The parent takes the lock in a folder, then starts this same test binary as
 * a child that tries to take it. The child must be refused while the parent
 * lives. A child started on a folder nobody holds must get the lock. A start
 * that comes while the old process is still ending waits for it, and a process
 * that restarts itself lets go before it does.
 *
 *   test_program_set_lock            run the test (uses the working directory)
 *   test_program_set_lock child DIR  exit code = 10 + acquire result
 *   test_program_set_lock hold DIR   hold the lock until DIR/go is there
 */
#include "program_set_lock.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#include <process.h>
#include <windows.h>
#define make_dir(p) _mkdir(p)
#define nap() Sleep(10)
#else
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#define make_dir(p) mkdir((p), 0755)
#define nap() usleep(10000)
#endif

static int s_fails = 0;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); s_fails++; } } while (0)

/* Exit code of `self child dir`, or -1. */
static int run_mode(const char *self, const char *dir, const char *mode)
{
    char cmd[2600];
    int status;
#if defined(_WIN32)
    /* cmd.exe strips one outer pair of quotes; give it one to strip. */
    snprintf(cmd, sizeof(cmd), "\"\"%s\" %s \"%s\"\"", self, mode, dir);
    status = system(cmd);
    return status;
#else
    snprintf(cmd, sizeof(cmd), "\"%s\" %s \"%s\"", self, mode, dir);
    status = system(cmd);
    if (status == -1 || !WIFEXITED(status)) return -1;
    return WEXITSTATUS(status);
#endif
}

static int run_child(const char *self, const char *dir) {
    return run_mode(self,dir,"child");
}

static int file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

static void make_file(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (f) fclose(f);
}

/* The old process of a restart: ends while it holds the lock. */
static int hold(const char *dir)
{
    char path[600];
    if (psx_program_set_lock_acquire(dir) != 1) return 2;
    snprintf(path, sizeof(path), "%s/ready", dir);
    make_file(path);
    snprintf(path, sizeof(path), "%s/go", dir);
    while (!file_exists(path)) nap();
    return 0;
}

static void start_hold(const char *self, const char *dir)
{
#if defined(_WIN32)
    CHECK(_spawnl(_P_NOWAIT, self, "hold-the-lock", "hold", dir, NULL) != -1);
#else
    const pid_t child = fork();
    CHECK(child != -1);
    if (child == 0) {
        execl(self, self, "hold", dir, (char *)NULL);
        _exit(3);
    }
#endif
}

static void test_restart(const char *self)
{
    const char *dir = "program-set-lock-test-restart";
    const char *ready = "program-set-lock-test-restart/ready";
    const char *go = "program-set-lock-test-restart/go";
    int tries;
    make_dir(dir);
    remove(ready);
    remove(go);

    /* The old process is still there: refused at once, and after a wait. */
    start_hold(self, dir);
    for (tries = 0; !file_exists(ready) && tries < 6000; ++tries) nap();
    CHECK(file_exists(ready));
    CHECK(psx_program_set_lock_acquire(dir) == 0);
    CHECK(psx_program_set_lock_wait(dir, 1) == 0);
    /* It ends without a word: the wait gets the lock. */
    make_file(go);
    CHECK(psx_program_set_lock_wait(dir, 60000) == 1);

    /* This process lets go, as before it starts itself again: the new one gets
     * the lock at once, however long this one still lives. */
    CHECK(run_child(self, dir) == 10);
    psx_program_set_lock_release();
    CHECK(run_child(self, dir) == 11);
    psx_program_set_lock_release();   /* nothing held: no harm */
}

int main(int argc, char **argv)
{
    const char *held = "program-set-lock-test-held";
    const char *free_dir = "program-set-lock-test-free";

    if (argc == 3 && strcmp(argv[1], "child") == 0)
        return 10 + psx_program_set_lock_acquire(argv[2]);
    if (argc == 3 && strcmp(argv[1], "hold") == 0)
        return hold(argv[2]);

#ifndef _WIN32
    if (argc == 3 && strcmp(argv[1], "reexec") == 0) {
        if (psx_program_set_lock_acquire(argv[2]) != 1) return 2;
        execl(argv[0],argv[0],"child",argv[2],(char*)NULL);
        return 3;
    }
#endif

    make_dir(held);
    make_dir(free_dir);
    test_restart(argv[0]);

    /* The first program gets the lock; asking again in the same process is
     * still "held by us" (the runtime reaches this code on every session
     * reboot). */
    CHECK(psx_program_set_lock_acquire(held) == 1);
    CHECK(psx_program_set_lock_acquire(held) == 1);

    /* A second process on the same folder is refused: result 0. */
    CHECK(run_child(argv[0], held) == 10);

    /* A folder nobody holds: the child gets it (result 1), and releases it
     * when it exits, so the next child gets it again. */
    CHECK(run_child(argv[0], free_dir) == 11);
    CHECK(run_child(argv[0], free_dir) == 11);

#ifdef _WIN32
    /* Another program that reads the file, and lets nobody write meanwhile, is
     * not a running game; and the file of a running game can be read. */
    {
        HANDLE reader = CreateFileA("program-set-lock-test-free/" PSX_PROGRAM_SET_LOCK_NAME,
                                    GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        CHECK(reader != INVALID_HANDLE_VALUE);
        CHECK(run_child(argv[0], free_dir) == 11);
        CloseHandle(reader);
        reader = CreateFileA("program-set-lock-test-held/" PSX_PROGRAM_SET_LOCK_NAME,
                             GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                             OPEN_EXISTING, 0, NULL);
        CHECK(reader != INVALID_HANDLE_VALUE);
        CloseHandle(reader);
    }
#endif
#ifndef _WIN32
    CHECK(run_mode(argv[0],free_dir,"reexec") == 11);
#endif

    /* No folder, or a folder that does not exist: an error, not "held". */
    CHECK(run_child(argv[0], "program-set-lock-test-missing/nowhere") == 9);

    if (s_fails) {
        fprintf(stderr, "program_set_lock_test: %d check(s) failed\n", s_fails);
        return 1;
    }
    printf("program_set_lock_test: lock held, refused, released and error cases passed\n");
    return 0;
}
