// The game window opens at a normal size, never maximised: with no explicit
// width it is a whole multiple of 240 lines that fits in two thirds of the
// usable height, and an explicit width is honoured, clamped to the display.

#include "window_size.h"

#include <cstdio>

static int g_failures = 0;

static void expect(const char* what, int num, int den, int req_w,
                   int have, int bw, int bh, int want_w, int want_h) {
    int w = req_w, h = 0;
    psx_window_size(&w, &h, num, den, have, bw, bh);
    if (w != want_w || h != want_h) {
        std::printf("FAIL %s: got %dx%d want %dx%d\n", what, w, h, want_w, want_h);
        ++g_failures;
    }
}

struct Rect { int x, y, w, h; };

static void expect_place(const char* what, int num, int den, Rect window, int req_w, int title,
                         Rect usable, Rect want) {
    Rect got = window;
    got.w = req_w;
    psx_window_place(&got.x, &got.y, &got.w, &got.h, num, den, title,
                     usable.x, usable.y, usable.w, usable.h);
    if (got.x != want.x || got.y != want.y || got.w != want.w || got.h != want.h) {
        std::printf("FAIL %s: got %dx%d at %d,%d want %dx%d at %d,%d\n", what,
                    got.w, got.h, got.x, got.y, want.w, want.h, want.x, want.y);
        ++g_failures;
    }
}

int main() {
    // Default size by usable work area (4:3), and never taller than 2/3.
    expect("1080p default", 4, 3, 0, 1, 1920, 1032, 640, 480);
    expect("1440p default", 4, 3, 0, 1, 2560, 1392, 960, 720);
    expect("4K default",    4, 3, 0, 1, 3840, 2112, 1600, 1200);
    expect("8K default",    4, 3, 0, 1, 7680, 4272, 3520, 2640);
    expect("768p default",  4, 3, 0, 1, 1366, 728, 640, 480);    // floor of 2x
    expect("no bounds",     4, 3, 0, 0, 0, 0, 640, 480);

    // Wide aspects keep the same height, wider client.
    expect("1440p 16:9",   16, 9, 0, 1, 2560, 1392, 1280, 720);
    expect("1440p 21:9",   21, 9, 0, 1, 2560, 1392, 1680, 720);

    // An explicit width wins, clamped to the usable area.
    expect("explicit 1280",  4, 3, 1280, 1, 2560, 1392, 1280, 960);
    expect("explicit big",   4, 3, 4000, 1, 1920, 1032, 1376, 1032);
    expect("explicit small", 4, 3, 320,  1, 1920, 1032, 640, 480);

    // An open window gets the size of the next start and stays on the screen.
    const Rect screen{0, 0, 1920, 1032}, opened{640, 276, 640, 480};
    expect_place("live 1600", 4, 3, opened, 1600, 0, screen, {544, 0, 1376, 1032});
    expect_place("live 1280", 4, 3, opened, 1280, 0, screen, {640, 72, 1280, 960});
    expect_place("live 800",  4, 3, opened, 800,  0, screen, {640, 276, 800, 600});
    expect_place("live 320",  4, 3, opened, 320,  0, screen, {640, 276, 640, 480});
    expect_place("live fit",  4, 3, {0, 60, 1280, 960}, 0, 0, screen, {0, 60, 640, 480});
    expect_place("live 16:9", 16, 9, opened, 1920, 0, screen, {86, 1, 1834, 1031});
    // The title bar needs its place too, or the window cannot be moved.
    expect_place("title bar", 4, 3, opened, 1600, 31, screen, {586, 32, 1334, 1000});
    expect_place("title bar above the screen", 4, 3, {272, 0, 0, 0}, 1280, 31, screen,
                 {272, 31, 1280, 960});
    // A second screen, left of the first one, with its bar on top.
    expect_place("second screen", 4, 3, {-1300, 500, 640, 480}, 1600, 31, {-2560, 40, 2560, 1400},
                 {-1600, 240, 1600, 1200});
    expect_place("moved left out of it", 4, 3, {-2600, 100, 640, 480}, 640, 31,
                 {-2560, 40, 2560, 1400}, {-2560, 100, 640, 480});

    // Every default fits with a third of the height left for decorations.
    for (int bh = 600; bh <= 4320; bh += 7) {
        int w = 0, h = 0;
        psx_window_size(&w, &h, 4, 3, 1, bh * 2, bh);
        if (h > bh * 2 / 3 && h > 480) {
            std::printf("FAIL usable h=%d: default h=%d exceeds 2/3\n", bh, h);
            ++g_failures;
        }
        if (h % 240 != 0) {
            std::printf("FAIL usable h=%d: default h=%d not a multiple of 240\n", bh, h);
            ++g_failures;
        }
    }

    if (g_failures) {
        std::printf("window_size_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("window_size_test: OK\n");
    return 0;
}
