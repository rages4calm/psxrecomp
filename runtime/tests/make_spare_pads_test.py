"""Writes the source of spare_pads_test: main.cpp's own handling of gamepads
that belong to no player, driven by SDL's virtual gamepads."""
import argparse
from pathlib import Path
from test_netplay_load_apply_flow import function_body

parser = argparse.ArgumentParser()
parser.add_argument('--main-source', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
source = args.main_source.read_text(encoding='utf-8')

text = r'''
#include "psx_sdl.h"
#include "psx_controller_type.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#if !defined(PSX_SDL3)
int main() { std::puts("SKIP: SDL2"); return 77; }
#else
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
constexpr int PSX_MAX_PLAYERS = 2;
struct PlayerInput {
    int kind = 0;
    char guid[40] = {0}, auto_guid[40] = {0};
    SDL_GameController* handle = nullptr;
    SDL_JoystickID instance = -1, preferred_instance = -1;
    bool steering_wheel = false, rumble_known = false, rumble_warned = false;
};
static PlayerInput g_players[PSX_MAX_PLAYERS];
namespace PSXRecompV4 { constexpr unsigned SPECIAL_DEVICE_JOGCON = 1; }
static bool title_offers_device(unsigned) { return false; }
static int netplay;
static int psx_netplay_active() { return netplay; }
static int psx_selfcheck_input_locked() { return 0; }
static int psx_capture_requested() { return 0; }
static int input_replay_playing(uint8_t*) { return 0; }
static void close_player(PlayerInput& p) {
    if (p.handle) SDL_GameControllerClose(p.handle);
    p.handle = nullptr;
    p.instance = -1;
}
struct SparePad { SDL_JoystickID instance; SDL_GameController* handle; };
static std::vector<SparePad> g_spare_pads;
static PsxPadClaim g_pad_claim;
static void refresh_player_devices(void);
'''
for signature in [
        'static void close_controller(void)',
        'static int device_claimed_by_other(int self_slot, SDL_JoystickID inst)',
        'static void open_player(PlayerInput& p, int self_slot)',
        'static bool player_one_takes_pads(void)',
        'static void watch_spare_pads(void)',
        'static bool spare_pad_event(const SDL_Event& ev)',
        'static void player_one_takes_pressed_pad(void)',
        'static void log_controllers(void)']:
    text += signature + ' {' + function_body(source, signature + ' {') + '}\n'
text += r'''
static void refresh_player_devices(void) {
    for (int s = 0; s < PSX_MAX_PLAYERS; ++s) open_player(g_players[s], s);
    watch_spare_pads();
    log_controllers();
}
static SDL_JoystickID plug(const char* name, Uint16 product) {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id = 0x1234;
    desc.product_id = product;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = name;
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    CHECK(id && SDL_IsGamepad(id));
    return id;
}
static void set_button(SDL_JoystickID id, bool down) {
    SDL_Joystick* joy = SDL_GetJoystickFromID(id);
    if (joy) CHECK(SDL_SetJoystickVirtualButton(joy, SDL_GAMEPAD_BUTTON_SOUTH, down));
}
/* The frames of `ms`; how many button presses the game's own code saw. */
static int frames(int ms) {
    int seen = 0;
    for (const uint64_t end = SDL_GetTicks() + ms; SDL_GetTicks() < end; SDL_Delay(5)) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (spare_pad_event(ev)) continue;
            seen += ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        }
        player_one_takes_pressed_pad();
    }
    return seen;
}
static int press(SDL_JoystickID a, SDL_JoystickID b = 0) {
    set_button(a, true);
    if (b) set_button(b, true);
    int seen = frames(40);
    set_button(a, false);
    if (b) set_button(b, false);
    return seen + frames(180);
}
static void seats(int second_kind, const char* chosen) {
    close_controller();
    for (PlayerInput& p : g_players) p = PlayerInput();
    g_players[0].kind = 2;
    std::snprintf(g_players[0].guid, sizeof g_players[0].guid, "%s", chosen);
    g_players[1].kind = second_kind;
    refresh_player_devices();
}
int main() {
    for (const char* off : {"SDL_JOYSTICK_HIDAPI", "SDL_XINPUT_ENABLED", "SDL_JOYSTICK_RAWINPUT",
                            "SDL_JOYSTICK_WGI", "SDL_JOYSTICK_DIRECTINPUT", "SDL_JOYSTICK_GAMEINPUT"})
        SDL_SetHint(off, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_InitSubSystem(SDL_INIT_GAMEPAD) != 0 || SDL_NumJoysticks()) {   /* psx_sdl.h: 0 = ok */
        std::puts("SKIP: no virtual gamepads, or a real one is connected");
        return 77;
    }
    const SDL_JoystickID idle = plug("Idle receiver", 1), used = plug("Pad in hand", 2);
    char idle_guid[40], used_guid[40];
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(idle), idle_guid, sizeof idle_guid);
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(used), used_guid, sizeof used_guid);
    CHECK(std::strcmp(idle_guid, used_guid) != 0);

    /* Nobody chose: the first pad has the seat until a button on another. */
    seats(1, "");
    CHECK(g_players[0].instance == idle && g_spare_pads.size() == 1);
    frames(20);
    CHECK(press(used) == 0 && g_players[0].instance == used);
    CHECK(press(used) == 1 && g_players[0].instance == used);
    CHECK(press(idle) == 0 && g_players[0].instance == idle);   /* and back */

    /* The same press on both, a doubled pad: no change. */
    CHECK(press(used, idle) == 1 && g_players[0].instance == idle);
    CHECK(press(idle, used) == 1 && g_players[0].instance == idle);

    /* The pad in the seat goes: the next one takes over, and a new one can. */
    const SDL_JoystickID third = plug("Third pad", 3);
    refresh_player_devices();
    CHECK(g_spare_pads.size() == 2);
    CHECK(press(third) == 0 && g_players[0].instance == third);
    CHECK(SDL_DetachVirtualJoystick(third));
    close_controller();
    refresh_player_devices();
    CHECK(g_players[0].instance == idle && g_spare_pads.size() == 1);
    CHECK(press(used) == 0 && g_players[0].instance == used);

    /* The player's choice stays, except for a twin SDL cannot tell apart. */
    seats(1, idle_guid);
    CHECK(g_players[0].instance == idle && g_spare_pads.empty());
    press(used);
    CHECK(g_players[0].instance == idle);
    const SDL_JoystickID twin = plug("Idle receiver", 1);
    refresh_player_devices();
    CHECK(g_spare_pads.size() == 1);
    CHECK(press(twin) == 0 && g_players[0].instance == twin);
    refresh_player_devices();
    CHECK(g_players[0].instance == twin && g_spare_pads.size() == 1);
    CHECK(SDL_DetachVirtualJoystick(twin));

    /* The chosen pad is not there: like no choice. */
    seats(1, "03000000ffff0000ffff000000000000");
    CHECK(g_players[0].instance == idle && g_spare_pads.size() == 1);
    CHECK(press(used) == 0 && g_players[0].instance == used);

    /* Two players: each has a pad, or player 2 still waits for one. */
    seats(2, "");
    CHECK(g_players[0].instance == idle && g_players[1].instance == used && g_spare_pads.empty());
    CHECK(SDL_DetachVirtualJoystick(used));
    seats(2, "");
    CHECK(g_players[1].kind == 2 && !g_players[1].handle && g_spare_pads.empty());

    /* A match owns its pads. */
    netplay = 1;
    plug("Late pad", 4);
    seats(1, "");
    CHECK(g_spare_pads.empty());
    close_controller();
    SDL_Quit();
    std::puts("spare pads: PASS");
    return 0;
}
#endif
'''
args.output.write_text(text, encoding='utf-8')
