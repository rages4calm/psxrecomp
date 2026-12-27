#ifdef NDEBUG
#undef NDEBUG
#endif

/* Tagged framebuffer sprites through the real GP0 handlers: where each margin's
 * source is looked for, and which copies may keep one. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/gpu.c"

#define gr_wide_keep stub_keep
#define gr_wide_feedback_side stub_side
#include "gpu_exec_stubs.inc"
#undef gr_wide_keep
#undef gr_wide_feedback_side

typedef struct { int v[10]; } Call;
static Call keeps[4], sides[4];
static int keep_count, side_count;

void gr_wide_keep(int base, int width, int sx, int sy, int dx, int dy, int w, int h) {
    assert(keep_count < 4);
    keeps[keep_count++] = (Call){{ base, width, sx, sy, dx, dy, w, h }};
}
static int blend = -1;
void gr_wide_feedback_side(int base, int right, int edge, const WsFeedbackCopy *c,
                           int r, int g, int b, int raw, int semi) {
    assert(side_count < 4 && r == 0x10 && g == 0x20 && b == 0x30 && !raw && semi == blend);
    sides[side_count++] = (Call){{ base, right, edge, c->src_x, c->src_y, c->dst_x, c->dst_y, c->w, c->h, c->src_h }};
}

enum { ADDR = 0x10004 };
static int is(const Call *c, const int v[10]) { return !memcmp(c->v, v, sizeof c->v); }

static void copy(int sx, int sy, int dx, int dy, int w, int h) {
    keep_count = 0;
    gp0_cmd_buf[0] = 0x80000000u;
    gp0_cmd_buf[1] = (uint32_t)(sx | sy << 16);
    gp0_cmd_buf[2] = (uint32_t)(dx | dy << 16);
    gp0_cmd_buf[3] = (uint32_t)(w | h << 16);
    gp0_words_needed = 4;
    gp0_execute_command();
}
/* A 15-bit sprite of 160x240 in the buffer drawn to. */
static void sprite(int x, int page, int u, int tagged) {
    const uint32_t w[4] = { 0x64302010u, (uint32_t)x, (uint32_t)u, 160u | 240u << 16 };
    side_count = 0;
    gp0_cmd_buf[0] = 0xE1000000u | (uint32_t)page;
    gp0_words_needed = 1;
    gp0_execute_command();
    memcpy(&test_ram[ADDR / 4u], w, sizeof w);
    memcpy(gp0_cmd_buf, w, sizeof w);
    if (tagged) gpu_ws_tag_feedback_rect(ADDR - 4u);
    gp0_cmd_source_addr = ADDR;
    gp0_words_needed = 4;
    gp0_execute_command();
    gp0_cmd_source_addr = UINT32_MAX;
}
/* A 15-bit quad: columns x0.. of w and rows y0, y1; slant moves one corner. */
static void quad(uint32_t op, int x0, int w, int y0, int y1, int page, int u0, int u1, int v0, int v1, int slant) {
#define XY(x, y) ((uint32_t)(x) & 0xFFFFu | (uint32_t)(y) << 16)
#define UV(u, v, more) ((uint32_t)(u) | (uint32_t)(v) << 8 | (uint32_t)(more) << 16)
    const uint32_t p[9] = { op << 24 | 0x302010u, XY(x0, y0), UV(u0, v0, 0), XY(x0 + w, y0 + slant), UV(u1, v0, page),
                            XY(x0, y1), UV(u0, v1, 0), XY(x0 + w, y1), UV(u1, v1, 0) };
    side_count = 0;
    memcpy(&test_ram[ADDR / 4u], p, sizeof p);
    memcpy(gp0_cmd_buf, p, sizeof p);
    gpu_ws_tag_feedback_rect(ADDR - 4u);
    gp0_cmd_source_addr = ADDR;
    gp0_words_needed = 9;
    gp0_execute_command();
    gp0_cmd_source_addr = UINT32_MAX;
}
static void picture(int wide) {
    memset(test_ram, 0, sizeof test_ram);
    gpu_reset_state(0);
    s_frame_count = 100;
    hres1 = 1;
    h_display_x1 = 0x200; h_display_x2 = 0xC00;
    v_display_y1 = 0x010; v_display_y2 = 0x100;
    display_area_y = 256;                               /* shown; the one drawn to is at 0,0 */
    draw_area_right = 319; draw_area_bottom = 239;
    ws_mode = wide ? 2 : 0;
    ws_cfg_num = wide ? 16 : 4; ws_cfg_den = wide ? 9 : 3;
    ws_full_2d = wide;
    ws_fb_n = 0;
    ws_fb_base[ws_fb_n++] = 0;
}

int main(void) {
    picture(1);
    const int W = (int)ws_disp_w(), M = draw_area_wide_x_margin();
    assert(W == 320 && M > 0);

    copy(0, 256, 320, 256, 160, 240);
    assert(keep_count == 1 && is(&keeps[0], (int[10]){ 0, W, 0, 256, 320, 256, 160, 240 }));

    /* The two halves of the stored picture, each beside one margin; no
     * framebuffer has those columns. */
    sprite(0, 0x115, 0, 1);
    assert(side_count == 1 && is(&sides[0], (int[10]){ -1, 0, 320, 320 - M, 256, -M, 0, M, 240, 240 }));
    sprite(160, 0x118, 0, 1);
    assert(side_count == 1 && is(&sides[0], (int[10]){ -1, 1, 671, 672, 256, 320, 0, M, 240, 240 }));
    /* The shown one has these. */
    sprite(0, 0x110, 0, 1);
    assert(side_count == 1 && is(&sides[0], (int[10]){ 0, 0, 0, -M, 256, -M, 0, M, 240, 240 }));

    /* Quads: upside down whichever row comes first, stretched and blended. */
    quad(0x2C, 0, 32, 30, 0, 0x115, 0, 32, 210, 240, 0);
    assert(side_count == 1 && is(&sides[0], (int[10]){ -1, 0, 320, 320 - M, 496, -M, 0, M, 30, -30 }));
    quad(0x2C, 0, 32, 0, 30, 0x115, 0, 32, 240, 210, 0);
    assert(side_count == 1 && is(&sides[0], (int[10]){ -1, 0, 320, 320 - M, 496, -M, 0, M, 30, -30 }));
    blend = 1;
    quad(0x2E, 160, 160, 205, 237, 0x138, 0, 160, 120, 124, 0);
    assert(side_count == 1 && is(&sides[0], (int[10]){ -1, 1, 671, 672, 376, 320, 205, M, 32, 4 }));
    blend = -1;
    /* Not one inside the picture, a slanted, a mirrored or a widened one. */
    quad(0x2C, 32, 32, 0, 30, 0x115, 32, 64, 210, 240, 0);  assert(!side_count);
    quad(0x2C, 0, 32, 0, 30, 0x115, 0, 32, 210, 240, 1);    assert(!side_count);
    quad(0x2C, 0, 32, 0, 30, 0x115, 32, 0, 210, 240, 0);    assert(!side_count);
    quad(0x2C, 0, 32, 0, 30, 0x115, 0, 16, 210, 240, 0);    assert(!side_count);

    /* Only tagged ones, and nothing at 4:3. */
    ws_repeat_rect_tag_clear(ws_feedback_rect_tags);
    sprite(0, 0x115, 0, 0);
    assert(!side_count);
    picture(0);
    copy(0, 256, 320, 256, 160, 240);
    sprite(0, 0x115, 0, 1);
    assert(!keep_count && !side_count);
    puts("ws_feedback_rect_exec: all tests passed");
    return 0;
}
