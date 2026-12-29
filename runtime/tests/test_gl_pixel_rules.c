/* Which pixels a line covers and which texel a pixel takes, on a real, hidden
 * OpenGL context.
 *
 * Lines: at internal resolution 1 exactly the console's pixels and colours,
 * end points included, for every direction, also in the native-wide margins.
 * Long ones may be one pixel off across, never short or broken. Above 1x a
 * line is one native pixel thick and reads back the same where it is level or
 * upright.
 *
 * Texels: OpenGL lets a GPU round vertices to 1/16 pixel. Drawn as for such a
 * GPU, a sprite (turned round either way or not) has the same pixels.
 *
 * Subtractive polygons drawn together show what they show one by one, and so
 * do all polygons of a picture in between (presentation_gpu.inc).
 * Original source-owned scene; no retail payload. */
#define GL_FIXTURE_BATCH_TIER
#define main rt_fixture_main
#include "test_gl_render_thread.c"
#undef main
static int tier_hle;
GlBatchClass gl_batch_classify(int semi, int mask_check, int bank_batch) {
    return tier_hle ? gl_batch_policy_hle(semi, mask_check, bank_batch)
                    : gl_batch_policy_lle(semi, mask_check, bank_batch);
}
const char *gl_batch_policy_name(void) { return tier_hle ? "HLE" : "LLE"; }

static uint16_t nat[1024 * 512], want[1024 * 512];
static uint32_t seed = 1;
static int pick(int n) { seed = seed * 1103515245u + 12345u; return (int)((seed >> 16) % (unsigned)n); }

/* The console's own line, one pixel a step: 32 fraction bits, steps rounded
 * away from zero, from half a pixel in (a hair less where a tie goes down). */
typedef struct { int x, y, c[3]; } Dot;
static int64_t line_step(int d, int k) {
    int64_t v = (int64_t)d * ((int64_t)1 << 32);
    return (v + (v > 0 ? k - 1 : v < 0 ? 1 - k : 0)) / k;
}
static int console_line(int x0, int y0, uint32_t a, int x1, int y1, uint32_t b, Dot *out) {
    const int dx = abs(x1 - x0), dy = abs(y1 - y0), k = dx > dy ? dx : dy;
    if (k && x0 >= x1) {
        int t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t;
        uint32_t c = a; a = b; b = c;
    }
    const int64_t half = (int64_t)1 << 31, one = (int64_t)1 << 32;
    const int64_t sx = k ? line_step(x1 - x0, k) : 0, sy = k ? line_step(y1 - y0, k) : 0;
    int64_t x = x0 * one + half - 1024, y = y0 * one + half - (sy < 0 ? 1024 : 0);
    for (int i = 0; i <= k; ++i, x += sx, y += sy) {
        out[i].x = (int)(x >> 32);
        out[i].y = (int)(y >> 32);
        for (int e = 0; e < 3; ++e) {
            const int ca = (int)(a >> (8 * e) & 255u), cb = (int)(b >> (8 * e) & 255u);
            out[i].c[e] = ((ca << 12) + 2048 + (k ? i * (((cb - ca) * 4096) / k) : 0)) >> 12;
        }
    }
    return k + 1;
}
/* A colour halfway between two values may be rounded either way. */
static int dot_ok(uint16_t v, const Dot *d) {
    for (int e = 0; e < 3; ++e) {
        const int got = v >> (5 * e) & 31, c = d->c[e];
        if (got != c >> 3 && got != (c > 0 ? c - 1 : 0) >> 3 && got != (c < 255 ? c + 1 : 255) >> 3) return 0;
    }
    return 1;
}
static uint32_t bright(void) {      /* no channel black: a missing pixel shows */
    return (uint32_t)(40 + pick(200)) | (uint32_t)(40 + pick(200)) << 8 | (uint32_t)(40 + pick(200)) << 16;
}
static void clear_all(void) {
    gr_set_draw_area(0, 0, 1023, 511);
    gr_set_draw_offset(0, 0);
    gr_set_semi_transparency(0, 0);
    gr_fill_rect(0, 0, 1024, 512, 0);
    memset(want, 0, sizeof want);
}

/* Every line from the middle of a cell to a place at most REACH away. */
#define REACH 24
#define CELL (2 * REACH + 2)
static void short_lines(void) {
    static Dot dots[REACH + 1];
    long wrong = 0, lines = 0, places = 0;
    int cell = 0;
    const int across = 1024 / CELL, cells = across * (512 / CELL);
    typedef struct { int x0, y0, x1, y1; uint32_t a, b; } Line;
    static Line L[512];
    for (int dy = -REACH; dy <= REACH; ++dy)
        for (int dx = -REACH; dx <= REACH; ++dx) {
            if (!cell) clear_all();
            Line *l = &L[cell];
            l->x0 = cell % across * CELL + REACH; l->y0 = cell / across * CELL + REACH;
            l->x1 = l->x0 + dx; l->y1 = l->y0 + dy;
            l->a = bright(); l->b = bright();
            gr_draw_shaded_line(l->x0, l->y0, l->a, l->x1, l->y1, l->b);
            if (++cell < cells && !(dx == REACH && dy == REACH)) continue;
            gr_vram_transfer_out(0, 0, 1024, 512, nat);
            for (int i = 0; i < cell; ++i) {
                const int n = console_line(L[i].x0, L[i].y0, L[i].a, L[i].x1, L[i].y1, L[i].b, dots);
                long bad = 0;
                for (int j = 0; j < n; ++j) {
                    uint16_t *p = &nat[dots[j].y * 1024 + dots[j].x];
                    if (!dot_ok(*p, &dots[j])) ++bad;
                    *p = 0;
                }
                for (int y = i / across * CELL; y < (i / across + 1) * CELL - 1; ++y)
                    for (int x = i % across * CELL; x < (i % across + 1) * CELL - 1; ++x) bad += nat[y * 1024 + x] != 0;
                places += bad; wrong += bad != 0; ++lines;
            }
            cell = 0;
        }
    printf("lines up to %d long: %ld, not the console's: %ld (%ld pixels)\n", REACH, lines, wrong, places);
    check(wrong == 0, "short lines are the console's, pixel for pixel");
}

/* Long lines: one pixel for every step, both ends, at most one off across. */
static void long_lines(void) {
    static Dot dots[1024];
    long off = 0, all = 0, broken = 0;
    for (int i = 0; i < 160; ++i) {
        clear_all();
        int x0 = 2 + pick(1020), y0 = 2 + pick(508), x1 = 2 + pick(1020), y1 = 2 + pick(508);
        gr_draw_shaded_line(x0, y0, 0x808080, x1, y1, 0x808080);
        gr_vram_transfer_out(0, 0, 1024, 512, nat);
        const int n = console_line(x0, y0, 0x808080, x1, y1, 0x808080, dots), steep = abs(y1 - y0) > abs(x1 - x0);
        for (int j = 0; j < n; ++j) {
            int hits = 0, at = 0;
            for (int d = -2; d <= 2; ++d) {
                const int x = dots[j].x + (steep ? d : 0), y = dots[j].y + (steep ? 0 : d);
                if (x >= 0 && y >= 0 && x < 1024 && y < 512 && nat[y * 1024 + x]) { ++hits; at = d; nat[y * 1024 + x] = 0; }
            }
            broken += hits != 1 || at < -1 || at > 1 || (at && (j == 0 || j == n - 1));
            off += at != 0; ++all;
        }
        for (int j = 0; j < 1024 * 512; ++j) broken += nat[j] != 0;
    }
    printf("long lines: %ld pixels, one off across: %ld, missing or extra: %ld\n", all, off, broken);
    check(broken == 0, "long lines are whole");
    check(off * 50 < all, "long lines are nearly always on the console's pixel");
}

/* The margins of native-wide show what the frame shows further in. */
static void wide_lines(void) {
    static uint32_t wide[426 * 512];
    int w = 0, h = 0;
    gr_wide_configure(426, 53);
    gr_wide_set_target(0);
    clear_all();
    gr_wide_clear(0, 0, 512, 0);
    gr_set_draw_area(0, 0, 319, 239);
    for (int k = 0; k < 2; ++k) {           /* in the left margin, then 53 further in */
        seed = 77;
        for (int i = 0; i < 60; ++i) {
            const int x0 = -50 + pick(46), y0 = 4 + pick(230), x1 = -50 + pick(46), y1 = 4 + pick(230);
            const uint32_t a = bright(), b = bright();
            gr_draw_shaded_line(x0 + k * 53, y0, a, x1 + k * 53, y1, b);
        }
    }
    const int n = gr_wide_dump_full(wide, 426 * 512, &w, &h, 0);
    check(n == 426 * 512, "native-wide surface read");
    long differ = 0, lit = 0;
    if (n == 426 * 512)
        for (int y = 0; y < 240; ++y)
            for (int x = 0; x < 53; ++x) {
                const uint32_t a = wide[y * w + x] & 0xffffff, b = wide[y * w + x + 53] & 0xffffff;
                differ += a != b; lit += a != 0;
            }
    printf("native-wide margin: %ld pixels lit, %ld differ\n", lit, differ);
    check(lit > 1000 && differ == 0, "lines in a margin are those of the frame");
    gr_wide_disable_target();
    gr_wide_configure(0, 0);
}

/* Above 1x: whole native pixels, and the console's memory reads the same. */
static void thick_lines(int scale) {
    static uint32_t img[320 * 4 * 240 * 4];
    static Dot dots[256];
    static const int L[4][4] = { {20, 30, 120, 30}, {140, 40, 140, 100}, {120, 60, 20, 60}, {160, 100, 160, 40} };
    clear_all();
    for (int i = 0; i < 4; ++i) gr_draw_shaded_line(L[i][0], L[i][1], 0x4080c0, L[i][2], L[i][3], 0xf02040);
    gr_vram_transfer_out(0, 0, 1024, 512, nat);
    int ow = 0, oh = 0;
    const int n = gl_renderer_read_display_hires(0, 0, 320, 240, img, 320 * 4 * 240 * 4, &ow, &oh);
    check(n == 320 * scale * 240 * scale, "frame read at the internal resolution");
    long bad = 0, thin = 0;
    for (int i = 0; i < 4; ++i) {
        const int c = console_line(L[i][0], L[i][1], 0x4080c0, L[i][2], L[i][3], 0xf02040, dots);
        for (int j = 0; j < c; ++j) {
            bad += !dot_ok(nat[dots[j].y * 1024 + dots[j].x], &dots[j]);
            nat[dots[j].y * 1024 + dots[j].x] = 0;
            for (int y = 0; y < scale; ++y)
                for (int x = 0; x < scale; ++x)
                    thin += !(img[(dots[j].y * scale + y) * ow + dots[j].x * scale + x] & 0xffffff);
        }
    }
    for (int j = 0; j < 1024 * 512; ++j) bad += nat[j] != 0;
    printf("at %dx: read back wrong %ld, holes %ld\n", scale, bad, thin);
    check(bad == 0, "level and upright lines read back as at 1x");
    check(thin == 0, "a line is one native pixel thick");
}

/* The sprite at a place, drawn as two triangles, turned round or not. */
static void sprite(int x, int y, int w, int h, int flip_x, int flip_y) {
    const int u0 = flip_x ? 63 : 0, u1 = flip_x ? 0 : 63, v0 = flip_y ? 63 : 0, v1 = flip_y ? 0 : 63;
    gr_draw_shaded_textured_triangle(x, y, u0, v0, 0x808080, x + w, y, u1, v0, 0x808080, x, y + h, u0, v1, 0x808080,
                                     0, 0, 0x0108, 1);
    gr_draw_shaded_textured_triangle(x + w, y, u1, v0, 0x808080, x + w, y + h, u1, v1, 0x808080, x, y + h, u0, v1, 0x808080,
                                     0, 0, 0x0108, 1);
}
static void vertex_grid(int bits, int scale) {
    gl_renderer_sync_cpu();
    s_subpixel_bits = bits;
    s_grid_hr = s_grid_hi = sample_grid(scale);
    p_glUseProgram(s_geo_prog); geo_grid(&s_grid_hr);
    p_glUseProgram(s_tex_prog); tex_grid(&s_grid_hr);
    p_glUseProgram(0);
}
static void sprites(uint16_t *out) {
    static uint16_t tex[64 * 64];
    for (int i = 0; i < 64 * 64; ++i) tex[i] = (uint16_t)(0x8000 | (i % 64) | (i / 64) << 6 | 0x2020);
    clear_all();
    gr_vram_transfer_in(512, 0, 64, 64, tex);
    for (int f = 0; f < 4; ++f) {
        sprite(4 + f * 80, 4, 63, 63, f & 1, f >> 1);           /* one texel a pixel */
        sprite(4 + f * 80, 80, 31, 31, f & 1, f >> 1);          /* half the size */
        sprite(40 + f * 80, 80, 40, 57, f & 1, f >> 1);
        gr_draw_flat_rect(4 + f * 80, 150, 9 + f, 11, 0x7fff);
        gr_draw_flat_triangle(20 + f * 80, 150, 50 + f * 80, 150, 20 + f * 80, 180, 0x03ff);
    }
    gr_vram_transfer_out(0, 0, 1024, 512, out);
}

/* psx_mod_set_palette_leave_out(): in an 8-bit picture whose page word has the
 * bit, one palette index is not drawn; with the call off, or without the bit,
 * it is. Also under replacement pictures that lie over it. */
enum { LO_SIDE = 64, LO_INDEX = 200, LO_PAGE = 8 | 16 | 1 << 7 };
static int lo_kind;
static int lo_picture(uint16_t tp, const int limits[4], GpuHdTextureImage *image) {
    static uint8_t px[2][256 * 256 * 4];
    (void)limits;
    check(tp == LO_PAGE, "the pack is asked for the page without the bit");
    if (!lo_kind) return 0;
    for (int i = 0; i < 256 * 256; ++i) {       /* one colour, and one that is all index LO_INDEX */
        uint8_t *a = px[0] + i * 4, *b = px[1] + i * 4;
        a[0] = 0; a[1] = 255; a[2] = 0; a[3] = 255;
        b[0] = LO_INDEX; b[1] = b[2] = 0; b[3] = 255;
    }
    image->rgba = px[lo_kind == 5];
    image->width = image->height = 256; image->stride = 1024;
    image->cache_key = 100u + (uint64_t)lo_kind; image->generation = 1;
    image->source_width = image->source_height = 256;
    image->alpha_mode = lo_kind;
    return 1;
}
/* Pixels of the picture at (x, y) that show nothing: in the left half, whose texels have the index, and right. */
static void lo_holes(int scale, int x, int y, long out[2]) {
    static uint32_t img[320 * 4 * 240 * 4];
    int ow = 0, oh = 0;
    out[0] = out[1] = 0;
    if (gl_renderer_read_display_hires(0, 0, 320, 240, img, 320 * 4 * 240 * 4, &ow, &oh) <= 0) { check(0, "read"); return; }
    for (int j = 0; j < LO_SIDE * scale; ++j)
        for (int i = 0; i < LO_SIDE * scale; ++i)
            out[i >= LO_SIDE / 2 * scale] += !(img[(y * scale + j) * ow + x * scale + i] & 0xffffff);
}
static void palette_leave_out_scene(int scale) {
    static uint16_t tex[LO_SIDE / 2 * LO_SIDE], palette[256];
    const long half = (long)LO_SIDE / 2 * LO_SIDE * scale * scale;
    for (int y = 0; y < LO_SIDE; ++y)
        for (int x = 0; x < LO_SIDE / 2; ++x)
            tex[y * LO_SIDE / 2 + x] = (uint16_t)((x < LO_SIDE / 4 ? LO_INDEX : 1 + (x + y) % 100) * 0x0101);
    for (int i = 0; i < 256; ++i) palette[i] = (uint16_t)(0x1084 + i);
    static const int kinds[] = { 0, 1, 2, 3, 4, 5 };
    for (int k = 0; k < 6; ++k) {
        lo_kind = kinds[k];
        test_hd_image = lo_picture;
        gl_renderer_set_hd_texture_mode(lo_kind != 0);
        for (int on = 0; on < 3; ++on) {        /* off, this index, another one */
            check(psx_mod_set_palette_leave_out(on == 0 ? -1 : on == 1 ? LO_INDEX : 199) == 1, "OpenGL does it");
            check(gr_palette_leave_out_bit() == (on ? PSX_MOD_PALETTE_LEAVE_OUT_PAGE : 0), "the bit means something only when it is on");
            clear_all();
            gr_vram_transfer_in(512, 256, LO_SIDE / 2, LO_SIDE, tex);
            gr_vram_transfer_in(0, 500, 256, 1, palette);
            gr_set_color_modulation(128, 128, 128, 1);
            for (int bit = 0; bit < 2; ++bit) {
                const uint16_t page = (uint16_t)(LO_PAGE | (bit ? PSX_MOD_PALETTE_LEAVE_OUT_PAGE : 0));
                gr_draw_textured_rect(10 + bit * 80, 10, LO_SIDE, LO_SIDE, 0, 0, 0, 500, page);
                gr_draw_textured_triangle(10 + bit * 80, 100, 0, 0, 10 + LO_SIDE + bit * 80, 100, LO_SIDE, 0,
                                          10 + bit * 80, 100 + LO_SIDE, 0, LO_SIDE, 0, 500, page);
                gr_draw_textured_triangle(10 + LO_SIDE + bit * 80, 100, LO_SIDE, 0, 10 + LO_SIDE + bit * 80, 100 + LO_SIDE, LO_SIDE, LO_SIDE,
                                          10 + bit * 80, 100 + LO_SIDE, 0, LO_SIDE, 0, 500, page);
            }
            for (int bit = 0; bit < 2; ++bit)
                for (int quad = 0; quad < 2; ++quad) {
                    long holes[2];
                    lo_holes(scale, 10 + bit * 80, quad ? 100 : 10, holes);
                    const int out = bit && on == 1;
                    /* The all-index picture has it on both sides. */
                    const long right = out && lo_kind == 5 ? half : 0;
                    if (holes[0] != (out ? half : 0) || holes[1] != right)
                        printf("at %dx kind %d on %d bit %d quad %d: %ld and %ld pixels empty of %ld\n",
                               scale, lo_kind, on, bit, quad, holes[0], holes[1], half);
                    check(holes[0] == (out ? half : 0) && holes[1] == right, "only the palette index is left out");
                }
        }
        gl_renderer_set_hd_texture_mode(0);
        test_hd_image = NULL;
    }
    psx_mod_set_palette_leave_out(-1);
}

/* A copy that passes an edge of video memory goes on at the other side, in
 * its source and in its destination. What it writes is what was there before
 * the copy, also where the two overlap. */
static void copies_past_the_edges(int scale) {
    static uint16_t before[1024 * 512], want[1024 * 512];
    static const int copies[][6] = {
        { 898, 124, 512, 0, 256, 199 },      /* source, across */
        { 100, 50, 960, 300, 200, 60 },      /* destination, across */
        { 300, 480, 40, 490, 120, 100 },     /* both, down */
        { 1000, 500, 1010, 100, 90, 40 },    /* all but one */
        { 990, 470, 950, 495, 300, 80 },     /* everywhere, over itself */
        { 20, 10, 1014, 502, 1024, 512 },    /* all of it */
        { 700, 200, 712, 203, 64, 32 },      /* none, over itself */
    };
    long wrong = 0;
    gr_set_draw_area(0, 0, 1023, 511);
    for (int mask = 0; mask < 4; mask++) {
        gr_set_mask_bits(0, 0);
        for (int i = 0; i < 1024 * 512; i++) before[i] = (uint16_t)((i * 2654435761u) >> 13);
        gr_vram_transfer_in(0, 0, 1024, 512, before);
        gr_set_mask_bits(mask & 1, mask >> 1);
        for (size_t c = 0; c < sizeof copies / sizeof copies[0]; c++) {
            const int *k = copies[c];
            long off = 0;
            gr_copy_rect(k[0], k[1], k[2], k[3], k[4], k[5]);
            memcpy(want, before, sizeof want);
            for (int y = 0; y < k[5]; y++) for (int x = 0; x < k[4]; x++) {
                uint16_t *to = &want[((k[3] + y) & 511) * 1024 + ((k[2] + x) & 1023)];
                if (mask >> 1 && *to & 0x8000) continue;
                *to = before[((k[1] + y) & 511) * 1024 + ((k[0] + x) & 1023)] | (mask & 1 ? 0x8000 : 0);
            }
            gl_renderer_sync_cpu();
            gr_vram_transfer_out(0, 0, 1024, 512, nat);
            for (int i = 0; i < 1024 * 512; i++) off += nat[i] != want[i];
            if (off) printf("at %dx: copy %d, mask %d: %ld pixels wrong\n", scale, (int)c, mask, off);
            wrong += off;
            memcpy(before, want, sizeof before);
            gr_set_mask_bits(0, 0);
            gr_vram_transfer_in(0, 0, 1024, 512, before);
            gr_set_mask_bits(mask & 1, mask >> 1);
        }
    }
    gr_set_mask_bits(0, 0);
    gr_fill_rect(0, 0, 1024, 512, 0);
    check(wrong == 0, "copies go on at the other side");
}

/* Mode 2 polygons over a bright ground, from a page of solid, subtracted and
 * empty texels: 0 a shadow laid tile by tile, 1 the same turned, its corners
 * between pixels, 2 anywhere, over each other, 3 tiles that overlap by a
 * pixel. Drawn by both tiers, into the frame and the native-wide margins. */
static void subtract_quad(const float p[4][2], int u, int v, uint32_t c) {
    static const int order[2][3] = { { 0, 1, 2 }, { 1, 3, 2 } };
    for (int t = 0; t < 2; ++t) {
        int x[3], y[3], fx[3], fy[3], tu[3], tv[3];
        for (int i = 0; i < 3; ++i) {
            const int k = order[t][i];
            fx[i] = (int)(p[k][0] * 65536.0f); fy[i] = (int)(p[k][1] * 65536.0f);
            x[i] = (int)floorf(p[k][0]); y[i] = (int)floorf(p[k][1]);
            tu[i] = u + (k & 1) * 15; tv[i] = v + (k >> 1) * 15;
        }
        gr_set_precise_triangle(1, fx[0], fy[0], fx[1], fy[1], fx[2], fy[2]);
        gr_draw_shaded_textured_triangle(x[0], y[0], tu[0], tv[0], c, x[1], y[1], tu[1], tv[1], c,
                                         x[2], y[2], tu[2], tv[2], c, 0, 0, 0x0108, 0);
    }
}
static int subtract_scene(int kind, uint32_t *wide, uint16_t *frame) {
    static uint16_t page[64 * 64];
    static float at[21][33][2];
    int w, h;
    seed = 5u + (unsigned)kind;
    for (int i = 0; i < 64 * 64; ++i) {
        const int cell = (i % 64 / 3 + i / 64 / 3) % 3;
        page[i] = cell == 2 ? 0 : (uint16_t)((pick(12) | pick(12) << 5 | pick(12) << 10) | (cell ? 0x8000 : 0) | 1);
    }
    clear_all();
    gr_wide_clear(0, 0, 512, 0);
    gr_vram_transfer_in(512, 0, 64, 64, page);
    gr_set_draw_area(0, 0, 319, 239);
    gr_draw_flat_rect(-53, 0, 426, 240, 0x6b5a);
    gr_set_semi_transparency(1, 2);
    flush_flat_batch();
    const int before = s_cw_batches;
    if (kind == 2) for (int i = 0; i < 300; ++i) {
        float p[4][2];
        const float x = (float)(pick(400) - 60), y = (float)pick(220);
        for (int k = 0; k < 4; ++k) {
            p[k][0] = x + (k & 1) * 24 + pick(256) / 16.0f; p[k][1] = y + (k >> 1) * 24 + pick(256) / 16.0f;
        }
        subtract_quad(p, pick(48), pick(48), bright());
    } else {
        for (int j = 0; j < 13; ++j) for (int i = 0; i < 25; ++i) {
            const float x = (float)(i * 16 - 40), y = (float)(j * 16 + 10);
            at[j][i][0] = kind == 1 ? x * 0.93f + y * 0.21f : x;
            at[j][i][1] = kind == 1 ? y * 0.89f - x * 0.13f + 20.0f : y;
        }
        for (int j = 0; j < 12; ++j) for (int i = 0; i < 24; ++i) {
            float p[4][2];
            for (int k = 0; k < 4; ++k) for (int e = 0; e < 2; ++e) p[k][e] = at[j + (k >> 1)][i + (k & 1)][e];
            if (kind == 3) { p[1][0] += 1; p[3][0] += 1; p[2][1] += 1; p[3][1] += 1; }
            subtract_quad(p, i * 7 % 48, j * 5 % 48, bright());
        }
    }
    flush_tex_batch();
    const int batches = s_cw_batches - before;
    gr_set_semi_transparency(0, 0);
    check(gr_wide_dump_full(wide, 426 * 512, &w, &h, 0) == 426 * 512, "native-wide surface read");
    gl_renderer_sync_cpu();
    gr_vram_transfer_out(0, 0, 1024, 512, frame);
    return batches;
}
static void subtract_together(int scale) {
    static uint32_t wide[2][426 * 512];
    static uint16_t frame[2][1024 * 512];
    static const char *const name[] = { "tiles", "turned tiles", "anywhere", "overlapping tiles" };
    gr_wide_configure(426, 53);
    gr_wide_set_target(0);
    for (int kind = 0; kind < 4; ++kind) {
        int batches[2];
        long differ = 0;
        for (tier_hle = 0; tier_hle < 2; ++tier_hle) batches[tier_hle] = subtract_scene(kind, wide[tier_hle], frame[tier_hle]);
        tier_hle = 0;
        for (int i = 0; i < 1024 * 512; ++i) differ += frame[0][i] != frame[1][i];
        for (int i = 0; i < 426 * 512; ++i) differ += wide[0][i] != wide[1][i];
        printf("at %dx: subtractive %s: %d batches, together %d, %ld pixels differ\n", scale, name[kind], batches[0], batches[1], differ);
        check(differ == 0, "subtractive polygons drawn together look the same");
        check(kind < 2 ? batches[1] * 50 < batches[0] : batches[1] <= batches[0], "subtractive polygons are drawn together");
    }
    gr_wide_disable_target();
    gr_wide_configure(0, 0);
}

/* A picture in between, the triangles each alone or together as the tier has
 * it: 0 a shadow laid tile by tile; 1 anything over anything, textured or not,
 * every blend mode, 2D, 3D and depth-tested, mask bit set or not, two clips;
 * 2 the same where some read the mask bit; 3 shadows over each other.
 * Pixels, mask bits (alpha) and the marks for post effects. Of polygons that
 * add over each other in one draw all feed the glow, native ones too; with
 * marks these have no solid texels, which alone would take one away. */
static PFN_glBufferData real_buffer_data;
static int uploads;
static void APIENTRY count_buffer_data(GLenum target, ptrdiff_t size, const void *data, GLenum usage) {
    uploads += target == PSXGL_ARRAY_BUFFER;
    real_buffer_data(target, size, data, usage);
}
enum { BETWEEN = 900 };
static PsxPresentationTriangle between[BETWEEN];
static PsxPresentationMaterial between_mat[BETWEEN];
static int between_list(int kind, uint64_t version, int marks) {
    const int count = kind ? BETWEEN : 576;
    int textured = 1, mask = 0, clip = 0, tested = 0;
    memset(between, 0, sizeof between); memset(between_mat, 0, sizeof between_mat);
    seed = 11u + (unsigned)kind;
    for (int i = 0; i < count; ++i) {
        PsxPresentationTriangle *t = &between[i];
        PsxPresentationMaterial *m = &between_mat[i];
        if (kind && !pick(12)) { textured = pick(4) != 0; mask = !pick(3); clip = !pick(4); }
        m->semi = (int16_t)(kind % 3 ? pick(5) - 1 : 2);
        m->texture_version = version; m->texpage = marks && (m->semi == 1 || m->semi == 3) ? 0x0109 : 0x0108;
        m->uv_limits[2] = m->uv_limits[3] = 63;
        m->clip[0] = m->clip[1] = (int16_t)(clip * 30); m->clip[2] = (int16_t)(319 - clip * 40); m->clip[3] = 239;
        m->flags = (textured ? PSX_PRESENTATION_TEXTURED : 0) | (mask ? PSX_PRESENTATION_MASK_SET : 0) |
                   (kind == 2 && !pick(9) ? PSX_PRESENTATION_MASK_CHECK : 0);
        t->resource = (uint32_t)i;
        t->flags = PSX_PRESENTATION_AFFINE_UV | PSX_PRESENTATION_GAME_LIST;
        if (kind && !pick(3)) {
            t->flags |= PSX_PRESENTATION_DEPTH;
            if (m->semi < 0 && pick(2)) {
                t->flags |= PSX_PRESENTATION_DEPTH_TEST;
                if (!tested++ || !pick(6)) t->flags |= PSX_PRESENTATION_DEPTH_RUN | PSX_PRESENTATION_DEPTH_CLEAR;
            }
        }
        const float x = kind ? (float)(pick(330) - 20) : (float)(i / 2 % 24 * 13), y = kind ? (float)(pick(240) - 20) : (float)(i / 48 * 17);
        for (int j = 0; j < 3; ++j) {
            const int k = i & 1 ? 3 - j : j;       /* the two halves of a tile */
            PsxPresentationDrawVertex *v = &t->vertices[j];
            v->x = x + (k & 1) * (kind ? 40 : 13) + (kind ? pick(160) / 16.0f : 0);
            v->y = y + (k >> 1) * (kind ? 40 : 17) + (kind ? pick(160) / 16.0f : 0);
            v->uv[0] = (float)((k & 1) * 40 + i % 20); v->uv[1] = (float)((k >> 1) * 40 + i % 17);
            for (int c = 0; c < 3; ++c) v->color[c] = (float)(60 + pick(150)) / 255.0f;
            v->color[3] = (float)(1500 + pick(900));
        }
    }
    return count;
}
static void between_read(uint32_t *out, uint32_t *marks) {
    const int S = s_pgpu_scale, r[4] = { 0, 0, 320 * S, 240 * S };
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, s_pgpu_fbo);
    glReadPixels(0, 0, r[2], r[3], GL_RGBA, GL_UNSIGNED_BYTE, out);
    if (!s_mask_prog) (void)pfx_mask_build(0, 320, 240);
    s_smask[0].rb = 0;
    pfx_surf_mask(0, s_pgpu_stencil, s_pgpu_w * S, s_pgpu_h * S, r);
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, s_smask[0].fbo);
    glReadPixels(0, 0, r[2], r[3], GL_RGBA, GL_UNSIGNED_BYTE, marks);
    s_smask[0].rb = 0;
}
static void between_together(int scale) {
    static uint32_t shown[2][320 * 240 * 16], marks[2][320 * 240 * 16];
    static uint16_t page[64 * 64], clear[64 * 64];
    static const char *const name[] = { "tiles", "mixed", "mixed, mask read", "shadows" };
    for (int i = 0; i < 64 * 64; ++i) {
        const int cell = (i % 64 / 3 + i / 64 / 3) % 3;
        page[i] = cell == 2 ? 0 : (uint16_t)((i * 0x1357u & 0x7fff) | (cell ? 0x8000 : 0) | 1);
        clear[i] = page[i] & 0x8000 ? page[i] : 0;
    }
    clear_all();
    gr_vram_transfer_in(512, 0, 64, 64, page);
    gr_vram_transfer_in(576, 0, 64, 64, clear);
    psx_presentation_gpu_set_area(0, 0, 320, 240);
    const uint64_t version = psx_presentation_gpu_snapshot();
    const int bcls = s_bcls_on;
    real_buffer_data = p_glBufferData; p_glBufferData = count_buffer_data;
    for (int kind = 0; kind < 4; ++kind) for (s_bcls_on = 0; s_bcls_on < 2; ++s_bcls_on) {
        const int count = between_list(kind, version, s_bcls_on);
        const size_t n = (size_t)320 * 240 * scale * scale;
        int draws[2];
        long differ = 0, marked = 0, lit = 0;
        for (tier_hle = 0; tier_hle < 2; ++tier_hle) {
            uploads = 0;
            check(psx_presentation_gpu_render(between, count, between_mat, count) == 1, "a picture in between is drawn");
            draws[tier_hle] = uploads;
            between_read(shown[tier_hle], marks[tier_hle]);
        }
        tier_hle = 0;
        for (size_t i = 0; i < n; ++i) {
            differ += shown[0][i] != shown[1][i]; lit += (shown[0][i] & 0xffffff) != 0;
            if (s_bcls_on) marked += marks[0][i] != marks[1][i];
        }
        printf("at %dx: in between, %s, marks %d: %d uploads, together %d, %ld of %ld pixels differ, %ld marks\n",
               scale, name[kind], s_bcls_on, draws[0], draws[1], differ, lit, marked);
        check((lit || !kind) && differ == 0 && marked == 0, "a picture in between is the same drawn together");
        check(kind ? draws[1] <= draws[0] : draws[1] * 50 < draws[0], "triangles in between are drawn together");
    }
    s_bcls_on = bcls;
    p_glBufferData = real_buffer_data;
    psx_presentation_gpu_release(version);
    psx_presentation_gpu_set_area(0, 0, 0, 0);
}

int main(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SKIP no video\n"); return 77; }
#if defined(PSX_GL_ES)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
#if defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
    SDL_Window *win = SDL_CreateWindow("Pixel rules hidden test", 0, 0, 320, 240,
                                       SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win) { fprintf(stderr, "SKIP no window\n"); return 77; }
    gr_set_backend(GR_BACKEND_OPENGL);
    gr_init(vram);
    gr_set_scale(4);
    gl_renderer_set_dynamic_resolution(1);
    gl_renderer_set_swap_interval(0);
    if (!gl_renderer_init_context(win)) { fprintf(stderr, "SKIP no GL context\n"); return 77; }
    gl_renderer_set_dithering(0);
    const int bits = s_subpixel_bits;
    printf("the GPU rounds vertices to 1/%d pixel\n", 1 << bits);

    for (int scale = 4; scale >= 1; scale /= 2) {
        check(gl_renderer_step_internal_scale_now(scale) == 1 || gr_scale() == scale, "internal resolution set");
        if (bits >= 6) {
            static uint16_t fine[1024 * 512];
            sprites(fine);
            vertex_grid(4, scale);
            sprites(nat);
            long differ = 0, lit = 0;
            for (int i = 0; i < 1024 * 512; ++i) { differ += fine[i] != nat[i]; lit += fine[i] != 0; }
            printf("at %dx: sprites with vertices on 1/16 pixel: %ld of %ld pixels differ\n", scale, differ, lit);
            check(lit > 20000 && differ == 0, "a coarse vertex grid shows the same texels");
            if (scale > 1) thick_lines(scale);
            subtract_together(scale);
            vertex_grid(bits, scale);
        }
        if (scale > 1) thick_lines(scale);
        palette_leave_out_scene(scale);
        copies_past_the_edges(scale);
        subtract_together(scale);
        between_together(scale);
    }
    if (bits >= 8) short_lines();
    long_lines();
    wide_lines();
    check(glGetError() == GL_NO_ERROR, "GL errors");
    printf("checks=%d failures=%d\n", checks, failures);
    gl_renderer_shutdown(); SDL_DestroyWindow(win); SDL_Quit();
    return failures ? 1 : 0;
}
