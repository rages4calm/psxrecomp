/* game_mode: Steam Deck / gamescope detection and its precedence. */
#include "game_mode.h"

#include <stdio.h>
#include <string.h>

static int fails;
static void ok(int c, const char *w) { printf("  %s  %s\n", c ? "ok  " : "FAIL", w); if (!c) fails++; }

int main(void) {
    PsxGameModeEnv e;
    const char *why;
    memset(&e, 0, sizeof e); e.cli_game_mode = -1;
    ok(!psx_game_mode_detect(&e, &why) && !strcmp(why, "desktop"), "desktop: off");
    e.xdg_current_desktop = "gamescope";
    ok(psx_game_mode_detect(&e, &why), "XDG_CURRENT_DESKTOP=gamescope: on");
    e.xdg_current_desktop = "KDE"; e.gamescope_display = "gamescope-0";
    ok(psx_game_mode_detect(&e, &why), "GAMESCOPE_WAYLAND_DISPLAY: on");
    e.gamescope_display = NULL;
    ok(!psx_game_mode_detect(&e, &why), "Deck Desktop Mode without a gamepad session: off");
    e.steam_gamepad_ui = "1";
    ok(psx_game_mode_detect(&e, &why), "SteamGamepadUI=1: on");
    e.steam_gamepad_ui = "0";
    ok(!psx_game_mode_detect(&e, &why), "SteamGamepadUI=0: off");
    e.steam_gamepad_ui = "false";
    ok(!psx_game_mode_detect(&e, &why), "only SteamGamepadUI=1 detects a session");
    e.steam_gamepad_ui = "1"; e.psx_game_mode = "0";
    ok(!psx_game_mode_detect(&e, &why), "PSX_GAME_MODE=0 beats detection");
    e.psx_game_mode = "1"; e.steam_gamepad_ui = NULL;
    ok(psx_game_mode_detect(&e, &why), "PSX_GAME_MODE=1 on a desktop");
    e.cli_game_mode = 0;
    ok(!psx_game_mode_detect(&e, &why), "--no-game-mode beats PSX_GAME_MODE");
    e.cli_game_mode = 1; e.psx_game_mode = "0";
    ok(psx_game_mode_detect(&e, &why) && !strcmp(why, "--game-mode"), "--game-mode wins");
    ok(!psx_game_mode_detect(NULL, &why), "NULL env is safe");
    ok(psx_launcher_mode_fullscreen("bigpicture", 0), "Big Picture: fullscreen for the run");
    ok(!psx_launcher_mode_fullscreen("bigpicture", 1) && !psx_launcher_mode_fullscreen("bigpicture", 2),
       "Big Picture keeps the player's own fullscreen choice");
    ok(!psx_launcher_mode_fullscreen("desktop", 0) && !psx_launcher_mode_fullscreen("", 0) &&
       !psx_launcher_mode_fullscreen(NULL, 0), "any other launcher mode: as set by the player");
    ok(psx_restart_drops_env("RECOMPLAUNCHER_MODE", 0, 0) && psx_restart_drops_env("RECOMPLAUNCHER_MODE", 1, 0),
       "a restart after the player picked a mode: Big Picture does not overrule it");
    ok(!psx_restart_drops_env("RECOMPLAUNCHER_MODE", 0, 1) && !psx_restart_drops_env("RECOMPLAUNCHER_MODE", 1, 1),
       "a restart without a choice stays in Big Picture's fullscreen");
    ok(psx_restart_drops_env("PSX_LOAD_SLOT", 1, 1) && psx_restart_drops_env("PSX_REPLAY_FILE", 1, 0),
       "Restart game is a cold boot");
    ok(!psx_restart_drops_env("PSX_LOAD_SLOT", 0, 0) && !psx_restart_drops_env("PSX_REPLAY_FILE", 0, 1),
       "a settings restart keeps the start from a state or a replay");
    ok(!psx_restart_drops_env("PSX_GAME_MODE", 1, 0), "other variables are handed on");
    printf("%s\n", fails ? "FAILED" : "passed");
    return fails ? 1 : 0;
}
