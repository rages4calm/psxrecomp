#include "ws_feedback_rect.h"
#include "ws_kept_sides.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

/* Kula's lethargy sprites: draw buffer at VRAM x 320, 320 wide, 16:9 margin. */
enum { LEFT = 320, WIDTH = 320, MARGIN = 54 };

static int span_equals(const WsFeedbackSpan *span, int32_t dst_x, int32_t src_x,
                       int32_t w) {
    return span->dst_x == dst_x && span->src_x == src_x && span->w == w;
}

static void test_left_edge_sprite_gets_left_band(void) {
    WsFeedbackSpan spans[2];
    int count = ws_feedback_rect_spans(320, 256, 0, LEFT, WIDTH, MARGIN, spans);
    assert(count == 1 && span_equals(&spans[0], 266, -54, 54));
}

static void test_right_edge_sprite_gets_right_band(void) {
    WsFeedbackSpan spans[2];
    int count = ws_feedback_rect_spans(576, 64, 256, LEFT, WIDTH, MARGIN, spans);
    assert(count == 1 && span_equals(&spans[0], 640, 320, 54));
}

static void test_full_width_sprite_gets_both_bands(void) {
    WsFeedbackSpan spans[2];
    int count = ws_feedback_rect_spans(320, 320, 0, LEFT, WIDTH, MARGIN, spans);
    assert(count == 2 && span_equals(&spans[1], 640, 320, 54));
}

static void test_inner_sprite_gets_no_band(void) {
    WsFeedbackSpan spans[2];
    assert(ws_feedback_rect_spans(400, 64, 80, LEFT, WIDTH, MARGIN, spans) == 0);
}

static void test_offscreen_sprite_gets_no_band(void) {
    WsFeedbackSpan spans[2];
    assert(ws_feedback_rect_spans(LEFT - 64, 32, 0, LEFT, WIDTH, MARGIN, spans) == 0);
    assert(ws_feedback_rect_spans(LEFT - 32, 32, 0, LEFT, WIDTH, MARGIN, spans) == 0);
    assert(ws_feedback_rect_spans(LEFT + WIDTH, 32, 0, LEFT, WIDTH, MARGIN, spans) == 0);
    assert(ws_feedback_rect_spans(LEFT + WIDTH + 16, 32, 0, LEFT, WIDTH, MARGIN, spans) == 0);
}

static void test_zero_margin_gets_no_band(void) {
    WsFeedbackSpan spans[2];
    assert(ws_feedback_rect_spans(320, 320, 0, LEFT, WIDTH, 0, spans) == 0);
}

static void test_empty_sprite_rejected(void) {
    WsFeedbackSpan spans[2];
    assert(ws_feedback_rect_spans(320, 0, 0, LEFT, WIDTH, MARGIN, spans) == 0);
}

/* A picture at 0,256 stored in two halves at 320,256 and 512,256. */
static void test_kept_sides(void) {
    WsKeptSide t[WS_KEPT_SIDES] = {{0}}, e;
    int32_t from[4];
    assert(!ws_kept_from_copy(&e, 1, 0, 320, 53, 426, 0, 256, 320, 256, 160, 240, 1024, 512, from));
    assert(ws_kept_from_copy(&t[0], 0, 0, 320, 53, 426, 0, 256, 320, 256, 160, 240, 1024, 512, from));
    assert(from[0] == 0 && from[1] == 256 && from[2] == 53 && from[3] == 240);
    assert(320 + t[0].to_x == 53 && 256 + t[0].to_y == 0);      /* just past its last column */
    assert(!ws_kept_from_copy(&e, 0, 0, 320, 53, 426, 160, 256, 512, 256, 160, 240, 1024, 512, from));
    assert(ws_kept_from_copy(&t[1], 1, 0, 320, 53, 426, 160, 256, 512, 256, 160, 240, 1024, 512, from));
    assert(from[0] == 373 && from[2] == 53 && 512 + 160 + t[1].to_x == 0);
    /* The middle of a picture, and one that goes on at the other edge of VRAM. */
    assert(!ws_kept_from_copy(&e, 0, 0, 320, 53, 426, 16, 0, 320, 256, 64, 64, 1024, 512, from));
    assert(!ws_kept_from_copy(&e, 0, 0, 320, 53, 426, 0, 0, 960, 256, 160, 64, 1024, 512, from));
    /* A copy onto itself. */
    assert(!ws_kept_from_copy(&e, 0, 0, 320, 53, 426, 0, 0, 0, 0, 2, 1, 1024, 512, from));
    /* A view moved all the way to one side has no margin there. */
    assert(!ws_kept_from_copy(&e, 0, 0, 320, 0, 426, 0, 0, 320, 256, 160, 64, 1024, 512, from));

    assert(ws_kept_next(t, 0, 320, 256, 240) == 0 && ws_kept_next(t, 0, 479, 0, 257) == 0);
    assert(ws_kept_next(t, 0, 480, 256, 240) == -1 && ws_kept_next(t, 1, 320, 256, 240) == -1);
    assert(ws_kept_next(t, 0, 320, 0, 256) == -1 && ws_kept_next(t, 0, 320, 496, 16) == -1);
    t[2] = t[0]; t[2].y = 100; t[2].h = 1;
    assert(ws_kept_next(t, 0, 320, 0, 512) == 2 && ws_kept_next(t, 0, 320, 101, 400) == 0);
    t[2].w = 0;
    assert(!ws_kept_written(t, 0, 0, 320, 512, 1024, 512) && !ws_kept_written(t, 480, 256, 32, 240, 1024, 512));
    assert(!ws_kept_written(t, 320, 496, 160, 16, 1024, 512) && !ws_kept_written(t, 672, 0, 352, 512, 1024, 512));
    assert(ws_kept_written(t, 1000, 500, 400, 30, 1024, 512) == 0);     /* columns to 375, rows to 17 */
    assert(ws_kept_written(t, 1000, 400, 400, 30, 1024, 512) == 1 && !t[0].w && t[1].w);
    assert(ws_kept_slot(t) == 0);
    for (int i = 0; i < WS_KEPT_SIDES; ++i) { t[i].w = 1; t[i].age = (uint32_t)(i + 5) % WS_KEPT_SIDES; }
    assert(ws_kept_slot(t) == 3);
}

/* Rows as a textured rectangle samples v: down, up, stretched, halved. */
static void test_rows(void) {
    static const int kinds[][3] = { { 30, 30, 1 }, { -30, 30, 1 }, { 4, 32, 0 }, { -4, 32, 0 }, { 480, 240, 0 }, { -7, 5, 0 }, { 3, 10, 0 }, { 0, 9, 0 } };
    for (unsigned i = 0; i < sizeof kinds / sizeof *kinds; ++i) {
        const int src_h = kinds[i][0], h = kinds[i][1];
        for (int scale = 1; scale < 5; ++scale)
            for (int top = -3; top < h; ++top)
                for (int bottom = top + 1; bottom < h + 3; ++bottom) {
                    WsFeedbackCopy c = { .src_y = 600, .src_h = src_h, .to = 2000, .dst_y = 0, .w = 1, .h = h };
                    if (!ws_feedback_seen(&c, top, bottom)) { assert(bottom <= 0); continue; }
                    int lo = 1 << 30, hi = -1;
                    for (int k = (top < 0 ? 0 : top) * scale; k < (bottom > h ? h : bottom) * scale; ++k) {
                        const int row = ws_feedback_row(&c, k, scale);
                        if (scale == 1) assert(row == 600 + src_h * k / h);
                        if (row < lo) lo = row;
                        if (row > hi) hi = row;
                    }
                    /* Never short; exact at the most detail there is. */
                    assert(c.from * scale <= lo && hi < c.to * scale);
                    if (kinds[i][2]) assert(c.from * scale == lo && hi + 1 == c.to * scale);
                }
    }
    WsFeedbackCopy c = { .src_y = 240, .src_h = -240, .from = 0, .to = 100, .dst_y = 10, .w = 1, .h = 240 };
    assert(ws_feedback_seen(&c, 0, 512) && c.from == 1 && c.to == 100);
    assert(!ws_feedback_seen(&c, 0, 100));                      /* rows 151..240 only */
}

int main(void) {
    test_left_edge_sprite_gets_left_band();
    test_right_edge_sprite_gets_right_band();
    test_full_width_sprite_gets_both_bands();
    test_inner_sprite_gets_no_band();
    test_offscreen_sprite_gets_no_band();
    test_zero_margin_gets_no_band();
    test_empty_sprite_rejected();
    test_kept_sides();
    test_rows();
    puts("ws_feedback_rect: all tests passed");
    return 0;
}
