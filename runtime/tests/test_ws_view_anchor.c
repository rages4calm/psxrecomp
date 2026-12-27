#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ws_view_anchor.h"
#include "../src/gpu_sw_renderer.c"

int g_ws_bd_stretch_on, g_ws_bd_stretch_pct;
int psx_ws_prim_in_backdrop(void) { return 0; }
int gpu_ws_local_split_source_width(void) { return 0; }
int g_psx_vram_dirty_tracking;
void gpu_vram_dirty_mark_row_impl(uint32_t y) { (void)y; }
void gpu_vram_dirty_mark_rect(int x, int y, int w, int h) {
    (void)x; (void)y; (void)w; (void)h;
}
void gpu_vram_dirty_mark_all(void) {}

static uint16_t native[1024 * 512], reference[1024 * 512];

static void check(int cx, int lo, int hi, int left, int right, int shift) {
    WsViewAnchor v = ws_view_anchor(53, cx, lo, hi);
    assert(v.left == left && v.right == right && v.shift == shift);
    assert(v.left + v.right + v.pad_left + v.pad_right == 106);
    assert(53 + v.shift - v.left == v.pad_left);
    assert(53 + v.shift + 320 + v.right == 426 - v.pad_right);
}

static void draw(int shift, int pad_left, int pad_right) {
    sw_wide_clear(0, 0, 240, 0);
    memset(native, 0, sizeof(native));
    sw_wide_set_view(1, shift, pad_left, pad_right);
    /* Every column has a distinct world color. Include both potential reveal
     * regions so the renderer, rather than the fixture, decides visibility. */
    for (int x = -106; x < 426; x++)
        sw_draw_flat_rect(x, 40, 1, 1, (uint16_t)(0x4000 | ((x + 107) & 1023)));
    /* Existing left/center/right HUD placements, independent of world origin. */
    sw_wide_set_view(1, 0, 0, 0);
    sw_draw_flat_rect(19 - 53, 10, 3, 1, 31);
    sw_draw_flat_rect(160, 10, 3, 1, 31);
    sw_draw_flat_rect(300 + 53, 10, 3, 1, 31);
}

int main(void) {
    /* Same framing at 32:9 / 64:9 and beyond; finite rooms keep symmetric
     * padding while a full stage transfers the reveal to the available side. */
    const int extras[] = {267, 693, 1600};
    for (unsigned i = 0; i < sizeof extras / sizeof extras[0]; ++i) {
        int e = extras[i];
        WsViewAnchor left = ws_view_anchor(e,0,0,5120);
        WsViewAnchor right = ws_view_anchor(e,5120,0,5120);
        WsViewAnchor room = ws_view_anchor(e,200,200,200);
        assert(left.left==0 && left.right==2*e && left.shift==-e);
        assert(right.left==2*e && right.right==0 && right.shift==e);
        assert(room.left==0 && room.right==0 && room.shift==0);
        assert(room.pad_left==e && room.pad_right==e);
    }
    check(0, 0, 1000, 0, 106, -53);
    check(20, 0, 1000, 20, 86, -33);
    check(500, 0, 1000, 53, 53, 0);
    check(980, 0, 1000, 86, 20, 33);
    check(1000, 0, 1000, 106, 0, 53);
    check(200, 200, 200, 0, 0, 0);
    check(200, 200, 249, 0, 49, -25);
    check(249, 200, 249, 49, 0, 24);
    /* Continuous, monotonic origin for every pixel of a full-room traversal. */
    int previous = -53;
    for (int x = 0; x <= 1000; x++) {
        WsViewAnchor v = ws_view_anchor(53, x, 0, 1000);
        assert(v.shift >= previous && v.shift <= previous + 1);
        previous = v.shift;
    }
    assert(ws_view_anchor(53, -1, 0, 1000).shift == 0);
    assert(ws_view_anchor(53, 500, 1000, 0).shift == 0);
    assert(ws_view_anchor(0, 0, 0, 1000).left == 0);

    sw_renderer_init(native);
    sw_set_draw_area(0, 0, 319, 239);
    sw_wide_configure(426, 53);
    sw_wide_set_target(0);
    draw(0, 0, 0);
    memcpy(reference, native, sizeof(native));
    for (int shift = -53; shift <= 53; shift++) {
        draw(shift, 0, 0);
        assert(memcmp(reference, native, sizeof(native)) == 0);
        assert(g_wide_cur[40 * 426] == (uint16_t)(0x4000 | (54 - shift)));
        assert(g_wide_cur[40 * 426 + 425] == (uint16_t)(0x4000 | (479 - shift)));
        assert(g_wide_cur[10 * 426 + 19] == 31);
        assert(g_wide_cur[10 * 426 + 213] == 31);
        assert(g_wide_cur[10 * 426 + 406] == 31);
    }
    draw(-25, 28, 29);
    for (int x = 0; x < 426; x++)
        assert((g_wide_cur[40 * 426 + x] != 0) == (x >= 28 && x < 397));
    assert(g_wide_cur[10 * 426 + 19] == 31); /* HUD can occupy padding. */
    sw_wide_set_view(0, 77, 28, 29);
    assert(wide_dx() == 53 && rt_wide().cx1 == 0 && rt_wide().cx2 == 425);

    /* A trail goes on into the margins from the other picture's, which is on a
     * surface of its own or on the same one in other rows. */
    for (int stacked = 0; stacked < 2; ++stacked) {
        const int from = stacked ? 0 : 320, y = stacked ? 256 : 0;
        sw_set_draw_area(0, 0, 1023, 511);
        sw_wide_set_target(from);
        sw_wide_clear(from, 0, 240, 0x0010);
        sw_wide_set_target(0);
        sw_wide_clear(0, y, 240, 0);
        sw_wide_feedback_rect(from, &(WsFeedbackCopy){ from - 53, 1, 238, 0, 1000, -53, y, 53, 238 }, 128, 128, 128, 1, 0);
        const uint16_t *row = g_wide_cur + (y + 5) * 426;
        assert((row[0] & 0x7FFF) == 0x0008 && (row[52] & 0x7FFF) == 0x0008 && !row[53] && !row[425]);
        assert(!(g_wide_cur[(y + 238) * 426] & 0x7FFF));
    }
    /* Or from what was kept of it, whatever is there by now. */
    sw_wide_clear(0, 256, 240, 0x0010);
    sw_wide_keep(3, 0, 373, 256, 53, 240);
    sw_wide_clear(0, 0, 512, 0);
    sw_wide_feedback_rect(GR_WIDE_KEPT(3), &(WsFeedbackCopy){ 3, 10, 240, 0, 1000, 320, 20, 53, 240 }, 128, 128, 128, 1, -1);
    for (int y = 19; y < 251; y += 1)
        for (int x = 372; x < 426; ++x)
            assert((g_wide_cur[y * 426 + x] & 0x7FFF) == (y >= 20 && y < 250 && x >= 373 && x < 423 ? 0x10 : 0));
    sw_wide_clear(0, 0, 512, 0);
    sw_wide_feedback_rect(GR_WIDE_KEPT(2), &(WsFeedbackCopy){ 0, 0, 240, 0, 1000, 320, 20, 53, 240 }, 128, 128, 128, 1, -1);
    assert(!g_wide_cur[30 * 426 + 400]);
    /* Upside down, stretched and halved, the margin has the middle's rows. */
    for (int y = 0; y < 240; ++y) sw_fill_rect(0, 256 + y, 320, 1, (uint16_t)(y + 1));
    for (int y = 0; y < 240; ++y) sw_wide_clear(0, 256 + y, 1, (uint16_t)(y + 1));
    sw_wide_keep(3, 0, 373, 256, 53, 240);
    static const int rows[][4] = { { 239, -240, 0, 240 }, { 230, -30, 60, 30 }, { 120, 4, 40, 32 }, { 124, -4, 40, 32 },
                                   { 0, 240, 10, 120 }, { 200, -100, 10, 33 }, { 20, 100, 10, 100 } };
    for (unsigned i = 0; i < sizeof rows / sizeof *rows; ++i) {
        const int *r = rows[i];
        sw_wide_clear(0, 0, 256, 0);
        sw_set_color_modulation(128, 128, 128, 1);
        sw_draw_textured_rect_scaled(100, r[2], 160, r[3], 0, r[0], 160, r[0] + r[1], 0, 0, 0x110);
        sw_wide_feedback_rect(GR_WIDE_KEPT(3), &(WsFeedbackCopy){ 0, r[0], r[1], 0, 240, 320, r[2], 53, r[3] }, 128, 128, 128, 1, -1);
        for (int y = 0; y < 256; ++y) {
            const uint16_t *p = g_wide_cur + y * 426, middle = p[53 + 100] & 0x7FFF;
            assert((p[373] & 0x7FFF) == middle && (p[425] & 0x7FFF) == middle && !middle == (y < r[2] || y >= r[2] + r[3]));
        }
    }
    puts("ws_view_anchor: geometry, edge pixels, fixed HUD, narrow-room clip, canonical identity PASS");
    return 0;
}
