/* program_set_lock.h — one running program per saves folder.
 *
 * Each running program keeps the memory cards in memory and writes them back
 * whole, so two of them on one saves folder lose a save. The second one to
 * start must refuse. That is a game started twice, or two programs of a set
 * whose discs boot different programs and share one folder (Resident Evil 2: a
 * Leon exe and a Claire exe).
 *
 * The lock is a file in the saves folder, held open for the life of the
 * process. The operating system releases it when the process ends, however it
 * ends, so a crash never leaves the folder locked. The file stays behind and
 * means nothing by itself.
 */
#ifndef PSXRECOMP_PROGRAM_SET_LOCK_H
#define PSXRECOMP_PROGRAM_SET_LOCK_H

#ifdef __cplusplus
extern "C" {
#endif

#define PSX_PROGRAM_SET_LOCK_NAME ".program-set.lock"

/* Take the lock in `saves_dir`.
 *   1  this process holds it (now, or from an earlier call);
 *   0  another process holds it: refuse to start;
 *  -1  the lock file could not be opened for another reason (read-only
 *      folder, bad path, a file system without locks). Exclusive access to
 *      the cards has not been established. */
int psx_program_set_lock_acquire(const char *saves_dir);

/* The same, but gives a process that holds it `wait_ms` to end: the player
 * closed the game and starts it again at once. */
int psx_program_set_lock_wait(const char *saves_dir, unsigned wait_ms);

/* Let go before this process starts itself again, after its last write to the
 * cards. */
void psx_program_set_lock_release(void);

#ifdef __cplusplus
}
#endif

#endif /* PSXRECOMP_PROGRAM_SET_LOCK_H */
