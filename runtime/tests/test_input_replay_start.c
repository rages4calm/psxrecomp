/* A start that neither records nor replays must not read the whole program
 * file for its hash; a recording or replay does need it. */
#include "../src/input_replay.c"

static int s_hashes;
int psx_running_executable_sha256(uint8_t out[32]) { memset(out, 7, 32); s_hashes++; return 1; }

uint8_t *g_psx_ram;
void (*g_sio_pad_read_hook)(uint16_t *buttons, uint8_t sticks[4], uint8_t type);
int savestate_request_load(int slot) { (void)slot; return 0; }
void sio_set_pad_connected(int slot, int connected) { (void)slot; (void)connected; }
void sio_set_pad_config_capable(int slot, int capable) { (void)slot; (void)capable; }
void sio_request_pad_type(int slot, int type) { (void)slot; (void)type; }

static void set_replay(const char *path)
{
#ifdef _WIN32
    _putenv_s("PSX_X_INPUT_RECORD", "");
    _putenv_s("PSX_X_INPUT_REPLAY", path);
#else
    unsetenv("PSX_X_INPUT_RECORD");
    if (*path) setenv("PSX_X_INPUT_REPLAY", path, 1);
    else unsetenv("PSX_X_INPUT_REPLAY");
#endif
}

int main(void)
{
    set_replay("");
    input_replay_init();
    if (s_hashes || g_input_replay_on) {
        fprintf(stderr, "FAIL: a plain start hashed the program %d times\n", s_hashes);
        return 1;
    }
    s_init = 0;
    set_replay("no-such-recording.ir");
    input_replay_init();
    if (s_hashes != 1 || g_input_replay_on) {
        fprintf(stderr, "FAIL: a replay hashed the program %d times\n", s_hashes);
        return 1;
    }
    puts("PASS: input replay start");
    return 0;
}
