/* Smooth motion from named draw lists (presentation_list.c) on a real, hidden
 * OpenGL context, driven through the renderer facade the way gpu.c drives it.
 *   - the newer list drawn again at t = 1 is the native picture, at internal
 *     resolution, 4:3 and native-wide: every primitive kind is reproduced
 *   - half way, a named quad at x 10 then 20 is at 15 and an unnamed one is
 *     where the newer list has it, also in the pictures the window shows
 *   - guest VRAM is the same words with smooth motion on and off
 *   - what has just left the picture on the right or below is still there on the
 *     way back, as the older picture had it, though the renderer never drew it
 *   - with the PGXP depth buffer, perspective colours and widened seams too,
 *     and with mipmapped, anisotropic textures
 *   - the private target is no larger than the picture, also with a graphics card
 *     whose largest surface is, and says so when there is no room for it
 *   - what may glow and how deep it is, for post effects, as in the native one
 *   - with HD replacements: each primitive has the one its native draw had, also
 *     when the pack answers something else by then, and none is asked for again;
 *     a picture whose replacement was dropped is not drawn at all
 *   - a trail that copies the picture on screen goes on into the wide margins
 *     (gr_wide_feedback_rect), also once that picture has been drawn over
 * Original source-owned scene; no retail payload. */
#define main rt_fixture_main
#include "test_gl_render_thread.c"
#undef main
#include "presentation_list.c"
const GpuRenderBackend *gr_backend_table(void);
void gr_backend_table_replace(const GpuRenderBackend *table);
#include "ws_feedback_rect.h"

uint32_t g_psx_ram_size = 2u << 20;
static const GpuCommandTap *cmd_tap;
void gpu_set_command_tap(const GpuCommandTap *tap) { cmd_tap = tap; }
int psx_mod_gpu_dma_memory_contains(uint32_t address, uint32_t bytes) { (void)address; (void)bytes; return 0; }

enum { W = 320, H = 240, OT_BASE = 0x80010000 };
static int WIDE = 426, OFF = 53;        /* 16:9 */
static int s_widest = 426;              /* so far: the private target only grows */
static int s_on, s_res, s_buf, s_wide_on, s_packet;
static int s_deep;                      /* a scene for the depth buffer */
static int s_post;                      /* a post effect reads mask and depth */
static int s_trail;                     /* 1..: blend mode + 1 of a trail, 9 one moved aside, 10 one above raw */
static int s_leave;                     /* a sprite has a palette index that is not drawn */
static int s_store;                     /* the next picture stores the one on screen */
static int s_down;                      /* the first buffer starts at this line */
static int s_below;                     /* buffers one above the other, else side by side */
#define BX(b) (s_below ? 0 : (b) * W)
#define BY(b) ((s_below ? (b) * 256 : 0) + s_down)

/* A stand-in pack: 4x pictures for the scene's textures, one of the alpha
 * encodings each, or none; two in three are faded. s_hd_turn changes every answer. */
static int s_hd, s_hd_turn, s_hd_asked;
static int s_unchecked;                 /* nothing reads the mask bit back: opaque draws share batches */
static int hd_picture(uint16_t tp, const int limits[4], GpuHdTextureImage *image) {
    enum { SIDE = 1024, KINDS = 6 };
    static uint32_t *pixels[KINDS];
    ++s_hd_asked;
    const int kind = (limits[0] + limits[1] + (tp >> 7 & 3) + s_hd_turn) % KINDS;
    if (!kind) return 0;                    /* not in the pack: the PS1's texels */
    if (!pixels[kind]) {
        pixels[kind] = (uint32_t *)malloc(SIDE * SIDE * 4);
        for (int y = 0; y < SIDE; ++y) for (int x = 0; x < SIDE; ++x) {
            const uint32_t n = ((uint32_t)x * 2654435761u ^ (uint32_t)y * 40503u) + (uint32_t)kind * 77777u;
            const uint32_t a = (n >> 13 & 15) == 0 ? 0 : (n >> 17 & 3) == 0 ? 128 : 255;
            pixels[kind][y * SIDE + x] = (n >> 8 & 0xFFFFFF) | a << 24;
        }
    }
    image->rgba = (const uint8_t *)pixels[kind];
    image->width = image->height = SIDE; image->stride = SIDE * 4;
    image->cache_key = (uint64_t)kind; image->generation = 1;
    image->source_width = image->source_height = 256;
    image->alpha_mode = kind;
    const int fade = (limits[1] + limits[2] + s_hd_turn) % 3;   /* also of neighbours with one picture */
    for (int c = 0; fade && c < 3; ++c) {
        image->fade.gain[c] = -0.25f * (float)(fade + (c == s_hd_turn % 3));
        image->fade.lift[c] = fade == 2 ? 0.2f * (float)c : 0.0f;
    }
    return 1;
}

static void cmd(int opcode, int named) {
    const uint32_t at = OT_BASE + 64u * (uint32_t)s_packet++;
    if (named) psx_mod_draw_owner_range(at, at + 40, (uint64_t)s_packet, 0);
    g_prim_id = s_packet;
    if (cmd_tap) cmd_tap->command(at, (uint8_t)opcode);
    if (fixture_picture_tap && opcode >= 0x20 && opcode < 0x80)     /* as gpu.c does */
        fixture_picture_tap(GPU_PICTURE_DRAW, BX(s_buf ^ 1), BY(s_buf ^ 1), BX(s_buf ^ 1) + W - 1, BY(s_buf ^ 1) + H - 1);
}
static void upload(int x, int y, int w, int h, uint16_t seed) {
    static uint16_t p[64 * 64];
    for (int i = 0; i < w * h; ++i) p[i] = (uint16_t)((seed * (i + 3)) ^ (i >> 2)) & 0x7FFF;
    cmd(0xA0, 0);
    cpu_upload(x, y, w, h, p);
}

/* A 3D triangle of one colour or textured; z is its depth per corner. */
static void solid(int bx, int by, const float p[6], const float z[3], const uint32_t c[3], int textured) {
    int32_t at[6];
    for (int i = 0; i < 6; ++i) at[i] = (int32_t)((p[i] + (float)(i & 1 ? by : bx)) * 65536.0f);
#define PX(i) (at[(i) * 2] >> 16), (at[(i) * 2 + 1] >> 16)
    gr_set_precise_triangle(1, at[0], at[1], at[2], at[3], at[4], at[5]);
    gr_set_depth_triangle(1, z[0], z[1], z[2]);
    if (textured) {
        const int u = s_hd ? (int)z[1] / 500 % 5 : 0;       /* neighbours with other replacements */
        gr_set_perspective_triangle(1, 1024 / z[0], 1024 / z[1], 1024 / z[2]);
        cmd(0x34, 1);
        gr_draw_shaded_textured_triangle(PX(0), u, 0, c[0], PX(1), 63, 4, c[1], PX(2), 8, 63, c[2], 704, 256, 0x000B, 0);
    } else { cmd(0x30, 1); gr_draw_gouraud_triangle(PX(0), c[0], PX(1), c[1], PX(2), c[2]); }
    gr_set_perspective_triangle(0, 0, 0, 0);
}
static void depth_scene(int bx, int by, int m) {
    static const uint32_t warm[3] = { 0x2040F0, 0x3060E0, 0x1020A0 }, cool[3] = { 0xF08020, 0xC0A040, 0xA04010 };
    const float x = (float)m;
    for (int part = 0; part < 2; ++part) {
        const float y = 70 + (float)part * 70;
        /* Two that cross, then one behind both, one near the camera, a far one. */
        solid(bx, by, (float[6]){ 100 + x, y, 180.3f + x, y + 5.7f, 110.6f + x, y + 60 }, (float[3]){ 2000, 5000, 2600 }, warm, part);
        gr_draw_flat_rect(bx + 5, by + 5, 4, 4, 0x1234);
        solid(bx, by, (float[6]){ 100, y + 20.4f, 190.2f, y, 170.5f, y + 62 }, (float[3]){ 5200, 1900, 3000 }, cool, part);
        solid(bx, by, (float[6]){ 95, y - 4, 200, y - 3, 150, y + 66 }, (float[3]){ 5400, 5400, 5400 }, warm, part ^ 1);
        solid(bx, by, (float[6]){ 60, y + 30.5f, 130, y + 25.2f, 90, y + 64 }, (float[3]){ 900, 1500, 1200 }, cool, part);
        solid(bx, by, (float[6]){ -40 + x, y + 10, 90, y, 40, y + 50 }, (float[3]){ 70000, 90000, 66000 }, warm, part);
        /* A floor whose pieces meet in the middle of an edge. */
        solid(bx, by, (float[6]){ 210 + x, y, 300 + x, y + 3.3f, 212 + x, y + 60 }, (float[3]){ 3000, 3000, 2000 }, cool, part);
        solid(bx, by, (float[6]){ 300 + x, y + 3.3f, 256.1f + x, y + 31.7f, 330 + x, y + 58 }, (float[3]){ 3000, 2500, 2000 }, cool, part);
        solid(bx, by, (float[6]){ 256.1f + x, y + 31.7f, 212 + x, y + 60, 330 + x, y + 58 }, (float[3]){ 2500, 2000, 2000 }, cool, part);
    }
}

/* Right edge of what is seen of the picture, and the last column gpu.c still
 * sends: a view moved to the side sees less than that. */
static int seen_end(void) { return !s_wide_on ? W : s_wide_on == 3 ? WIDE - OFF - 7 - 3 : WIDE - OFF; }
static int sent_last(void) { return !s_wide_on ? W - 1 : WIDE - OFF - 1 + (s_wide_on == 3 ? 7 : 0); }
/* As gpu.c: a draw that misses the draw area is for the list only, if it wants it. */
static int wanted(int distance) { return distance <= 0 || (cmd_tap && cmd_tap->beside(distance)); }
static void wanted_end(int distance) { if (distance > 0) cmd_tap->beside_end(); }
/* Things on their way out: with m 40 nine pixels are left, with 50 none. */
static void leaving(int bx, int by, int m) {
    const int x = seen_end() + m - 49, y = H + m - 49, right = x - sent_last(), down = y - (H - 1);
    static const uint32_t c[3] = { 0x808080, 0x6090B0, 0xB09060 };
    if (s_deep) {
        gr_set_dither(1);
        cmd(0x34, 1);
        if (wanted(right)) {
            gr_set_precise_triangle(1, (bx + x) * 65536 + 8192, (by + 30) * 65536, (bx + x + 40) * 65536, (by + 32) * 65536,
                                    (bx + x + 2) * 65536, (by + 60) * 65536);
            gr_set_depth_triangle(1, 2500, 2500, 2000);
            gr_draw_shaded_textured_triangle(bx + x, by + 30, 0, 0, c[0], bx + x + 40, by + 32, 63, 4, c[1],
                                             bx + x + 2, by + 60, 8, 63, c[2], 704, 256, 0x000B, 0);
            wanted_end(right);
        }
        gr_set_dither(0);
        return;
    }
    cmd(0x60, 1);
    if (wanted(right)) { gr_draw_flat_rect(bx + x, by + 100, 16, 16, 0x7FFF); wanted_end(right); }
    cmd(0x64, 1);
    if (wanted(right)) { gr_draw_textured_rect(bx + x, by + 120, 16, 16, 1, 2, 704, 256, 0x000B); wanted_end(right); }
    cmd(0x34, 1);
    if (wanted(right)) {
        gr_draw_shaded_textured_triangle(bx + x, by + 140, 0, 0, c[0], bx + x + 40, by + 142, 63, 4, c[1],
                                         bx + x + 2, by + 180, 8, 63, c[2], 704, 256, 0x000B, 0);
        wanted_end(right);
    }
    cmd(0x66, 1);
    if (wanted(down)) {
        gr_set_semi_transparency(1, 1);
        gr_draw_textured_rect_scaled(bx + 150, by + y, 40, 20, 40, 5, 8, 35, 704, 256, 0x000B);
        wanted_end(down);
    }
    gr_set_semi_transparency(0, 0);
}

static void list(int begin) {
    if (cmd_tap) cmd_tap->list(begin);
    if (fixture_picture_tap) fixture_picture_tap(begin ? GPU_PICTURE_LIST_BEGIN : GPU_PICTURE_LIST_END, 0, 0, 0, 0);
}

/* The picture on screen once more over the new background, in strips, as a game
 * draws a motion trail; the edge ones go on into the margins, as in gpu.c. */
static void trail(int bx, int by) {
    const int fx = BX(s_buf), fy = BY(s_buf), semi = s_trail < 5 ? s_trail - 1 : s_trail == 9 ? 0 : -1;
    const int raw = s_trail == 10, first = s_packet;
    const int m = s_trail == 9 || semi < 0 ? 96 : 64;
    gr_set_semi_transparency(semi >= 0, semi < 0 ? 0 : semi);
    gr_set_color_modulation(m, m + 8, m - 8, raw);
    mask_bits(0, 0);
    for (int k = 0; k < 2; ++k) {           /* a copy onto itself changes nothing, whichever picture it is in */
        cmd(0x80, 0);
        gr_copy_rect(BX(k), BY(k) + 1, BX(k), BY(k) + 1, 2, 1);
        if (s_wide_on) gr_wide_keep(BX(k), W, BX(k), BY(k) + 1, BX(k), BY(k) + 1, 2, 1);
    }
    mask_bits(1, 0);
    for (int k = 0; k < 10; ++k) {
        const int aside = s_trail == 9 && (s_below || k < 9) ? 6 : 0;    /* never into the buffer drawn to */
        const int x = fx + k * 32 + aside, u = x & 63, y = fy + 1;
        if (s_packet % 3 == 2) ++s_packet;      /* not a stretched backdrop */
        cmd(raw ? 0x65 : 0x66, 1);
        gr_draw_textured_rect(bx + k * 32, by, 32, 238, u, y & 255, 0, 0, (uint16_t)(x >> 6 | (y >> 8) << 4 | 0x100));
        WsFeedbackSpan spans[2];
        const int n = s_wide_on ? ws_feedback_rect_spans(bx + k * 32, 32, x, bx, W, OFF, spans) : 0;
        for (int i = 0; i < n; ++i) {
            const int right = spans[i].dst_x >= bx;
            gr_wide_feedback_side(fx, right, right ? spans[i].src_x - 1 : spans[i].src_x + OFF,
                                  &(WsFeedbackCopy){ .src_x = spans[i].src_x, .src_y = y, .src_h = 238, .dst_x = spans[i].dst_x,
                                                     .dst_y = by, .w = spans[i].w, .h = 238 }, m, m + 8, m - 8, raw, semi);
        }
    }
    gr_set_semi_transparency(0, 0);
    gr_set_color_modulation(128, 128, 128, 0);
    while ((s_packet - first) % 3) ++s_packet;      /* the others keep their backdrop tags */
}

/* The picture on screen stored below or beside the buffers in two halves, as a
 * game does before an effect, and drawn from there: s_trail 11 darkened, 12 over
 * the picture so far, 13 upside down in squares, 14 its middle eight times as
 * high, blended. The copies are the first commands of a list. */
#define STORE_X (s_below ? 352 : 0)
enum { STORE_Y = 256 };
static void store(void) {
    const int fx = BX(s_buf), fy = BY(s_buf);
    if (s_wide_on) gr_wide_clear_margins(fx, fy, H, 0x02A0, 3);     /* green, to be seen again later */
    for (int y = 0; s_wide_on && s_trail > 12 && y < H; y += 2) gr_wide_clear_margins(fx, fy + y, 2, (uint16_t)(0x0200 | (y & 31)), 3);
    for (int k = 0; k < 2; ++k) {
        cmd(0x80, 0);
        gr_copy_rect(fx + k * 160, fy, STORE_X + k * 176, STORE_Y, 160, H);
        if (s_wide_on) gr_wide_keep(fx, W, fx + k * 160, fy, STORE_X + k * 176, STORE_Y, 160, H);
    }
    ++s_packet;
}
/* rows texture rows of the stored picture from row v on, h high, from y on. */
static void stored_part(int bx, int y, int h, int v, int rows, int m, int semi) {
    for (int k = 0; k < 2; ++k) {
        const int x = STORE_X + k * 176, u = x & 63;
        const uint16_t page = (uint16_t)(x >> 6 | (STORE_Y >> 8) << 4 | 0x100);
        if (s_packet % 3 == 2) ++s_packet;
        cmd(rows == h ? 0x64 : 0x2C, 1);
        if (rows == h) gr_draw_textured_rect(bx + k * 160, y, 160, h, u, v, 0, 0, page);
        else gr_draw_textured_rect_scaled(bx + k * 160, y, 160, h, u, v, u + 160, v + rows, 0, 0, page);
        WsFeedbackSpan spans[2];
        const int n = s_wide_on ? ws_feedback_rect_spans(bx + k * 160, 160, x, bx, W, OFF, spans) : 0;
        for (int i = 0; i < n; ++i) {
            const int right = spans[i].dst_x >= bx;
            gr_wide_feedback_side(-1, right, right ? spans[i].src_x - 1 : spans[i].src_x + OFF,
                                  &(WsFeedbackCopy){ .src_x = spans[i].src_x, .src_y = STORE_Y + v, .src_h = rows,
                                                     .dst_x = spans[i].dst_x, .dst_y = y, .w = OFF, .h = h }, m, m, m, 0, semi);
        }
    }
}
static void stored(int bx, int by) {
    const int over = s_trail == 12 || s_trail == 14, semi = over ? 0 : -1, m = over ? 128 : 72;
    gr_set_semi_transparency(semi >= 0, semi < 0 ? 0 : semi);
    gr_set_color_modulation(m, m, m, 0);
    if (s_trail == 13) for (int y = 0; y < H; y += 30) stored_part(bx, by + y, 30, H - y, -30, m, semi);
    else if (s_trail == 14) for (int y = -8; y < (int)H; y += 32) stored_part(bx, by + y, 32, 100 + y / 8, 4, m, semi);
    else stored_part(bx, by, H, STORE_Y & 255, H, m, semi);
    gr_set_semi_transparency(0, 0);
    gr_set_color_modulation(128, 128, 128, 0);
    while (s_packet % 3) ++s_packet;
}

/* One picture into the hidden buffer; m is how far the named things moved. */
static void picture(int m) {
    const int bx = BX(s_buf ^ 1), by = BY(s_buf ^ 1);
    list(1);
    s_packet = 0;
    gr_set_draw_area(bx, by, bx + W - 1, by + H - 1);
    gr_set_draw_offset(bx, by);
    if (s_wide_on) gr_wide_set_target(bx);
    if (s_wide_on == 3) gr_wide_set_view(1, 7, 4, 3);
    mask_bits(s_trail != 0, 0);             /* a trail blends where the picture it copies has bit 15 */
    gr_set_semi_transparency(0, 0);
    gr_set_dither(0);
    cmd(0x02, 0);
    gr_fill_rect(bx, by, W, H, 0x2104);
    if (s_wide_on) gr_wide_clear(bx, by, H, 0x2104);
    gr_set_color_modulation(128, 128, 128, 0);
    if (s_trail > 10) { if (s_store) store(); s_store = 0; stored(bx, by); }
    else if (s_trail) { cmd(0x60, 0); gr_draw_flat_rect(bx - OFF, by, WIDE, H, 0x2104); s_packet += 2; trail(bx, by); }
    cmd(0x60, 1); gr_draw_flat_rect(bx + 10 + m, by + 20, 16, 16, 0x001F);     /* red, named */
    cmd(0x60, 0); gr_draw_flat_rect(bx + 10 + m, by + 50, 16, 16, 0x03E0);     /* green, unnamed */
    leaving(bx, by, m);
    s_packet += 2;                          /* six packets or three: the others keep their backdrop tags */
    if (s_deep) {
        gr_set_dither(1);
        depth_scene(bx, by, m);
        gr_set_dither(0);
        if (s_deep == 2) {                  /* with the mask bit read back */
            mask_bits(0, 1);
            depth_scene(bx, by, m);
            mask_bits(0, 0);
        }
        cmd(0x60, 1); gr_draw_flat_rect(bx + 120, by + 90, 12, 60, 0x7FFF);   /* 2D over it */
        list(0);
        return;
    }
    gr_set_dither(1);
    cmd(0x30, 1); gr_draw_gouraud_triangle(bx - 40 + m, by + 80, 0x0000F8, bx + 90 + m, by + 85, 0x00F800,
                                           bx + 10, by + 130, 0xF80000);
    gr_set_precise_triangle(1, (bx + 100) * 65536 + 20000, (by + 80) * 65536 + 9000, (bx + 160) * 65536 + 7000,
                            (by + 90) * 65536, (bx + 110) * 65536, (by + 140) * 65536 + 31000);
    cmd(0x20, 1); gr_draw_flat_triangle(bx + 100, by + 80, bx + 160, by + 90, bx + 110, by + 140, 0x56B5);
    cmd(0x34, 1); gr_draw_shaded_textured_triangle(bx + 170, by + 80, 0, 0, 0x808080, bx + 230, by + 84, 63, 4, 0x6090B0,
                                                   bx + 172, by + 140, 8, 63, 0xB09060, 704, 256, 0x000B, 0);
    gr_set_precise_triangle(1, (bx + 240) * 65536, (by + 80) * 65536, (bx + 300) * 65536 + 40000, (by + 84) * 65536,
                            (bx + 242) * 65536, (by + 140) * 65536);
    gr_set_perspective_triangle(1, 1.0f, 0.4f, 0.7f);
    cmd(0x24, 1); gr_draw_textured_triangle(bx + 240, by + 80, 0, 0, bx + 300, by + 84, 63, 4, bx + 242, by + 140, 8, 63,
                                            704, 256, 0x000B);
    gr_set_texture_window(0x00083);
    cmd(0x24, 1); gr_draw_textured_triangle(bx + 250, by + 20, 0, 0, bx + 310, by + 24, 63, 4, bx + 252, by + 70, 8, 63,
                                            704, 256, 0x000B);
    gr_set_texture_window(0);
    gr_set_dither(0);
    cmd(0x64, 1); gr_draw_textured_rect(bx + 60 + m, by + 20, 48, 40, 3, 5, 704, 256, 0x000B);
    if (s_leave) {
        cmd(0x2C, 1); gr_draw_textured_rect(bx + 180 + m, by + 20, 48, 24, 3, 64, 704, 300, 0x808B);
        s_packet += 2;
    }
    cmd(0x2C, 1); gr_draw_textured_rect_scaled(bx + 120, by + 20, 40, 30, 40, 5, 8, 35, 704, 256, 0x000B);
    cmd(0x40, 1); gr_draw_line(bx + 10, by + 150, bx + 70 + m, by + 172, 0x7FFF);
    cmd(0x40, 1); gr_draw_line(bx + 80, by + 175, bx + 72, by + 150, 0x7C1F);
    cmd(0x50, 1); gr_draw_shaded_line(bx + 90, by + 150, 0x0000F8, bx + 91 + m, by + 178, 0xF8F800);
    for (int k = 0; k < 4; ++k) {
        gr_set_semi_transparency(1, k);
        cmd(0x62, 1); gr_draw_flat_rect(bx + 110 + k * 30, by + 150, 24, 20, 0x294A);
        cmd(0x66, 1); gr_draw_textured_rect(bx + 110 + k * 30, by + 160, 24, 20, k * 3, 0, 704, 256, 0x000B);
    }
    gr_set_semi_transparency(0, 0);
    mask_bits(1, 0);
    cmd(0x60, 1); gr_draw_flat_rect(bx + 240, by + 150, 20, 20, 0x4210);
    mask_bits(s_trail != 0, !s_unchecked);
    cmd(0x60, 1); gr_draw_flat_rect(bx + 230, by + 145, 50, 40, 0x7FE0);
    mask_bits(s_trail != 0, 0);
    /* The same texels uploaded twice in one frame, each drawn from. */
    upload(640, 100, 32, 16, (uint16_t)(0x1357 + m));
    cmd(0x64, 1); gr_draw_textured_rect(bx + 20, by + 190, 32, 16, 0, 100, 704, 256, 0x010A);
    upload(640, 100, 32, 16, (uint16_t)(0x2461 + m));
    cmd(0x64, 1); gr_draw_textured_rect(bx + 60, by + 190, 32, 16, 0, 100, 704, 256, 0x010A);
    /* Past both sides of the 4:3 picture, for the wide margins. */
    cmd(0x60, 1); gr_draw_flat_rect(bx - 45, by + 200, 60, 12, 0x03FF);
    cmd(0x60, 1); gr_draw_flat_rect(bx + 300, by + 200, 60, 12, 0x7C10);
    /* A full-screen fade. */
    gr_set_semi_transparency(1, 0);
    cmd(0x62, 0); gr_draw_flat_rect(bx, by + 0, W, H, 0x0C63);
    gr_set_semi_transparency(0, 0);
    list(0);
}
static void flip(void) {
    s_buf ^= 1;
    if (cmd_tap) cmd_tap->flip(BX(s_buf), BY(s_buf), W, H);
}
static int s_late;                          /* leave the present in the queue */
static _Atomic int s_go;
static void wait_here(void *user, uint64_t version) {
    (void)user;
    if (version) psx_presentation_gpu_release(version);
    while (!atomic_load(&s_go)) SDL_Delay(1);
}
static void vblank(void) {
    psx_draw_list_vblank(gl_renderer_accurate_blending() ? PSX_DRAW_LIST_ACCURATE : 0);
    if (!s_wide_on || !gl_renderer_present_wide_fbo_shutter(BX(s_buf), BY(s_buf), H, 0, WS_SHUTTER_OPEN_FULL))
        gl_renderer_present_vram(BX(s_buf), BY(s_buf), W, H, 0, 0);
    gl_renderer_render_thread_frame_boundary();
    if (s_late) return;
    if (gl_renderer_render_thread_active()) rt_drain();   /* a busy one may skip pictures */
}

/* x: where the picture starts in the surface; the private one holds only that. */
static uint8_t *grab(GLuint fbo, int x, int w) {
    const int y = BY(s_buf) - (fbo == s_pgpu_fbo ? s_pgpu_y : 0);
    if (fbo == s_pgpu_fbo) x -= s_pgpu_x;
    uint8_t *p = (uint8_t *)malloc((size_t)w * H * s_res * s_res * 4);
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(x * s_res, y * s_res, w * s_res, H * s_res, GL_RGBA, GL_UNSIGNED_BYTE, p);
    return p;
}
static void compare(const char *label, GLuint native, int nx, int px, int w) {
    uint8_t *a = grab(native, nx, w), *b = grab(s_pgpu_fbo, px, w);
    const int stride = w * s_res;
    int worst = 0, bad = 0, at = -1;
    for (int i = 0; i < stride * H * s_res; ++i)
        for (int c = 0; c < 3; ++c) {
            const int d = abs(a[i * 4 + c] - b[i * 4 + c]);
            if (d > worst) { worst = d; at = i; }
            if (d > 1) ++bad;
        }
    printf("%s scale %d: %d channels differ by more than 1, worst %d at %d,%d\n", label, s_res, bad,
           worst, at < 0 ? 0 : at % stride / s_res, at < 0 ? 0 : at / stride / s_res);
    if (getenv("MOTION_DUMP")) {
        char n[256]; snprintf(n, sizeof n, "%s/%s-%d-%d.ppm", getenv("MOTION_DUMP"), w == W ? "std" : "wide", s_res, s_below);
        FILE *f = fopen(n, "wb"); fprintf(f, "P6 %d %d 255\n", stride, H * s_res * 2);
        for (int k = 0; k < 2; ++k) for (int i = 0; i < stride * H * s_res; ++i) fwrite((k ? b : a) + i * 4, 1, 3, f);
        fclose(f);
    }
    /* A wide surface has other clip coordinates than the private target, so a
     * few pixels may round their dither the other way: one step of the console's
     * colour. How many depends on the driver (none to 22 pixels so far). */
    check(bad == 0 || (w != W && worst <= 8 && bad <= 100), label);
    free(a); free(b);
}
/* The older picture made again from the newer list, where things have left it,
 * next to the older picture itself: right strip, then the one below. Half way,
 * four pixels of each are left. */
static void check_left_strips(GLuint older, int nx, int px, int w) {
    const int shift = !s_wide_on ? 0 : s_wide_on == 3 ? OFF + 7 : OFF, stride = w * s_res, rows = H * s_res;
    const int end = (seen_end() + shift) * s_res;
    uint8_t *a, *b, *half, *newer;
    s_buf ^= 1; a = grab(older, nx, w); s_buf ^= 1;
    check(psx_draw_list_write_png("motion.png", 0.0), "picture at t = 0"); b = grab(s_pgpu_fbo, px, w);
    check(psx_draw_list_write_png("motion.png", 0.5), "picture at t = 0.5"); half = grab(s_pgpu_fbo, px, w);
    check(psx_draw_list_write_png("motion.png", 1.0), "picture at t = 1"); newer = grab(s_pgpu_fbo, px, w);
    int differ = 0, filled[2] = { 0, 0 };
    for (int y = 0; y < rows; ++y) for (int x = 0; x < stride; ++x) {
        const int right = x >= end - 9 * s_res && x < end &&
            (s_deep ? y >= 28 * s_res && y < 62 * s_res : y >= 98 * s_res && y < 185 * s_res);
        const int below = !s_deep && y >= rows - 9 * s_res && x >= (150 + shift) * s_res && x < (190 + shift) * s_res;
        if (!right && !below) continue;
        const uint8_t *p = a + (y * stride + x) * 4, *q = b + (y * stride + x) * 4;
        const uint8_t *h = half + (y * stride + x) * 4, *n = newer + (y * stride + x) * 4;
        int worst = 0, moved = 0;
        for (int c = 0; c < 3; ++c) {
            if (abs(p[c] - q[c]) > worst) worst = abs(p[c] - q[c]);
            moved |= abs(h[c] - n[c]) > 1;
        }
        differ += worst > (w == W ? 1 : 8);
        if (right ? x >= end - 4 * s_res : y >= rows - 4 * s_res) filled[right ? 0 : 1] += moved;
    }
    printf("left strips scale %d: %d pixels unlike the older picture, %d and %d filled half way\n", s_res, differ,
           filled[0] / (s_res * s_res), filled[1] / (s_res * s_res));
    check(differ == 0, "what has left is as the older picture had it");
    /* A stretched backdrop goes further out than this; the sprite below may have
     * a replacement with little to see. */
    if (s_wide_on != 2) check(filled[0] > 40 * s_res * s_res && (s_deep || s_hd || filled[1] > 80 * s_res * s_res), "no gap at the edge half way");
    free(a); free(b); free(half); free(newer);
}
static void check_target_size(int w) {
    GLint tw = 0, th = 0;
    p_glBindRenderbuffer(PSXGL_RENDERBUFFER, s_pgpu_stencil);
    p_glGetRenderbufferParameteriv(PSXGL_RENDERBUFFER, 0x8D42 /* WIDTH */, &tw);
    p_glGetRenderbufferParameteriv(PSXGL_RENDERBUFFER, 0x8D43 /* HEIGHT */, &th);
    check(tw >= w * s_res && tw <= s_widest * s_res && th >= H * s_res && th <= (H + 3) * s_res, "the private target is as large as the picture");
}
/* A displayed picture as the post effects see it: 255 where it may glow, or
 * its depth, first of four values a pixel (all that OpenGL ES reads back).
 * rb: the depth and stencil of its w x h surface. */
static uint8_t *post_input(GLuint fbo, GLuint rb, int w, int h, int x, int y, int depth) {
    const int r[4] = { x * s_res, y * s_res, (x + W) * s_res, (y + H) * s_res };
    uint8_t *p = (uint8_t *)calloc((size_t)W * H * s_res * s_res, 16);
    if (depth) {
        s_sdepth[0].rb = 0;
        pfx_surf_depth(0, fbo, rb, w * s_res, h * s_res);
        s_mask_src_valid = 0;
        (void)pfx_depth_build(1, W * s_res, H * s_res);
        pfx_depth_map(0, r, 0, W * s_res, H * s_res);
        p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, s_depth_fbo);
#if defined(PSX_GL_ES)
        es_fb_use(1);
        es_ReadPixels(0, 0, W * s_res, H * s_res, GL_RGBA, GL_FLOAT, p);   /* glReadPixels: bytes only */
#else
        glReadPixels(0, 0, W * s_res, H * s_res, GL_RGBA, GL_FLOAT, p);
#endif
    } else {
        if (!s_mask_prog) (void)pfx_mask_build(0, W, H);
        s_smask[0].rb = 0;
        pfx_surf_mask(0, rb, w * s_res, h * s_res, r);
        p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, s_smask[0].fbo);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(r[0], r[1], W * s_res, H * s_res, GL_RGBA, GL_UNSIGNED_BYTE, p);
    }
    s_smask[0].rb = s_sdepth[0].rb = 0;
    return p;
}
static void compare_post_inputs(void) {
    check(pfx_surface_rb(s_pgpu_fbo) == s_pgpu_stencil, "post effects read the picture's own mask and depth");
    for (int depth = 0; depth < 2; ++depth) {
        uint8_t *a = post_input(s_hr_fbo, s_hr_rb, VRAM_W, VRAM_H, BX(s_buf), BY(s_buf), depth);
        uint8_t *b = post_input(s_pgpu_fbo, s_pgpu_stencil, s_pgpu_w, s_pgpu_h, BX(s_buf) - s_pgpu_x, BY(s_buf) - s_pgpu_y, depth);
        int bad = 0, set = 0;
        for (int i = 0; i < W * H * s_res * s_res; ++i) {
            /* Nothing 3D: no depth, also when the surface still has an older one. */
            const float va = !depth ? a[i * 4] : s_deep ? ((float *)a)[i * 4] : 0;
            const float vb = depth ? ((float *)b)[i * 4] : b[i * 4];
            set += va != 0;
            bad += fabsf(va - vb) > va * 0.0001f;
        }
        printf("%s scale %d: %d pixels, %d differ\n", depth ? "depth" : "mask", s_res, set, bad);
        check(bad == 0 && (set || (depth && !s_deep)), depth ? "depth equals native" : "mask equals native");
        free(a); free(b);
    }
}
/* Left edge, in native pixels, of the first strongly red / green run in a row
 * of an image (bottom-up or not: the row is given in image rows). */
static double edge(const uint8_t *p, int stride, int row, int green) {
    /* Three screens wide, stretched backdrop shows left of the middle. */
    for (int x = WIDE > 1024 && s_wide_on == 1 ? OFF * s_res : 0; x < stride; ++x) {
        const uint8_t *q = p + (size_t)(row * stride + x) * 4;
        if (q[green] > 100 && q[1 - green] < 60 && q[2] < 60) return (double)x / s_res;
    }
    return -1;
}

/* The named quad's place in the pictures the window showed. */
static void check_shown(int n, const double *want, int shift) {
    check(psx_present_seq_count() == n, "number of shown pictures");
    for (int i = 0; i < n; ++i) {
        int iw, ih, kind; uint64_t t;
        const uint8_t *q = psx_present_seq_get(i, &iw, &ih, &kind, &t);
        if (!q) { check(0, "shown picture"); continue; }
        const double at = edge(q, iw, 28 * s_res, 0) - shift;
        printf("shown %d: %.2f\n", i, at);
        check(at == want[i], "shown picture position");
    }
}

/* Nothing in the depth scene has the mask bit but its texels with bit 15:
 * a widened, flat-coloured triangle leaves the words under it without. */
static void check_mask_bits(void) {
    static uint16_t p[60 * 20];
    int set = 0;
    gr_vram_transfer_out(BX(s_buf) + 20, BY(s_buf) + 84, 60, 20, p);
    for (int i = 0; i < 60 * 20; ++i) set += p[i] >> 15;
    gr_vram_transfer_out(BX(s_buf) + 225, BY(s_buf) + 76, 60, 20, p);
    for (int i = 0; i < 60 * 20; ++i) set += p[i] >> 15;
    check(set == 0, "flat 3D triangles do not set the mask bit");
}

/* With what the trail copied drawn over: the same picture. */
static void check_trail(void) {
    const int bx = BX(s_buf ^ 1);
    uint8_t *a = grab(s_pgpu_fbo, 0, WIDE);
    const Side *side = G.shown->side + (s_trail > 10 ? SIDES_SHOWN : 0);
    check(side[0].version && side[1].version, "a copy of either margin");
    check(side[0].r.w <= OFF + 10 && side[1].r.w <= OFF + 10, "of the margins alone");
    gr_wide_set_target(bx);
    gr_wide_clear(bx, BY(s_buf ^ 1), H, 0x7C1F);
    for (int k = 0; s_trail > 10 && k < WS_KEPT_SIDES; ++k) gr_backend_table()->wide_keep(k, bx, 0, BY(s_buf ^ 1), OFF, H);
    gr_wide_set_target(BX(s_buf));
    check(psx_draw_list_write_png("motion.png", 1.0), "picture at t = 1 once more");
    uint8_t *b = grab(s_pgpu_fbo, 0, WIDE);
    check(!memcmp(a, b, (size_t)WIDE * H * s_res * s_res * 4), "the trail reads the picture as it was");
    /* The strips meet the margins without a step. One moved aside reads what lies
     * beside the picture in VRAM, a raw one keeps every edge. */
    if (s_trail > 10)
        for (int e = 0; e < 2 && s_trail < 13; ++e) {
            const uint8_t *q = b + (size_t)(120 * s_res * WIDE * s_res + (e ? WIDE - 8 : 8) * s_res) * 4;
            check(q[1] > q[0] + 20 && q[1] > q[2] + 20, "the margins of the stored picture");
        }
    int step = 0;
    for (int y = 60 * s_res; y < 180 * s_res; ++y)
        for (int e = 0; e < 2; ++e) {
            const int x = ((e ? WIDE - OFF : OFF) + (s_wide_on == 3 ? 7 : 0)) * s_res;
            const uint8_t *q = b + (size_t)(y * WIDE * s_res + x) * 4;
            for (int c = 0; c < 3; ++c) step += abs(q[c] - q[c - 4]) > 8;
        }
    printf("trail %d: margins %dx%d and %dx%d copied, step %d\n", s_trail, side[0].r.w, side[0].r.h, side[1].r.w,
           side[1].r.h, step);
    check(s_trail > 8 || WIDE > 1024 || step <= 2 * s_res, "margins and middle fit together");
    free(a); free(b);
}
static uint64_t run(int on, int wide, int scale, int threaded) {
    char stats[2048];
    s_on = on; s_wide_on = wide; s_res = scale; s_buf = 0;
    gl_renderer_step_internal_scale_now(scale);
    g_bg_full = wide == 2;                  /* a stretched backdrop: no 4:3 middle */
    gr_wide_set_view(0, 0, 0, 0);
    if (wide) gr_wide_configure(WIDE, OFF); else { gr_wide_disable_target(); gr_wide_configure(0, 0); }
    if (threaded) check(gl_renderer_render_thread_start(2) == 1, "render thread started");
    psx_draw_list_set_mode(on ? PSX_SMOOTH_MOTION_60 : PSX_SMOOTH_MOTION_OFF);
    if (on) psx_mod_draw_interpolation_config(0, 0, 0);
    psx_draw_list_vblank(0);
    check((cmd_tap != NULL) == on, "installed only when on");
    const int shift = !wide ? 0 : wide == 3 ? OFF + 7 : OFF;
    const int stretched = wide > 1 && WIDE > 1024;      /* backdrop four times as wide covers what is measured */
    psx_present_seq_start(0);
    for (int b = 0; s_trail && b < 2; ++b) {    /* a trail starts from what is there */
        gr_set_draw_area(0, 0, 1023, 511);
        gr_fill_rect(BX(b), BY(b), W, H, 0x2104);
        if (wide) gr_wide_clear(BX(b), BY(b), H, 0x2104);
        if (s_trail > 10) gr_fill_rect(STORE_X + b * 176, STORE_Y, 160, H, 0);
    }
    for (int f = 0; f < 6; ++f) {
        if (threaded && f == 3) { psx_present_seq_start(3); }
        s_store = f == 1;
        picture(f * 10);
        vblank(); vblank();
        flip();
    }
    vblank();
    if (s_deep) check_mask_bits();
    if (on) {
        check(psx_draw_list_stats_json(stats, sizeof stats), "stats");
        printf("%s\n", stats);
        check(psx_draw_list_write_png("motion.png", 1.0), "picture at t = 1");
        check_target_size(wide ? WIDE : W);
        /* The last pair is the shown frame and the one before it. */
        if (wide) {
            GLuint fbo = 0;
            for (int i = 0; i < WIDE_MAX_SURF; ++i) if (s_wide_fbo[i] && s_wide_base[i] == BX(s_buf)) fbo = s_wide_fbo[i];
            check(fbo != 0, "wide surface");
            compare("wide replay equals native", fbo, 0, 0, WIDE);
            for (int i = 0; i < WIDE_MAX_SURF; ++i) if (s_wide_fbo[i] && s_wide_base[i] == BX(s_buf ^ 1)) fbo = s_wide_fbo[i];
            if (s_trail) check_trail();
            if (!s_trail) check_left_strips(fbo, 0, 0, WIDE);
        } else {
            compare("replay equals native", s_hr_fbo, BX(s_buf), BX(s_buf), W);
            if (!s_trail) check_left_strips(s_hr_fbo, BX(s_buf ^ 1), BX(s_buf), W);
        }
        if (s_hd) {                         /* what the pack says by now does not matter */
            const int asked = s_hd_asked;
            ++s_hd_turn;
            check(psx_draw_list_write_png("motion.png", 1.0) && s_hd_asked == asked, "no replacement is looked up again");
            --s_hd_turn;
            if (!wide) compare("replay keeps each draw's replacement", s_hr_fbo, BX(s_buf), BX(s_buf), W);
            check(strstr(stats, "\"replacement_textures\":0") != NULL, "no picture refused for its replacements");
        }
        if (s_post && !wide) compare_post_inputs();
        check(psx_draw_list_write_png("motion.png", 0.5), "picture at t = 0.5");
        const int x = wide ? 0 : BX(s_buf), w = wide ? WIDE : W;
        uint8_t *p = grab(s_pgpu_fbo, x, w);
        const double red = edge(p, w * scale, 28 * scale, 0), green = edge(p, w * scale, 58 * scale, 1);
        printf("half way: named %.2f, unnamed %.2f\n", red - shift, green - shift);
        /* Every third packet is tagged as backdrop; without a 4:3 middle it is stretched. */
        const double still = wide >= 2 ? (60 - 160) * (double)WIDE / W + 160 : 60;
        if (s_trail < 2 && !stretched) check(red - shift == 55 && fabs(green - shift - still) < 0.6, "named quad half way, unnamed as in the newer list");
        free(p);
        /* What the window showed: as drawn, half way, as drawn. */
        if (threaded && s_trail < 2 && !stretched) check_shown(3, (double[3]){ 30, 35, 40 }, shift);
    }
    if (threaded) {
        /* Two flips between two presents: the same rectangle, a new picture. */
        vblank();                           /* gives the context back to the render thread */
        check(psx_presentation_gpu_has_provider() == on && !rt_held(), "asking for a provider takes no context");
        psx_present_seq_start(2);
        for (int m = 60; m <= 80; m += 10) {
            picture(m);
            rt_drain();                     /* room for the next one's snapshots */
            if (m < 80) flip();
        }
        /* Both presents are recorded before the render thread shows the first. */
        check(psx_presentation_gpu_snapshot_async(wait_here, NULL) == 1, "the render thread waits");
        s_late = 1; vblank(); vblank(); s_late = 0;
        atomic_store(&s_go, 1); rt_drain();
        atomic_store(&s_go, 0);
        if (on && s_trail < 2 && !stretched) check_shown(2, (double[2]){ 80, 85 }, shift);
    }
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_OFF);
    psx_draw_list_vblank(0);
    check(cmd_tap == NULL, "off removes it");
    static uint16_t out[1024 * 512];
    gr_vram_transfer_out(0, 0, 1024, 512, out);
    if (threaded) gl_renderer_render_thread_stop();
    return fnv(out, sizeof out, 0xcbf29ce484222325ull);
}

static void both(int wide, int scale, int threaded) {
    printf("-- below %d deep %d wide %d scale %d thread %d\n", s_below, s_deep, wide, scale, threaded);
    const uint64_t off = run(0, wide, scale, threaded), on = run(1, wide, scale, threaded);
    check(on == off, "guest VRAM is the same on and off");
}
/* No room for the private target: native pictures, and the reason. */
static void no_room(void) {
    const uint64_t budget = s_vram_budget;
    for (int room = 0; room < 2; ++room) {
        s_vram_budget = room ? budget : 1u << 20;
        s_wide_on = 0; s_res = 2 + room; s_buf = 0;
        gl_renderer_step_internal_scale_now(s_res);
        gr_wide_disable_target(); gr_wide_configure(0, 0);
        psx_draw_list_set_mode(PSX_SMOOTH_MOTION_60);
        psx_draw_list_vblank(0);
        for (int f = 0; f < 4; ++f) { picture(f * 10); vblank(); vblank(); flip(); }
        const char *why = psx_mod_draw_interpolation_reason();
        printf("budget %llu MiB: %s\n", (unsigned long long)(s_vram_budget >> 20), why);
        check(psx_draw_list_write_png("motion.png", 0.5) == room, "a picture only with room for it");
        check(!strcmp(why, room ? "none" : "too_large"), "the reason says too large");
        psx_draw_list_set_mode(PSX_SMOOTH_MOTION_OFF);
        psx_draw_list_vblank(0);
    }
}
/* The renderer dropped the pictures of a list: native, and the reason. */
static void dropped(void) {
    s_wide_on = 0; s_res = 2; s_buf = 0;
    gl_renderer_step_internal_scale_now(s_res);
    gr_wide_disable_target(); gr_wide_configure(0, 0);
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_60);
    psx_draw_list_vblank(0);
    for (int f = 0; f < 4; ++f) { picture(f * 10); vblank(); vblank(); flip(); }
    check(psx_draw_list_write_png("motion.png", 0.5), "a picture with its replacements");
    gl_renderer_clear_hd_texture_cache();
    check(!psx_draw_list_write_png("motion.png", 0.5), "no picture without them");
    check(!strcmp(psx_mod_draw_interpolation_reason(), "replacement_textures"), "the reason says so");
    for (int f = 4; f < 7; ++f) { picture(f * 10); vblank(); vblank(); flip(); }
    check(psx_draw_list_write_png("motion.png", 0.5), "drawn again, it goes on");
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_OFF);
    psx_draw_list_vblank(0);
}
/* Trails: every blend mode, an opaque and a raw one, and one a little aside. */
static int s_calls, s_call[8][4];           /* source, its row, the row drawn to, rows */
static void count_feedback(int base, const WsFeedbackCopy *copy, int r, int g, int b, int raw, int semi) {
    (void)r; (void)g; (void)b; (void)raw; (void)semi;
    /* 1:1: the part drawn. */
    const int c[4] = { base, copy->from, copy->dst_y + copy->from - copy->src_y, copy->to - copy->from };
    if (s_calls < 8) memcpy(s_call[s_calls], c, sizeof c);
    ++s_calls;
}
/* Every row of the margins is the row the middle has there, whichever way and
 * however much the picture is turned or stretched, and from whichever surface.
 * Simple ratios: at others the GPU's own sample point, 1/64 pixel off, may take
 * the next row one output pixel early. */
static void rows_fit(void) {
    static const int kinds[][4] = { { 239, -240, 0, 240 }, { 230, -30, 60, 30 }, { 120, 4, 40, 32 }, { 124, -4, 40, 32 },
                                    { 20, 60, -20, 90 }, { 200, -50, 200, 150 }, { 0, 240, 0, 240 } };
    s_below = s_wide_on = 1; s_buf = 0;
    gr_set_semi_transparency(0, 0);
    gr_set_color_modulation(128, 128, 128, 0);
    mask_bits(0, 0);
    for (int scale = 1; scale < 5; ++scale) {
        s_res = scale;
        gl_renderer_step_internal_scale_now(scale);
        gr_wide_configure(WIDE, OFF);
        gr_set_draw_area(0, 0, 1023, 511);
        gr_wide_set_target(0);
        gr_wide_clear(0, 0, 512, 0);
        for (int y = 0; y < H; ++y) {
            gr_fill_rect(0, y, W, 1, (uint16_t)(0x421 + y * 4));
            gr_wide_clear(0, y, 1, (uint16_t)(0x421 + y * 4));
        }
        for (int from = 0; from < 2; ++from) {          /* stored, or the framebuffer's own on the same surface */
            if (!from) for (int k = 0; k < 2; ++k) {
                gr_copy_rect(k * 160, 0, 352 + k * 176, STORE_Y, 160, H);
                gr_wide_keep(0, W, k * 160, 0, 352 + k * 176, STORE_Y, 160, H);
            }
            gr_set_draw_area(0, 256, W - 1, 256 + H - 1);
            for (unsigned i = 0; i < sizeof kinds / sizeof *kinds; ++i) {
                const int *r = kinds[i];
                gr_wide_clear(0, 256, H, 0);
                gr_fill_rect(0, 256, W, H, 0);
                if (!from) stored_part(0, 256 + r[2], r[3], r[0], r[1], 128, -1);
                else {
                    gr_draw_textured_rect_scaled(0, 256 + r[2], 64, r[3], 0, r[0], 64, r[0] + r[1], 0, 0, 0x100);
                    for (int e = 0; e < 2; ++e)
                        gr_wide_feedback_side(0, e, e ? W - 1 : 0, &(WsFeedbackCopy){ .src_x = e ? W : -OFF, .src_y = r[0],
                            .src_h = r[1], .dst_x = e ? W : -OFF, .dst_y = 256 + r[2], .w = OFF, .h = r[3] }, 128, 128, 128, 0, -1);
                }
                gr_set_semi_transparency(0, 0);         /* hands the batch over */
                flush_flat_batch(); flush_tex_batch(); hiw_flush_queue();
                const int top = r[2] < 0 ? 0 : r[2], end = r[2] + r[3] > (int)H ? (int)H : r[2] + r[3], n = WIDE * scale;
                uint8_t *p = (uint8_t *)malloc((size_t)n * H * scale * 4), *mid = (uint8_t *)malloc(H * scale * 4);
                p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, g_wide_cur);
                glReadPixels(0, 256 * scale, n, H * scale, GL_RGBA, GL_UNSIGNED_BYTE, p);
                p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, s_hr_fbo);
                glReadPixels(5 * scale, 256 * scale, 1, H * scale, GL_RGBA, GL_UNSIGNED_BYTE, mid);
                p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, 0);
                int other = 0, empty = 0;
                for (int y = top * scale; y < end * scale; ++y) {
                    const uint8_t *q = p + (size_t)y * n * 4, *middle = mid + y * 4;
                    for (int c = 0; c < 3; ++c)     /* a blend rounds; the next row is further off */
                        other += abs(q[c] - middle[c]) > 1 || abs(q[(n - 1) * 4 + c] - middle[c]) > 1;
                    empty += !middle[0] && !middle[1] && !middle[2];
                }
                if (other || empty) printf("rows %u from %d scale %d: %d differ, %d empty\n", i, from, scale, other, empty);
                check(!other && !empty, "the margins have the middle's rows");
                free(p); free(mid);
            }
            gr_set_draw_area(0, 0, 1023, 511);
        }
    }
    gr_wide_forget_kept();
    gr_wide_disable_target();
}
static void trails(void) {
    static const int kinds[] = { 1, 2, 3, 4, 5, 10, 9 };
    for (int accurate = 0; accurate < 2; ++accurate) {
        s_below = accurate;                 /* one above the other they share a wide surface */
        gl_renderer_set_accurate_blending(accurate);
        for (int k = 0; k < 7; ++k) {
            s_trail = kinds[k];
            both(k == 1 ? 3 : 1, k & 1 ? 1 : 4, k >> 1 & 1);
        }
        s_trail = 1;
        both(0, 4, 0); both(2, 4, 1);
        s_below ^= 1; both(1, 4, 0); both(3, 1, 1);
    }
    for (s_trail = 11; s_trail < 15; ++s_trail)
        for (s_below = 0; s_below < 2; ++s_below) {
            both(1, s_below ? 4 : 1, s_trail & 1); both(3, s_below ? 1 : 4, s_below);
            both(0, 4, 0);
        }
    /* Kept until something else is there. */
    const GpuRenderBackend *real = gr_backend_table();
    GpuRenderBackend counting = *real;
    counting.wide_feedback_rect = count_feedback;
    gr_backend_table_replace(&counting);
    s_below = s_wide_on = 1; s_buf = 0;
    gr_wide_configure(WIDE, OFF);
    gr_set_draw_area(0, 0, 1023, 511);
    for (int k = 0; k < 6; ++k) {
        store(); s_calls = 0; s_trail = 11; stored(0, 256);
        check(s_calls == 2, "kept");
        gr_copy_rect(STORE_X, STORE_Y, STORE_X, STORE_Y, 2, 1);
        const int x = STORE_X + 159, y = STORE_Y + H - 1;       /* one pixel of the left half */
        if (k == 0) gr_fill_rect(x, y, 16, 1, 0);
        if (k == 1) cpu_upload(x, y, 1, 1, &(uint16_t){ 1 });
        if (k == 2) gr_copy_rect(0, 0, x, y, 4, 4);
        if (k == 3) gr_draw_flat_rect(x, y, 2, 2, 0x7FFF);
        if (k == 4) gr_draw_flat_triangle(x - 8, y - 8, x + 8, y - 8, x, y + 8, 0x7FFF);
        if (k == 5) gr_wide_forget_kept();
        s_calls = 0; stored(0, 256);
        check(s_calls == (k < 5), "only the half drawn over is forgotten");
    }
    /* One row kept of a framebuffer: the others are its own. */
    gr_wide_keep(0, W, 0, 0, 0, 100, 2, 1);
    s_calls = 0;
    gr_wide_feedback_side(0, 0, 0, &(WsFeedbackCopy){ .src_x = -OFF, .src_y = 1, .src_h = 238, .dst_x = -OFF, .dst_y = 256,
                                                     .w = OFF, .h = 238 }, 128, 128, 128, 1, -1);
    check(s_calls == 3 && s_call[0][0] == 0 && s_call[0][1] == 1 && s_call[0][2] == 256 && s_call[0][3] == 99 &&
          s_call[1][0] < -1 && s_call[1][1] == 0 && s_call[1][2] == 355 && s_call[1][3] == 1 &&
          s_call[2][0] == 0 && s_call[2][1] == 101 && s_call[2][2] == 356 && s_call[2][3] == 138, "the rows beside a kept one");
    gr_wide_forget_kept();
    gr_backend_table_replace(real);
    gr_wide_disable_target();
    rows_fit();
    s_trail = 0;
    s_below = 1;
}
/* 48:9: wider than VRAM. */
static void three_screens(void) {
    WIDE = s_widest = 1280; OFF = 480;
    both(1, 1, 0); both(1, 2, 1); both(2, 2, 0); both(3, 1, 1);
    s_deep = 1; both(1, 2, 0); s_deep = 0;
    s_trail = 1; both(1, 2, 0);
    s_trail = 11; both(1, 1, 1);
    s_trail = 0;
    WIDE = 426; OFF = 53;
}
static void replacements(void) {
    s_hd = 1; test_hd_image = hd_picture;
    gl_renderer_set_hd_texture_mode(1);
    for (s_hd_turn = 0; s_hd_turn < 6; ++s_hd_turn)     /* every encoding on every primitive */
        for (int wide = 0; wide < 2; ++wide) {
            s_unchecked = wide ^ (s_hd_turn & 1);
            both(wide, s_hd_turn & 1 ? 4 : 1, s_hd_turn / 2 & 1);
        }
    s_unchecked = 0;
    gr_set_texture_filter(1);
    both(0, 4, 0);
    gr_set_texture_filter(0);
    s_hd_turn = 0;
    gl_renderer_set_pgxp_depth(1);
    for (s_deep = 1; s_deep < 3; ++s_deep) both(0, 4, s_deep - 1);
    s_deep = 0;
    gl_renderer_set_pgxp_depth(0);
    dropped();
    gl_renderer_set_hd_texture_mode(0);
    s_hd = 0; test_hd_image = NULL;
}
/* A four-cornered polygon is a rectangle in one picture and slanted in the next,
 * also one sent mirrored: half way it is whole. The first pictures have none to come from. */
static void turning_tiles(int wide, int scale) {
    static const uint8_t slanted[] = { 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 1 };
    enum { SIZE = 32, SLANT = 6, STEPS = sizeof slanted };
    s_wide_on = wide; s_res = scale; s_buf = 0;
    gl_renderer_step_internal_scale_now(scale);
    g_bg_full = 0;
    gr_wide_set_view(0, 0, 0, 0);
    if (wide) gr_wide_configure(WIDE, OFF); else { gr_wide_disable_target(); gr_wide_configure(0, 0); }
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_60);
    psx_mod_draw_interpolation_config(0, 0, 0);
    psx_draw_list_vblank(0);
    gr_set_semi_transparency(0, 0); gr_set_dither(0); gr_set_color_modulation(128, 128, 128, 0);
    for (int f = 0; f < STEPS; ++f) {
        const int bx = BX(s_buf ^ 1), by = BY(s_buf ^ 1);
        list(1);
        s_packet = 0;
        gr_set_draw_area(bx, by, bx + W - 1, by + H - 1);
        gr_set_draw_offset(bx, by);
        if (wide) gr_wide_set_target(bx);
        cmd(0x02, 0);
        gr_fill_rect(bx, by, W, H, 0);
        if (wide) gr_wide_clear(bx, by, H, 0);
        for (int k = 0; k < 8; ++k) {       /* k & 3: mirrored, k & 4: textured */
            int x[4], y[4], u[4], v[4];
            for (int i = 0; i < 4; ++i) {   /* as the game sends them */
                const int at = i ^ (k & 3);
                u[i] = at & 1 ? SIZE : 0; v[i] = at & 2 ? SIZE : 0;
                x[i] = bx + 20 + (k & 3) * 60 + u[i] + f; y[i] = by + 40 + (k >> 2) * 80 + v[i] + (slanted[f] && (at & 1) ? SLANT : 0);
            }
            const int left = bx + 20 + (k & 3) * 60 + f, top = by + 40 + (k >> 2) * 80;
            cmd(k & 4 ? 0x2C : 0x28, 1);
            if (!slanted[f]) {              /* gpu.c: as_rect */
                if (k & 4) gr_draw_textured_rect(left, top, SIZE, SIZE, 0, 0, 704, 256, 0x000B);
                else gr_draw_flat_rect(left, top, SIZE, SIZE, 0x7FFF);
                continue;
            }
            for (int t = 0; t < 2; ++t) {
                const int a = t * 2, c = t + 2;
                if (k & 4) gr_draw_textured_triangle(x[a], y[a], u[a], v[a], x[1], y[1], u[1], v[1], x[c], y[c], u[c], v[c], 704, 256, 0x000B);
                else gr_draw_flat_triangle(x[a], y[a], x[1], y[1], x[c], y[c], 0x7FFF);
            }
        }
        list(0);
        vblank(); vblank(); flip(); vblank();
        if (f < 3) continue;
        char name[64];
        snprintf(name, sizeof name, "turning tiles, wide %d, step %d", wide, f);
        GLuint fbo = s_hr_fbo;
        for (int i = 0; wide && i < WIDE_MAX_SURF; ++i) if (s_wide_fbo[i] && s_wide_base[i] == BX(s_buf)) fbo = s_wide_fbo[i];
        check(psx_draw_list_write_png("motion.png", 1.0), "turning tiles at t = 1");
        compare(name, fbo, wide ? 0 : BX(s_buf), wide ? 0 : BX(s_buf), wide ? WIDE : W);
        check(psx_draw_list_write_png("motion.png", 0.5), "turning tiles at t = 0.5");
        const int w = wide ? WIDE : W;
        uint8_t *p = grab(s_pgpu_fbo, wide ? 0 : BX(s_buf), w);
        for (int k = 0; k < 4; ++k) {
            int covered = 0;
            for (int yy = 30 * scale; yy < 90 * scale; ++yy)
                for (int xx = (10 + k * 60 + (wide ? OFF : 0)) * scale; xx < (70 + k * 60 + (wide ? OFF : 0)) * scale; ++xx)
                    covered += p[(yy * w * scale + xx) * 4] > 200;
            const int whole = SIZE * SIZE * scale * scale;
            if (abs(covered - whole) > SIZE * scale) printf("  step %d, mirrored %d: %d of %d pixels\n", f, k, covered, whole);
            check(abs(covered - whole) <= SIZE * scale, "a tile that turns is whole half way");
        }
        free(p);
        char stats[2048];
        check(psx_draw_list_stats_json(stats, sizeof stats) && strstr(stats, "\"jumped\":0"), "no tile counts as jumped");
    }
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_OFF);
    psx_draw_list_vblank(0);
}
#ifndef MOTION_FIXTURE_ONLY             /* test_gl_post_picture.c draws with it */
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);       /* in order with the failures */
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SKIP no video\n"); return 77; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#if defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
    SDL_Window *win = SDL_CreateWindow("Smooth motion hidden test", 0, 0, 640, 480,
                                       SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win) { fprintf(stderr, "SKIP no window\n"); return 77; }
    gr_set_backend(GR_BACKEND_OPENGL);
    gr_init(vram);
    gr_set_scale(4);
    gl_renderer_set_dynamic_resolution(1);
    gl_renderer_set_swap_interval(0);
    if (!gl_renderer_init_context(win)) { fprintf(stderr, "SKIP no GL context\n"); return 77; }
    static uint16_t page[64 * 64], clut[16];
    for (int i = 0; i < 64 * 64; i++) page[i] = (uint16_t)((i * 0x1357u) ^ (i >> 3));
    for (int i = 0; i < 16; i++) clut[i] = (uint16_t)(i ? (0x0421u * (unsigned)i) | (i & 1) << 15 : 0);
    cpu_upload(704, 0, 64, 64, page);
    cpu_upload(704, 256, 16, 1, clut);
    for (int accurate = 0; accurate < 2; ++accurate) {
        gl_renderer_set_accurate_blending(accurate);
        s_below = accurate;
        g_osd_busy = accurate;              /* a message must not hold it back */
        for (int wide = 0; wide < 4; ++wide)
            for (int scale = 1; scale <= 4; scale += 3)
                for (int threaded = 0; threaded < 2; ++threaded) both(wide, scale, threaded);
    }
    /* Buffers that do not start at a multiple of four: the same dither pattern. */
    gl_renderer_set_dithering(2);
    s_below = s_down = 1;
    both(0, 1, 0); both(0, 3, 0);
    s_down = 0;
    gl_renderer_set_dithering(1);
    no_room();
    for (int wide = 0; wide < 2; ++wide) { turning_tiles(wide, 1); turning_tiles(wide, 4); }
    trails();
    three_screens();
    static uint16_t sprite[64 * 24], colours[256];
    for (int i = 0; i < 64 * 24; i++) sprite[i] = (uint16_t)(i / 64 & 4 ? 0x0907 : 0x0709);
    for (int i = 0; i < 256; i++) colours[i] = (uint16_t)(0x1084 + i * 33);
    cpu_upload(704, 64, 64, 24, sprite);
    cpu_upload(704, 300, 256, 1, colours);
    s_leave = 1;
    check(psx_mod_set_palette_leave_out(7) == 1, "an index is left out");
    both(0, 1, 0); both(1, 4, 0); both(0, 4, 1);
    s_hd = 1; test_hd_image = hd_picture;
    gl_renderer_set_hd_texture_mode(1);
    for (s_hd_turn = 0; s_hd_turn < 6; ++s_hd_turn) both(0, 1, 0);
    gl_renderer_set_hd_texture_mode(0);
    s_hd = s_hd_turn = 0; test_hd_image = NULL;
    psx_mod_set_palette_leave_out(-1);
    s_leave = 0;
    replacements();
    const int max_dim = s_gl_max_dim;
    s_gl_max_dim = 2048;                    /* less than all of VRAM at 4x */
    for (int wide = 0; wide < 2; ++wide) both(wide, 4, 0);
    s_gl_max_dim = max_dim;
    /* The depth buffer: fewer combinations, both seam widths. */
    gl_renderer_set_pgxp_depth(1);
    for (s_deep = 1; s_deep < 3; ++s_deep) {
        uint64_t tested = 0, seams = 0;
        gl_renderer_set_pgxp_seam(s_deep);
        gl_renderer_set_pgxp_color_perspective(s_deep == 1);
        for (int k = 0; k < 6; ++k) both(k & 1, k < 2 ? 1 : 4, k > 3);
        gl_renderer_pgxp_render_stats(&tested, NULL, &seams);
        check(tested && seams, "the scene uses the depth buffer and widened seams");
    }
    gl_renderer_set_texture_lod(1, 8);
    s_deep = 1;
    both(0, 1, 0);                          /* 1x: smaller than its texels */
    gl_renderer_set_texture_lod(0, 1);
    /* The same with a glow on, whose chain reads the mask, and one for depth. */
    s_post = 1;
    gl_renderer_set_bloom(1.0f);
    for (s_deep = 2; s_deep >= 0; --s_deep)
        for (int accurate = 0; accurate < 2; ++accurate) {
            gl_renderer_set_accurate_blending(accurate);
            s_pfx_depth_on = 1;
            both(0, s_deep ? 4 : 4 - 3 * accurate, 0);
        }
    check(glGetError() == GL_NO_ERROR, "GL errors");
    printf("checks=%d failures=%d\n", checks, failures);
    gl_renderer_shutdown(); SDL_DestroyWindow(win); SDL_Quit();
    return failures ? 1 : 0;
}
#endif
