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
#include <filesystem>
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
static int sdl_texture_width, sdl_texture_height, s_render_thread_tried;
static uint32_t *sdl_pixel_buf;
static unsigned sdl_audio_device;
static bool g_headless, g_gl_active, g_vk_active, netplay;
static int g_video_scale = 1, g_logical_w = 640;
static int g_main_argc;
static char **g_main_argv;
static bool g_video_integer_scaling;
/* No picture of the game is held here. */
struct SwPicture { SDL_Rect src; };
static bool s_sw_hold_valid;
static SwPicture s_sw_hold;
static void sw_show_picture(const SwPicture &) {}
static int g_audio_cycle_resync, g_netplay_from_lobby, g_ovl_launch_to_start, g_ovl_frontend_from_local;

static std::mutex g_ovl_mu;
static const PsxMenuProvider *g_ovl;
static bool g_ovl_on, g_ovl_pause_held, g_ovl_video_pending;
static std::atomic<int> g_ovl_pause_wanted{0}, g_ovl_reload_binds{0}, g_ovl_exit{0}, g_ovl_state_req{0}, g_ovl_disc_req{0};
static PsxHostVideoSettings g_ovl_video_post;
static PsxMenuHost g_menu_host;
static std::string g_ovl_argv0, g_ovl_name, g_ovl_disc_path, g_ovl_keybinds, g_ovl_config, g_ovl_assets;
static bool g_ovl_lock_mode, g_ovl_lock_device;
constexpr int PSX_MAX_PLAYERS = 2;
static int g_ovl_locked_modes[PSX_MAX_PLAYERS];
struct OvlModSet { std::string p, f, o, v; };
static std::vector<OvlModSet> g_ovl_mod_posts;

extern "C" int psx_rewind_overlay_image(const uint32_t **, int *, int *) { return 0; }
extern "C" float psx_rewind_slide(void) { return 0; }
extern "C" int psx_rewind_needs_present(void) { return 0; }
extern "C" int psx_savestate_menu_needs_present(void) { return 0; }
extern "C" int psx_host_menu_overlay_image(const uint32_t **, int *, int *) { return 0; }
extern "C" unsigned psx_video_apply_live(const PsxHostVideoSettings *) { return 0; }
static int psx_netplay_active() { return netplay; }
static int mh_netplay_active() { return netplay; }
static std::filesystem::path player_dir_from_argv(const char *) { return "."; }
static std::filesystem::path exe_dir_from_argv(const char *) { return "."; }
static bool fallback_menu = true;
static void psx_runtime_menu_set_fallback_enabled(int on) { fallback_menu = on != 0; }
static int netplay_cpu_auth_gpu() { return 0; }
static void netplay_soft_exit(const char *) {}
static void mh_refresh_snapshot() {}
static void ovl_session_service() {}
static void ovl_look_save(bool = false) {}
static void ovl_relaunch_into_game() {}
static void ovl_relaunch_env(int) {}
static void psx_program_set_lock_release() {}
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
static void shutdown_runtime();
static void gl_renderer_render_thread_stop() {}
static int gr_scale() { return 1; }
static void psx_video_telemetry_compose(int, int, int, int, int, int, int, int) {}
static void psx_video_telemetry_present(int) {}
enum { PSX_VIDEO_SOFTWARE };
static bool steam_desktop_echo_event(const SDL_Event &) { return false; }
static int psx_local_mouse_event(const SDL_Event &) { return 0; }
static void psx_local_mouse_begin(SDL_Window *, bool) {}
static void psx_local_mouse_reset() {}
static void freeze_heartbeat_set_paused(int) {}
static void psx_sdl_audio_set_paused(unsigned, int) {}
static void debug_server_poll() {}
static void refresh_player_devices() {}
static void memcard_settle() {}
static void player_one_takes_pressed_pad() {}
static bool spare_pad_event(const SDL_Event &) { return false; }
static struct { int deadzone; } g_players[1];
static int controller_deadzone;
static void close_controller() {}
static void starvation_watchdog_heartbeat() {}
static void present_session_reset() {}
static void dynres_note_savestate_loaded() {}
static void savestate_input_guard_arm() {}
static void psx_rewind_present_tick(uint32_t) {}
static void gl_renderer_set_interpolation_suspended(int) {}
static int gl_renderer_present_hold_last();
static void load_bezel_artwork() {}
static void gl_renderer_restage_vram_after_savestate() {}
static void gl_renderer_invalidate_present() {}
static void gl_renderer_restore_picture() {}
static int ensure_sw_sdl_present() {
    if (!sdl_renderer) {
        sdl_renderer = SDL_CreateRenderer(sdl_window, -1, SDL_RENDERER_SOFTWARE);
        SDL_RenderSetLogicalSize(sdl_renderer, g_logical_w, 480);
    }
    return sdl_renderer ? 0 : 1;
}
static int capturing;
extern "C" int psx_capture_active(void) { return capturing; }
static int ensure_sdl_present_texture(int, int) { return 1; }
/* A GL context that can be replaced, without OpenGL: only its number. */
static char contexts[8];
static int context_number;
static bool context_fails;
static int gl_renderer_restart_context() {
    if (context_fails) return 0;
    ++context_number;
    return 1;
}
#undef SDL_GL_GetCurrentContext
#define SDL_GL_GetCurrentContext() (static_cast<void *>(&contexts[context_number]))
static void gl_renderer_present_blank() {}
static void vk_renderer_present_blank() {}

/* What main.cpp prints on stdout. */
static FILE *printed = std::tmpfile();
#undef stdout
#define stdout printed
static bool said(const char *line) {
    char text[4096];
    std::rewind(printed);
    text[std::fread(text, 1, sizeof text - 1, printed)] = 0;
    std::fseek(printed, 0, SEEK_END);
    return std::strstr(text, line) != nullptr;
}

/* Every picture comes past here, complete, right before SDL shows it. */
static std::function<void()> on_present;
static int gl_renderer_present_hold_last() {
    psx_host_overlay_draw(1280, 720);
    if (on_present) on_present();
    return 1;
}
static uint32_t shown[1280 * 720];   /* the window, 0xAABBGGRR */
static void sw_logical_size(bool on);
static bool recomp_overlay_draw_sdl(SDL_Renderer *renderer);
static void software_present_capture(SDL_Renderer *renderer, bool) {
    sw_logical_size(false);
#if defined(PSX_SDL3)
    SDL_Surface *got = SDL_RenderReadPixels(renderer, NULL);
    CHECK(got && got->w == 1280 && got->h == 720);
    SDL_ConvertPixels(1280, 720, got->format, got->pixels, got->pitch, SDL_PIXELFORMAT_RGBA32, shown, 1280 * 4);
    SDL_DestroySurface(got);
#else
    CHECK(SDL_RenderReadPixels(renderer, NULL, SDL_PIXELFORMAT_RGBA32, shown, 1280 * 4) == 0);
#endif
    sw_logical_size(true);
    if (on_present) on_present();
}

// main.cpp: bool ovl_open(void)
// main.cpp: int mh_set_paused(int paused)
// main.cpp: void mh_request_exit(int how)
// main.cpp: int ovl_sink(const void* ev, void*)
// main.cpp: void ovl_draw(int w, int h, void*)
// main.cpp: static void sw_logical_size(bool on)
// main.cpp: static void software_present_with_telemetry(SDL_Renderer *renderer)
// main.cpp: static bool recomp_overlay_draw_sdl(SDL_Renderer* renderer)
// main.cpp: static void rewind_pause_present(void)
// main.cpp: static bool host_pause_event(const SDL_Event& ev)
// main.cpp: static void recomp_overlay_detach(void)
// main.cpp: static bool recomp_overlay_context_out(void)
// main.cpp: static void recomp_overlay_context_in(bool was_open)
// main.cpp: extern "C" int psx_frontend_rebuild_graphics(void)
// main.cpp: static void host_pause_service(void)
// main.cpp: static void host_pause_loop(void)
// main.cpp: static int host_pause_refuse_netplay(void)
// main.cpp: static void recomp_overlay_setup(const char* argv0, const std::string& title, const std::string& disc, bool lock_mode, bool lock_device, const int* locked_modes)

static void setup() {
    static const int modes[PSX_MAX_PLAYERS] = {};
    recomp_overlay_setup("game", "Game", "game.cue", false, false, modes);
}

/* What a guest frame does: events, the service, the pause, then its picture. */
static int keys_for_the_game;
static void guest_frame() {
    SDL_Event ev;
    while (SDL_PollEvent(&ev))
        if (!host_pause_event(ev)) keys_for_the_game += ev.type == SDL_KEYDOWN;
    host_pause_service();
    if (psx_host_pause_depth() > 0) host_pause_loop();
    if (g_gl_active) { (void)gl_renderer_present_hold_last(); return; }
    SDL_SetRenderDrawColor(sdl_renderer, 0, 0, 0, 255);
    SDL_RenderClear(sdl_renderer);
    host_osd_draw_sdl(sdl_renderer);
    software_present_with_telemetry(sdl_renderer);
}

static void press(SDL_Keycode key) {
    SDL_Event ev;
    SDL_zero(ev);
    ev.type = SDL_KEYDOWN;
#if defined(PSX_SDL3)
    ev.key.key = key;
    ev.key.down = true;
#else
    ev.key.keysym.sym = key;
    ev.key.state = SDL_PRESSED;
#endif
    CHECK(SDL_PushEvent(&ev));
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

/* ---- a small provider: Escape opens and closes it, Q is its row "Quit" ---- */
static struct {
    const PsxMenuHost *host;
    void *gl_context;
    int attached, detached, ended, pictures, draws;
    bool open, in_callback, declines;
} menu;

static int menu_attach(void *, void *window, void *gl_context, const PsxMenuHost *host) {
    CHECK(window == sdl_window);
    if (menu.declines) return 0;
    menu.host = host;
    menu.gl_context = gl_context;
    ++menu.attached;
    return 1;
}
static void menu_set_open(void *, int open) {
    menu.open = open != 0;
    menu.host->set_paused(open);
}
static int menu_event(void *, const void *raw) {
    const SDL_Event &ev = *static_cast<const SDL_Event *>(raw);
    if (ev.type != SDL_KEYDOWN) return 0;
#if defined(PSX_SDL3)
    const SDL_Keycode key = ev.key.key;
#else
    const SDL_Keycode key = ev.key.keysym.sym;
#endif
    menu.in_callback = true;
    if (key == SDLK_ESCAPE) menu_set_open(nullptr, !menu.open);
    if (key == SDLK_q && menu.open) menu.host->request_exit(PSX_MENU_EXIT_QUIT);
    menu.in_callback = false;
    return key == SDLK_ESCAPE || menu.open;
}
static int menu_is_open(void *) { return menu.open; }
static void menu_draw(void *, int, int) {
    CHECK(menu.gl_context == SDL_GL_GetCurrentContext());
    ++menu.draws;
}
/* Closes its menu each time, as providers do that know one kind of detach. */
static void menu_detach(void *) {
    ++menu.detached;
    menu.ended += menu.host->session_ending;
    menu.open = false;
}

/* 640x360 in steps of two: the whole window. The left half is solid, the right
 * half white at half strength. Closed, a small caption in the lower right. */
constexpr unsigned kSolid = 0xFF3264C8u;      /* R C8, G 64, B 32 */
static int menu_picture(void *, int w, int h, PsxMenuPicture *out) {
    static unsigned px[640 * 360], caption[8 * 4];
    CHECK(w == 1280 && h == 720);
    ++menu.pictures;
    if (!menu.open) {
        for (unsigned &p : caption) p = kSolid;
        *out = PsxMenuPicture{caption, 8, 4, w - 8 * 3, h - 4 * 3, 3};
        return 1;
    }
    for (int i = 0; i < 640 * 360; i++) px[i] = i % 640 < 320 ? kSolid : 0x80FFFFFFu;
    *out = PsxMenuPicture{px, 640, 360, 0, 0, 2};
    return 1;
}

static uint32_t at(int x, int y) { return shown[y * 1280 + x]; }

static PsxMenuProvider provider = {PSX_MENU_ABI_VERSION, "test", nullptr, menu_attach, menu_event,
                                   menu_is_open, menu_set_open, menu_draw, menu_detach};

static void software_menu() {
    CHECK(provider.picture == nullptr);
    setup();                                   /* it can only draw with OpenGL */
    CHECK(!menu.attached && !g_ovl_on && fallback_menu);
    CHECK(said("no in-game menu (test): it needs OpenGL"));
    provider.picture = menu_picture;
    SDL_Renderer *started = sdl_renderer;
    sdl_renderer = nullptr;
    setup();                                   /* OpenGL failed a moment ago */
    CHECK(!menu.attached);
    sdl_renderer = started;
    setup();
    setup();
    CHECK(menu.attached == 1 && menu.gl_context == nullptr && !fallback_menu);
    CHECK(!psx_host_overlay_has_draw());

    /* Closed: its caption, over the bar beside the picture, and no pause. */
    guest_frame();
    CHECK(menu.pictures == 1 && psx_host_pause_depth() == 0);
    CHECK(at(1279, 719) == kSolid && at(1256, 708) == kSolid && at(1255, 708) == 0xFF000000u &&
          at(1256, 707) == 0xFF000000u);

    /* An unattended capture shows the game's own picture. */
    capturing = 1;
    guest_frame();
    CHECK(menu.pictures == 1 && at(1279, 719) == 0xFF000000u);
    capturing = 0;

    /* A new SDL renderer: the menu's picture is made again for it. */
    CHECK(psx_frontend_rebuild_graphics() == 1);
    guest_frame();
    CHECK(at(1279, 719) == kSolid);

    /* Escape: open and paused, over the whole window, until Escape again. */
    int held = 0;
    on_present = [&] {
        if (!menu.open) return;
        CHECK(psx_host_pause_depth() == 1 && psx_host_ui_capture_active());
        CHECK(at(0, 0) == kSolid && at(639, 719) == kSolid);
        const uint32_t half = at(640, 0);      /* white over black */
        CHECK(half == at(1279, 719) && (half & 0xFF) >= 0x7F && (half & 0xFF) <= 0x81);
        if (++held == 3) press(SDLK_ESCAPE);
    };
    press(SDLK_ESCAPE);
    guest_frame();
    CHECK(held == 3 && !menu.open && psx_host_pause_depth() == 0);
    guest_frame();
    CHECK(!psx_host_ui_capture_active() && at(0, 0) == 0xFF000000u && keys_for_the_game == 0);
    on_present = nullptr;

    /* Online it opens without pausing. */
    netplay = true;
    menu.host->set_paused(0);
    press(SDLK_ESCAPE);
    guest_frame();
    CHECK(menu.open && psx_host_pause_depth() == 0 && at(0, 0) == kSolid);
    netplay = false;
}

/* The driver drops the GL context while the menu is open and the game paused. */
static void replaced_gl_context() {
    menu = {};
    g_gl_active = true;
    menu.declines = true;
    setup();
    CHECK(!g_ovl_on && said("no in-game menu (test): it declined to start"));
    menu.declines = false;
    setup();
    CHECK(menu.attached == 1 && menu.gl_context == &contexts[0] && psx_host_overlay_has_draw());
    int held = 0;
    on_present = [&] {
        if (!menu.open) return;
        CHECK(psx_host_pause_depth() == 1 && psx_host_ui_capture_active());
        switch (++held) {
        case 1:
            CHECK(psx_frontend_rebuild_graphics() == 1);
            CHECK(menu.detached == 1 && menu.ended == 0);
            CHECK(menu.attached == 2 && menu.gl_context == &contexts[1] && menu.open);
            break;
        case 3: press(SDLK_ESCAPE); break;
        }
    };
    press(SDLK_ESCAPE);
    guest_frame();
    CHECK(held == 3 && !menu.open && psx_host_pause_depth() == 0 && menu.draws >= 3);
    CHECK(psx_frontend_rebuild_graphics() == 1);        /* closed, it stays closed */
    CHECK(menu.attached == 3 && !menu.open);

    /* It does not take the new context, or none comes: its session ends, once. */
    for (bool *fault : {&menu.declines, &context_fails}) {
        const int detached = menu.detached, ended = menu.ended;
        held = 0;
        on_present = [&] {
            if (!menu.open || held++) return;
            *fault = true;
            CHECK(psx_frontend_rebuild_graphics() == (fault == &menu.declines));
            CHECK(menu.detached == detached + 2 && menu.ended == ended + 1);
            CHECK(!g_ovl_on && !psx_host_overlay_has_draw() && psx_host_pause_depth() == 0);
        };
        press(SDLK_ESCAPE);
        guest_frame();
        CHECK(held == 1);
        *fault = false;
        g_gl_active = true;
        setup();
    }
    on_present = nullptr;
    recomp_overlay_detach();
    g_gl_active = false;
    menu = {};
}

/* The quit the menu asks for from inside its own callback comes afterwards. */
static void shutdown_runtime() {
    CHECK(!menu.in_callback && !menu.detached);
    recomp_overlay_detach();
    CHECK(menu.detached == 1 && menu.ended == 1 && !g_ovl_on && fallback_menu && psx_host_pause_depth() == 0);
    host_osd_sdl_renderer_gone();
    SDL_DestroyRenderer(sdl_renderer);
    SDL_DestroyWindow(sdl_window);
    SDL_Quit();
    std::puts("menu provider host: a title's pause, a replaced GL context, a menu without OpenGL and its Quit PASS");
}

int main() {
    g_menu_host.set_paused = mh_set_paused;
    g_menu_host.request_exit = mh_request_exit;
    CHECK(printed);
    open_window();
    psx_host_pause_set_refuse_probe(host_pause_refuse_netplay);
    title_pause();
    CHECK(psx_menu_set_provider(&provider));
    replaced_gl_context();
    software_menu();
    press(SDLK_q);
    guest_frame();      /* main.cpp leaves with std::exit(0) */
    return 1;
}
