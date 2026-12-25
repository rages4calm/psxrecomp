/* A title's saved options (game_options.c) survive a start that is left before
 * the game has set them, and a file that cannot be read or written. */
#include "game_options.h"
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(path) _mkdir(path)
#define remove_dir(path) _rmdir(path)
#else
#include <sys/stat.h>
#include <unistd.h>
#define make_dir(path) mkdir(path, 0700)
#define remove_dir(path) rmdir(path)
#endif

static uint8_t ram[16];
uint8_t psx_host_read_byte(uint32_t a) { return ram[a & 15]; }
static uint64_t cycles;
uint64_t psx_get_cycle_count(void) { return cycles; }

static const uint32_t addr[2] = { 0x80100000u, 0x80100002u };
static const uint8_t size[2] = { 1, 1 };
static const char *const name[2] = { "sound_mode", "vibration" };
static const int32_t lo[2] = { 0, 0 }, hi[2] = { 2, 1 };
static const char *path = "game options test.options";
static int failures;

static void start(void) {
    memset(ram, 0, sizeof ram);
    game_options_configure(path, addr, size, name, lo, hi, 2);
}
static void init_store(int i) { ram[addr[i] & 15] = (uint8_t)psx_game_option_store(addr[i], 1); }
static void expect_next_start(int sound, int vibration, const char *what) {
    start();
    init_store(0);
    init_store(1);
    if (ram[0] == sound && ram[2] == vibration) return;
    fprintf(stderr, "FAIL %s: %d,%d instead of %d,%d\n", what, ram[0], ram[2], sound, vibration);
    ++failures;
}
/* The player chose 2 and 1 in the last session. */
static void chosen(void) {
    remove(path);
    start();
    init_store(0);
    init_store(1);
    ram[0] = 2;
    game_options_save_now();
}

int main(void) {
    FILE *f;
    remove_dir(path);

    chosen();
    expect_next_start(2, 1, "an ordinary session");

    start();
    game_options_save_now();
    expect_next_start(2, 1, "left before the game set its options");

    chosen();
    start();
    init_store(0);
    game_options_save_now();
    expect_next_start(2, 1, "left between two of the stores");

    chosen();
    start();
    ram[0] = 1;
    game_options_save_now();
    expect_next_start(2, 1, "left while other bytes were there");

    ram[0] = ram[2] = 0;
    game_options_save_now();
    expect_next_start(0, 0, "zeros the player chose");

    chosen();
    start();
    ram[0] = 1;
    game_options_state_loaded();
    game_options_save_now();
    expect_next_start(1, 0, "the options of a loaded save state");

    chosen();
    cycles = 1000;
    start();
    init_store(0);
    init_store(1);
    cycles = 500;
    ram[0] = ram[2] = 0;
    game_options_save_now();
    expect_next_start(2, 1, "left after a rewind to before the options were set");

    /* A second session in the same program, left early; then an ordinary one. */
    chosen();
    ram[0] = 1;
    game_options_session_end();
    memset(ram, 0, sizeof ram);
    game_options_save_now();
    init_store(0);
    init_store(1);
    game_options_session_end();
    expect_next_start(1, 1, "a second session in the same program");

    remove(path);
    start();
    game_options_save_now();
    f = fopen(path, "r");
    if (f) {
        fprintf(stderr, "FAIL a first start that was left early wrote a file\n");
        ++failures;
        fclose(f);
        remove(path);
    }

    /* There, but nothing could open it at the start: it is not replaced. */
    make_dir(path);
    expect_next_start(1, 1, "a file that cannot be opened");
    remove_dir(path);
    f = fopen(path, "w");
    if (f) {
        fputs("sound_mode=2\nvibration=0\n", f);
        fclose(f);
    }
    game_options_save_now();
    expect_next_start(2, 0, "a file that could be opened again later");
    remove(path);

    if (failures) return 1;
    puts("game options: early exits, zeros and unreadable files PASS");
    return 0;
}
