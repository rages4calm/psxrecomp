"""Run the production teardown against a late, real overlay draw callback, and
the production quit paths with a menu that still has a thread running."""
import argparse
from pathlib import Path
import subprocess
import tempfile
from test_netplay_load_apply_flow import function_body

parser = argparse.ArgumentParser()
parser.add_argument('--cc', required=True)
parser.add_argument('--cxx', required=True)
parser.add_argument('--main-source', type=Path)
args = parser.parse_args()
runtime = Path(__file__).resolve().parents[1]
source = (args.main_source or runtime/'src/main.cpp').read_text(encoding='utf-8')
fixture = r'''
#include "psx_menu_host.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#c); std::exit(1); } } while(0)
static const PsxMenuProvider* g_ovl = nullptr;
static PsxMenuHost g_menu_host;
static bool g_ovl_on, g_ovl_pause_held;
static std::atomic<int> g_ovl_pause_wanted{0}, g_ovl_exit{0};
static bool fallback;
static int detach_calls, saves;
static bool detach_posts;
static std::atomic<bool> entered{false}, release_draw{false}, draw_finished{false};
static int render_thread_stops;
extern "C" void psx_runtime_menu_set_fallback_enabled(int on) { fallback = on != 0; }
extern "C" void gl_renderer_render_thread_stop(void) { ++render_thread_stops; }
// The last draw can still change a setting: the save comes after it.
static void ovl_look_save(bool leaving) { CHECK(leaving && draw_finished.load()); ++saves; }
'''
for signature in ['void mh_request_exit(int how)', 'static void recomp_overlay_detach(void)']:
    fixture += signature + ' {' + function_body(source, signature+' {') + '}\n'
fixture += r'''
static void detached(void*) {
    CHECK(!psx_host_overlay_has_draw());
    CHECK(!psx_host_ui_capture_active());
    CHECK(psx_host_pause_depth() == 0);
    CHECK(draw_finished.load());
    ++detach_calls;
    if (detach_posts) mh_request_exit(PSX_MENU_EXIT_TO_FRONTEND);
}
static void late_draw(int, int, void* context) {
    entered = true;
    while (!release_draw.load()) std::this_thread::yield();
    if (context) mh_request_exit(PSX_MENU_EXIT_TO_FRONTEND);
    draw_finished = true;
}
static void run_case(bool late_request, bool detach_request) {
    PsxMenuProvider provider{};
    provider.abi_version = PSX_MENU_ABI_VERSION;
    provider.detach = detached;
    g_ovl = &provider;
    g_ovl_on = true;
    g_ovl_exit = 0;
    detach_posts = detach_request;
    detach_calls = saves = render_thread_stops = 0;
    fallback = false;
    entered = release_draw = draw_finished = false;
    psx_host_set_ui_capture(1);
    g_ovl_pause_held = psx_host_pause_push("test menu") != 0;
    g_ovl_pause_wanted = 1;
    psx_host_overlay_set_draw_cb(late_draw, late_request ? &provider : nullptr);
    std::thread draw([] { psx_host_overlay_draw(640, 480); });
    while (!entered.load()) std::this_thread::yield();
    // The runtime consumes the first exit while a provider draw is in flight.
    mh_request_exit(PSX_MENU_EXIT_TO_FRONTEND);
    CHECK(g_ovl_exit.exchange(0) == PSX_MENU_EXIT_TO_FRONTEND + 1);
    // The old draw posts after consumption. Production teardown must fence it
    // before disposing of this session's pending transition.
    release_draw = true;
    recomp_overlay_detach();
    draw.join();
    CHECK(g_ovl_exit.exchange(0) == 0);
    CHECK(detach_calls == 1 && saves == 1 && !g_ovl && !g_ovl_on && fallback && render_thread_stops == 1);
    CHECK(g_ovl_pause_wanted == 0 && !g_ovl_pause_held);
    recomp_overlay_detach();
    CHECK(detach_calls == 1);
    // A valid request owned by the next attached session must still work.
    g_ovl = &provider;
    g_ovl_on = true;
    detach_posts = false;
    mh_request_exit(PSX_MENU_EXIT_RELAUNCH);
    CHECK(g_ovl_exit.exchange(0) == PSX_MENU_EXIT_RELAUNCH + 1);
    recomp_overlay_detach();
    CHECK(detach_calls == 2 && g_ovl_exit == 0);
}
int main() {
    run_case(true, false);
    run_case(false, true);
    run_case(true, true);
    std::puts("menu exit teardown: late draw/detach requests discarded; next-session request and pause cleanup PASS");
}
'''
# Quitting: main.cpp's own shutdown_runtime and replay_exit. Everything they
# call besides the menu's teardown is an empty stand-in.
STAND_INS = """input_replay_shutdown replay_session_checkpoint_at_boundary replay_frontend_shutdown
psx_local_mouse_clear psx_netplay_shutdown psx_rewind_shutdown autocompile_shutdown
overlay_autocapture_shutdown overlay_capture_wait_pending overlay_capture_write_json
psx_capture_finish close_controller vk_renderer_shutdown""".split()
quit_fixture = r'''
#include "psx_menu_host.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
static const PsxMenuProvider* g_ovl = nullptr;
static PsxMenuHost g_menu_host;
static bool g_ovl_on, g_ovl_pause_held, s_replay_terminal_boundary, s_drc_ready, g_vk_active;
static std::atomic<int> g_ovl_pause_wanted{0}, g_ovl_exit{0};
static unsigned sdl_audio_device;
static int s_drc;
static bool cards_written, context_here, server_closed, options_saved;
static void psx_runtime_menu_set_fallback_enabled(int) {}
static void gl_renderer_render_thread_stop() { context_here = true; }
static void ovl_look_save(bool) {}
static void game_options_save_now() { options_saved = true; }
static void memcard_flush_all() { cards_written = true; }
static int code_provider_session_end_interpreted() { return 0; }
static void audio_clear_tracked(unsigned) {}
static void audio_close_tracked(unsigned) {}
static void rab_free(int*) {}
static void debug_server_shutdown() { server_closed = true; }
static int psx_capture_failed() { return 0; }
static void psx_crash_trace_set_exit_origin(const char*) {}
''' + ''.join(f'static void {name}() {{}}\n' for name in STAND_INS)
for signature in ['static void recomp_overlay_detach(void)', 'static void shutdown_runtime(void)',
                  'static void replay_exit(int status, const char *origin)']:
    quit_fixture += signature + ' {' + function_body(source, signature+' {') + '}\n'
quit_fixture += r'''
/* The menu reads aloud, unlocks achievements...: a thread of its own that only
 * detach ends. A std::thread still running when exit() destroys it aborts. */
static std::atomic<bool> leave{false};
static std::thread worker;
static int detach_calls;
static bool detached_well;
static void detached(void*) {
    detached_well = ++detach_calls == 1 && cards_written && context_here && g_menu_host.session_ending;
    leave = true;
    worker.join();
}
int main(int argc, char** argv) {
    const bool replay = argc > 1 && !std::strcmp(argv[1], "replay");
    PsxMenuProvider provider{};
    provider.abi_version = PSX_MENU_ABI_VERSION;
    provider.detach = detached;
    g_ovl = &provider;
    g_ovl_on = true;
    worker = std::thread([] { while (!leave.load()) std::this_thread::yield(); });
    if (replay) {
        cards_written = true;
        replay_exit(3, "replay_end");
    }
    shutdown_runtime();
    shutdown_runtime();   /* a second quit request finds nothing left to close */
    if (!options_saved || !server_closed || !detached_well || detach_calls != 1) std::_Exit(9);
    std::exit(0);
}
'''

with tempfile.TemporaryDirectory(prefix='psx-menu-exit-') as directory:
    directory = Path(directory)
    cpp, obj, exe = directory/'fixture.cpp', directory/'overlay.o', directory/'fixture.exe'
    cpp.write_text(fixture, encoding='utf-8')
    subprocess.run([args.cc, '-std=c11', '-O2', '-I'+str(runtime/'include'),
                    '-c', str(runtime/'src/host_overlay.c'), '-o', str(obj)], check=True)
    subprocess.run([args.cxx, '-std=c++17', '-O2', '-pthread', '-I'+str(runtime/'include'),
                    str(cpp), str(obj), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    cpp, exe = directory/'quit.cpp', directory/'quit.exe'
    cpp.write_text(quit_fixture, encoding='utf-8')
    subprocess.run([args.cxx, '-std=c++17', '-O2', '-pthread', '-I'+str(runtime/'include'),
                    str(cpp), str(obj), '-o', str(exe)], check=True)
    for path, expected in (('window', 0), ('replay', 3)):
        code = subprocess.run([str(exe), path]).returncode
        assert code == expected, f'{path} quit with a running menu thread: exit code {code}, not {expected}'
    print('menu exit teardown: every quit closes the menu once, with its exit code kept PASS')
