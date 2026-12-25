#!/usr/bin/env python3
"""The in-game menu's picture shape and controller shortcuts, in the running game."""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8")


def between(start, end):
    first = MAIN.index(start)
    return MAIN[first:MAIN.index(end, first)]


def function(head):
    return between(head, "\n}\n") + "\n}\n"


PRELUDE = r"""
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "base_aspect.h"
#include "mod_plugins.h"
struct SDL_Window; struct SDL_Renderer;
static SDL_Window* sdl_window = (SDL_Window*)1;
static SDL_Renderer* sdl_renderer;
static struct { int mode; } s_window_fullscreen;
static int netplay, win_w, win_h, sized, base[2], shape[2], projected;
static int g_video_aspect_num = 4, g_video_aspect_den = 3, g_video_scale = 1, g_logical_w, g_ws_projection_mode;
static bool g_ws_adaptive_view;
static int psx_netplay_active() { return netplay; }
static void SDL_GetWindowSize(SDL_Window*, int* w, int* h) { *w = win_w; *h = win_h; }
static void SDL_RenderSetLogicalSize(SDL_Renderer*, int, int) {}
static void window_size_apply() { ++sized; }
static void refresh_widescreen_projection() { ++projected; }
static void gl_renderer_set_base_aspect(int n, int d) { base[0] = n; base[1] = d; }
static void vk_renderer_set_base_aspect(int, int) {}
static void gl_renderer_set_display_aspect(int n, int d) { shape[0] = n; shape[1] = d; }
static void vk_renderer_set_display_aspect(int, int) {}
enum { PSX_ASSIST_BIND_REWIND, PSX_ASSIST_BIND_SAVE_STATE_MENU, PSX_ASSIST_BIND_FAST_FORWARD,
       PSX_ASSIST_BIND_FAST_FORWARD_TOGGLE, PSX_ASSIST_BIND_COUNT };
static int g_hotkey_pad_rewind = 1, g_hotkey_pad_save_state_menu = 2, g_hotkey_pad_fast_forward = 3,
           g_hotkey_pad_fast_forward_toggle = 4;
"""

CHECKS = r"""
static int failures;
static void check(bool ok, const char* what) {
    if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
}
static bool is(const int* a, int n, int d) { return a[0] == n && a[1] == d; }
int main() {
    win_w = 960; win_h = 720;
    base_aspect_apply_live("16:9");
    check(is(base, 16, 9) && is(shape, 16, 9) && projected == 1, "the 4:3 picture takes the new shape");
    check(sized == 1, "a window of the old shape follows");
    base_aspect_apply_live("16:9");
    check(sized == 1, "the same shape again leaves the window alone");
    win_w = 1000; win_h = 700;
    base_aspect_apply_live("4:3");
    check(is(base, 4, 3) && is(shape, 4, 3) && sized == 1, "a window the player shaped stays");
    win_w = 960; win_h = 720; s_window_fullscreen.mode = 1;
    base_aspect_apply_live("16:9");
    check(is(shape, 16, 9) && sized == 1, "a full screen stays");

    /* With a wide view: none left at 16:9, back at 4:3. */
    g_video_aspect_num = 16; g_video_aspect_den = 9;
    base_aspect_apply_live("4:3");
    check(is(base, 4, 3) && is(shape, 16, 9) && wider(g_output, g_picture), "the wide view is back");
    base_aspect_apply_live("16:9");
    check(is(base, 16, 9) && !wider(g_output, g_picture), "stretched instead of wide");
    base_aspect_apply_live("9:1");
    check(is(base, 16, 9), "a shape that is not valid changes nothing");

    netplay = 1;
    base_aspect_apply_live("4:3");
    check(is(base, 16, 9) && base_aspect_text() == "4:3", "a shared session keeps its shape, the next one has the new");

    check(hotkey_pad_setting_slot("hotkeys.rewind_pad") == &g_hotkey_pad_rewind &&
          hotkey_pad_setting_slot("hotkeys.save_state_menu_pad") == &g_hotkey_pad_save_state_menu &&
          hotkey_pad_setting_slot("hotkeys.fast_forward_pad") == &g_hotkey_pad_fast_forward &&
          hotkey_pad_setting_slot("hotkeys.fast_forward_toggle_pad") == &g_hotkey_pad_fast_forward_toggle &&
          !hotkey_pad_setting_slot("hotkeys.fast_forward_mode"), "each name is its own shortcut");
    check(psx_mod_allow_direct_shortcut(0) && psx_mod_allow_direct_shortcut(3) &&
          psx_mod_disallow_direct_shortcut(0) && g_direct_shortcut_allowed == 8u &&
          !psx_mod_disallow_direct_shortcut(4), "a permission is taken back alone");
    std::printf("menu live settings: %s\n", failures ? "FAILED" : "PASS");
    return failures != 0;
}
"""

args = argparse.ArgumentParser()
args.add_argument("--cxx", default="c++")
args.add_argument("--presentation", type=Path, default=ROOT.parent / "external/shared-cores/recomp-presentation-core/include")
args = args.parse_args()
source = "".join((
    PRELUDE,
    between("using retro::presentation::Aspect;", "static bool ensure_sdl_pixel_buf_capacity"),
    function("static void base_aspect_apply_live(const char* text) {"),
    function("static int* hotkey_pad_binding_slot(int shortcut) {"),
    between("static const char* const kPadShortcuts[", "/* The binding settings.toml calls"),
    function("static int* hotkey_pad_setting_slot(const std::string& id) {"),
    between("static std::atomic<uint32_t> g_direct_shortcut_allowed", "\n"), "\n",
    function('extern "C" int psx_mod_allow_direct_shortcut('),
    function('extern "C" int psx_mod_disallow_direct_shortcut('),
    CHECKS))
apply = (ROOT / "src" / "menu_player_settings.inc").read_text(encoding="utf-8")
assert re.search(r'id == "video.base_aspect"\) \{\s+base_aspect_apply_live\(value.c_str\(\)\);', apply)
assert "        *binding = number;\n" in apply
with tempfile.TemporaryDirectory() as folder:
    cpp, exe = Path(folder) / "live.cpp", Path(folder) / "live.exe"
    cpp.write_text(source, encoding="utf-8")
    subprocess.run([args.cxx, "-std=c++20", "-I", str(ROOT / "include"), "-I", str(args.presentation),
                    str(cpp), "-o", str(exe)], check=True)
    raise SystemExit(subprocess.run([str(exe)]).returncode)
