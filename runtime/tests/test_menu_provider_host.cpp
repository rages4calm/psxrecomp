/* The runtime's side of an in-game menu (psx_menu_host.h), cut out of main.cpp
 * by expand_main_cuts.py and run against the real host_overlay.c, host_osd.c
 * and SDL (dummy video driver, software renderer; no window, no OpenGL). What
 * main.cpp calls besides that is an empty stand-in. */
#include "host_osd.h"
#include "host_overlay.h"
#include "psx_disc_tray.h"
#include "psx_menu_host.h"
#include "psx_sdl.h"
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "test_menu_provider_host line %d: %s (%s)\n", \
                                               __LINE__, #c, SDL_GetError()); std::exit(1); } } while (0)

/* ---- what main.cpp has around the functions below ---- */
static SDL_Window *sdl_window;
static SDL_Renderer *sdl_renderer;
static SDL_Texture *sdl_texture;
static unsigned sdl_audio_device;
static bool g_headless, g_gl_active, g_vk_active, netplay;
static int g_video_scale = 1, g_logical_w = 640;
static int g_main_argc;
static char **g_main_argv;
static int s_sw_hold_valid;
static SDL_Rect s_sw_hold_src, s_sw_hold_dst;
static bool s_sw_hold_px;
static int g_audio_cycle_resync, g_netplay_from_lobby, g_ovl_launch_to_start, g_ovl_frontend_from_local;

static std::mutex g_ovl_mu;
static const PsxMenuProvider *g_ovl;
static bool g_ovl_on, g_ovl_pause_held, g_ovl_video_pending;
static std::atomic<int> g_ovl_pause_wanted{0}, g_ovl_reload_binds{0}, g_ovl_exit{0}, g_ovl_state_req{0}, g_ovl_disc_req{0};
static PsxHostVideoSettings g_ovl_video_post;
static std::string g_ovl_argv0;
struct OvlModSet { std::string p, f, o, v; };
static std::vector<OvlModSet> g_ovl_mod_posts;

extern "C" int psx_rewind_overlay_image(const uint32_t **, int *, int *) { return 0; }
extern "C" float psx_rewind_slide(void) { return 0; }
extern "C" int psx_rewind_needs_present(void) { return 0; }
extern "C" int psx_savestate_menu_needs_present(void) { return 0; }
extern "C" int psx_host_menu_overlay_image(const uint32_t **, int *, int *) { return 0; }
extern "C" unsigned psx_video_apply_live(const PsxHostVideoSettings *) { return 0; }
static int psx_netplay_active() { return netplay; }
static int netplay_cpu_auth_gpu() { return 0; }
static void netplay_soft_exit(const char *) {}
static void mh_refresh_snapshot() {}
static void ovl_session_service() {}
static void ovl_look_save() {}
static void ovl_relaunch_into_game() {}
static int disc_cycle_now(int) { return PSX_DISC_TRAY_OK; }
static int psx_mod_feature_enable(const char *, const char *, bool) { return 1; }
static int psx_mod_feature_set_option(const char *, const char *, const char *, const char *) { return 1; }
static int psx_mod_set_option_live(const char *, const char *, const char *, const char *) { return 1; }
static int psx_mod_save_selection() { return 1; }
static int savestate_submit_slot(int, int) { return 1; }
static void load_player_keybinds(const char *) {}
static void load_input_config(const char *) {}
static void load_host_keymap(const char *) {}
static void psx_request_return_to_lobby() {}
static void psx_crash_trace_set_exit_origin(const char *) {}
static void shutdown_runtime() {}
static bool steam_desktop_echo_event(const SDL_Event &) { return false; }
static int psx_local_mouse_event(const SDL_Event &) { return 0; }
static void psx_local_mouse_begin(SDL_Window *, bool) {}
static void psx_local_mouse_reset() {}
static void freeze_heartbeat_set_paused(int) {}
static void psx_sdl_audio_set_paused(unsigned, int) {}
static void debug_server_poll() {}
static void refresh_player_devices() {}
static void close_controller() {}
static void starvation_watchdog_heartbeat() {}
static void present_session_reset() {}
static void dynres_note_savestate_loaded() {}
static void savestate_input_guard_arm() {}
static void psx_rewind_present_tick(uint32_t) {}
static void gl_renderer_set_interpolation_suspended(int) {}
static int gl_renderer_present_hold_last() { return 1; }
static void gl_renderer_present_blank() {}
static void vk_renderer_present_blank() {}

/* Every picture of the paused game comes past here. */
static std::function<void()> on_present;
static void software_present_with_telemetry(SDL_Renderer *renderer) {
    if (on_present) on_present();
    SDL_RenderPresent(renderer);
}

// main.cpp: bool ovl_open(void)
// main.cpp: static void sw_logical_size(bool on)
// main.cpp: static void sw_copy_hold(void)
// main.cpp: static void rewind_pause_present(void)
// main.cpp: static bool host_pause_event(const SDL_Event& ev)
// main.cpp: static void host_pause_service(void)
// main.cpp: static void host_pause_loop(void)
// main.cpp: static int host_pause_refuse_netplay(void)

/* What a guest frame does: events, the service, then the pause. */
static void guest_frame() {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) (void)host_pause_event(ev);
    host_pause_service();
    if (psx_host_pause_depth() > 0) host_pause_loop();
}

static void open_window() {
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
#if defined(PSX_SDL3)
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    CHECK(SDL_Init(SDL_INIT_VIDEO) == 0);
#else
    CHECK(SDL_VideoInit("dummy") == 0);
#endif
    /* Wider than the game's 4:3 picture. */
    sdl_window = SDL_CreateWindow("menu", 0, 0, 1280, 720, SDL_WINDOW_HIDDEN);
    CHECK(sdl_window);
    sdl_renderer = SDL_CreateRenderer(sdl_window, -1, SDL_RENDERER_SOFTWARE);
    CHECK(sdl_renderer);
    SDL_RenderSetLogicalSize(sdl_renderer, g_logical_w, 480);
}

/* A title's own pause, with the software picture and no menu attached. */
static void title_pause() {
    int pictures = 0;
    on_present = [&] {
        if (psx_host_pause_request_held() && ++pictures == 3) psx_host_pause_request(0);
    };
    guest_frame();
    CHECK(pictures == 0);
    psx_host_pause_request(1);
    guest_frame();      /* returns when the title gives the pause back */
    CHECK(pictures == 3 && psx_host_pause_depth() == 0);
    netplay = true;
    psx_host_pause_request(1);
    guest_frame();
    CHECK(pictures == 3 && !psx_host_pause_request_held());
    psx_host_pause_request(0);
    netplay = false;
    on_present = nullptr;
}

int main() {
    open_window();
    psx_host_pause_set_refuse_probe(host_pause_refuse_netplay);
    title_pause();
    SDL_DestroyRenderer(sdl_renderer);
    SDL_DestroyWindow(sdl_window);
    SDL_Quit();
    std::puts("menu provider host: a title's pause without a menu PASS");
    return 0;
}
