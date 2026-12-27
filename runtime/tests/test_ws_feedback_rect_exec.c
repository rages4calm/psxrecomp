#ifdef NDEBUG
#undef NDEBUG
#endif

/* Tagged framebuffer sprites through the real GP0 handlers: where each margin's
 * source is looked for, among what a VRAM copy kept or in a framebuffer. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/gpu.c"

#define gr_wide_keep stub_keep
#define gr_wide_feedback_kept stub_kept
#define gr_wide_feedback_rect stub_feedback
#include "gpu_exec_stubs.inc"
#undef gr_wide_keep
#undef gr_wide_feedback_kept
#undef gr_wide_feedback_rect

typedef struct { int v[8]; } Call;
static Call keeps[4], kept[4], direct[4];
static int keep_count, kept_count, direct_count, have_kept;

void gr_wide_keep(int base, int width, int sx, int sy, int dx, int dy, int w, int h) {
    assert(keep_count < 4);
    keeps[keep_count++] = (Call){{ base, width, sx, sy, dx, dy, w, h }};
}
int gr_wide_feedback_kept(int right, int edge, int sx, int sy, int dx, int dy, int w, int h,
                          int r, int g, int b, int raw, int semi) {
    assert(kept_count < 4 && r == 0x10 && g == 0x20 && b == 0x30 && !raw && semi == -1);
    kept[kept_count++] = (Call){{ right, edge, sx, sy, dx, dy, w, h }};
    return have_kept;
}
void gr_wide_feedback_rect(int base, int sx, int sy, int dx, int dy, int w, int h,
                           int r, int g, int b, int raw, int semi) {
    assert(direct_count < 4 && r == 0x10 && g == 0x20 && b == 0x30 && !raw && semi == -1);
    direct[direct_count++] = (Call){{ base, sx, sy, dx, dy, w, h, 0 }};
}

enum { ADDR = 0x10004 };
static int is(const Call *c, const int v[8]) { return !memcmp(c->v, v, sizeof c->v); }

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
    kept_count = direct_count = 0;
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
    assert(keep_count == 1 && is(&keeps[0], (int[8]){ 0, W, 0, 256, 320, 256, 160, 240 }));

    /* The two halves of the stored picture, each beside one margin. */
    have_kept = 1;
    sprite(0, 0x115, 0, 1);
    assert(kept_count == 1 && !direct_count);
    assert(is(&kept[0], (int[8]){ 0, 320, 320 - M, 256, -M, 0, M, 240 }));
    sprite(160, 0x118, 0, 1);
    assert(kept_count == 1 && !direct_count);
    assert(is(&kept[0], (int[8]){ 1, 671, 672, 256, 320, 0, M, 240 }));

    /* Nothing kept: no framebuffer has those columns, the shown one has these. */
    have_kept = 0;
    sprite(0, 0x115, 0, 1);
    assert(kept_count == 1 && !direct_count);
    sprite(0, 0x110, 0, 1);
    assert(kept_count == 1 && direct_count == 1);
    assert(is(&direct[0], (int[8]){ 0, -M, 256, -M, 0, M, 240, 0 }));

    /* Only tagged ones, and nothing at 4:3. */
    ws_repeat_rect_tag_clear(ws_feedback_rect_tags);
    sprite(0, 0x115, 0, 0);
    assert(!kept_count && !direct_count);
    picture(0);
    copy(0, 256, 320, 256, 160, 240);
    sprite(0, 0x115, 0, 1);
    assert(!keep_count && !kept_count && !direct_count);
    puts("ws_feedback_rect_exec: all tests passed");
    return 0;
}
