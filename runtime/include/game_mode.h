#pragma once
/* game_mode.h -- console "Game Mode" (Steam Deck Game Mode / gamescope).
 *
 * Under gamescope there is no desktop: the launcher window is an extra screen
 * with mouse-style controls, and a windowed game sits in a fullscreen
 * compositor anyway. Game Mode boots straight into the game, fullscreen, once
 * the player's disc is set up (the first run still shows the launcher so the
 * disc can be picked). Pure policy; the probes stay in main.cpp. */
#ifdef __cplusplus
extern "C" {
#endif

typedef struct PsxGameModeEnv {
    const char *psx_game_mode;      /* PSX_GAME_MODE: "1" on, "0" off, NULL auto */
    const char *xdg_current_desktop;/* "gamescope" in a gamescope session */
    const char *gamescope_display;  /* GAMESCOPE_WAYLAND_DISPLAY */
    const char *steam_gamepad_ui;   /* SteamGamepadUI=1: the active Steam gamepad session */
    int         cli_game_mode;      /* --game-mode: 1, --no-game-mode: 0, else -1 */
} PsxGameModeEnv;

/* 1 when Game Mode applies. Precedence: the command line, then
 * PSX_GAME_MODE, then detection (gamescope or SteamGamepadUI=1).
 * SteamDeck identifies hardware and also exists in Desktop Mode. */
int psx_game_mode_detect(const PsxGameModeEnv *env, const char **why);

/* 1 when an external launcher asks for fullscreen for this run:
 * RECOMPLAUNCHER_MODE is "bigpicture" (its controller mode) and the player's
 * own Fullscreen setting is off. The launcher's other modes ask for nothing. */
int psx_launcher_mode_fullscreen(const char *recomplauncher_mode, int fullscreen);

/* 1 when a restart from the in-game menu must not hand the environment variable
 * `name` on. A cold restart drops a start from a save state or a replay
 * (PSX_LOAD_SLOT, PSX_REPLAY_FILE), or it would repeat every time. Without a
 * fullscreen mode of this run (fullscreen_run 0) the player's own choice
 * counts, and RECOMPLAUNCHER_MODE would overrule a chosen window. */
int psx_restart_drops_env(const char *name, int cold, int fullscreen_run);

#ifdef __cplusplus
}
#endif
