/* Smooth motion from named draw lists (presentation_list.c) with a renderer
 * that only notes what it is asked to draw: which primitives move, by how
 * much, and when the native picture must stay. No GL context. */
#include "presentation_list.h"
#include "gpu.h"
#include "gpu_gl_renderer.h"
#include "gpu_render.h"
#include "mod_memory.h"
#include "mod_plugins.h"
#include "presentation_gpu.h"
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

uint32_t g_psx_ram_size = 2u << 20;
int g_ws_bd_stretch_on, g_ws_bd_stretch_pct, g_ws_bd_phase_mode = 1, g_ws_tex_edge_pct;
int psx_ws_prim_in_backdrop(void) { return 0; }
int gpu_ws_nw_flat_backdrop_enabled(void) { return 0; }
int gpu_ws_background_requires_full_composite(void) { return 0; }
/* 64 KiB of the packet aperture are allocated. */
enum { ARENA = 0x80800000, ARENA_BYTES = 0x10000 };
int psx_mod_gpu_dma_memory_contains(uint32_t address, uint32_t bytes) {
    return bytes && psx_mod_gpu_dma_aperture_offset_for(address, bytes, ARENA_BYTES, NULL);
}
int gpu_ws_local_split_source_width(void) { return 0; }

static const GrDrawTap *draw;
static const GpuCommandTap *cmd;
static GrDrawState state;
static int backend = GR_BACKEND_OPENGL, scale = 1;
void gr_set_draw_tap(const GrDrawTap *t) { draw = t; }
const GrDrawState *gr_draw_state(void) { return &state; }
void gr_set_tap_only(int on) { state.tap_only = on; }
GrBackend gr_backend(void) { return (GrBackend)backend; }
int gr_texture_filter(void) { return 0; }
void gpu_set_command_tap(const GpuCommandTap *t) { cmd = t; }
static GlPgxpDepthRules rules = { 0, 0, 3, 1024.0f, 4096.0f };
void gl_renderer_pgxp_depth_rules(GlPgxpDepthRules *out) { *out = rules; }

/* What the post effects are told: value 0 is what the title set last. */
static float camera;
static int asked[4];
static GlPostPicture between[2];
static double between_t = -1;
void gl_renderer_post_picture(int x, int y, int w, int h, GlPostPicture *out) {
    asked[0] = x; asked[1] = y; asked[2] = w; asked[3] = h;
    out->have = 1; out->projected = 0; out->v[0][0] = camera;
}
void gl_renderer_post_picture_between(const GlPostPicture *a, const GlPostPicture *b, double t) {
    between[0] = *a; between[1] = *b; between_t = t;
}

/* The pack: what the next draws use, by tag, and whether it is still there. */
static int pack, held = 1;
static uint32_t tags;
static PsxPresentationReplacement tagged[256];
uint32_t psx_presentation_gpu_tag_draw(void) {
    if (!pack) return 0;
    ++tags;
    memset(&tagged[tags % 256], 0, sizeof *tagged);
    tagged[tags % 256].key = (uint64_t)pack; tagged[tags % 256].alpha_mode = pack == 9 ? 0 : 1;
    return tags;
}
static int looked_up;
uint32_t psx_presentation_gpu_tag_texture(uint16_t texpage, uint16_t clut_x, uint16_t clut_y, const int limits[4], int semi) {
    assert(state.tap_only && texpage == 10 && clut_x == 640 && !clut_y && limits[2] == 7 && !semi);
    ++looked_up;
    return psx_presentation_gpu_tag_draw();
}
int psx_presentation_gpu_tagged_replacement(uint32_t tag, PsxPresentationReplacement *out) {
    if (tags - tag >= 256) return 0;
    *out = tagged[tag % 256];
    return 1;
}
int psx_presentation_gpu_replacement_held(const PsxPresentationReplacement *r) { return held && r->key; }

static PsxPresentationProvider provide;
static PsxPresentationPrepareFn prepare;
static PsxPresentationTriangle tris[64];
static PsxPresentationMaterial mats[64];
static uint32_t tri_count, mat_count;
static uint64_t versions, outputs;
static int live, refuse;
int psx_presentation_gpu_snapshot_async(PsxPresentationSnapshotReady ready, void *user) {
    if (refuse) return 0;
    ++live;
    ready(user, ++versions);
    return 1;
}
static int sides[4];
int psx_presentation_gpu_snapshot_wide_async(int base, int x, int y, int w, int h, PsxPresentationSnapshotReady ready, void *user) {
    (void)base; sides[0] = x; sides[1] = y; sides[2] = w; sides[3] = h;
    return psx_presentation_gpu_snapshot_async(ready, user);
}
void psx_presentation_gpu_release(uint64_t v) { assert(v && live > 0); --live; }
int psx_presentation_gpu_render(const PsxPresentationTriangle *t, uint32_t n,
                                const PsxPresentationMaterial *m, uint32_t k) {
    assert(n <= 64 && k <= 64);
    memcpy(tris, t, n * sizeof *t); memcpy(mats, m, k * sizeof *m);
    tri_count = n; mat_count = k; ++outputs;
    return 1;
}
uint64_t psx_presentation_gpu_output_version(void) { return outputs; }
int psx_presentation_gpu_output_scale(void) { return scale; }
float psx_presentation_gpu_line_sample(void) { return 1.0f / 64.0f; }
PsxPresentationProvider psx_presentation_gpu_provider(void) { return provide; }
int psx_presentation_gpu_has_provider(void) { return provide != NULL; }
static int too_large;
void psx_presentation_gpu_set_area(int x, int y, int w, int h) { assert(x >= 0 && y >= 0 && x + w <= 1024 && y + h <= 512); }
int psx_presentation_gpu_too_large(void) { return too_large; }
static uint64_t present_tag;
void psx_presentation_gpu_tag_present(uint64_t tag) { present_tag = tag; }
uint64_t psx_presentation_gpu_present_tag(void) { return present_tag; }
void psx_presentation_gpu_set_provider(PsxPresentationProvider p, void *user) { (void)user; provide = p; }
void psx_presentation_gpu_set_display_rate(PsxPresentationPrepareFn p) { prepare = p; }
void psx_presentation_gpu_set_native_display_rate(int on) { (void)on; }
void psx_presentation_gpu_set_wide_display_rate(int on) { (void)on; }
void psx_presentation_gpu_set_wide_replace(int on) { (void)on; }
void psx_presentation_gpu_acquire(void) {}
int psx_presentation_gpu_write_png(const char *p, int x, int y, int w, int h) {
    (void)p; return x == 0 && w == 320 && h == 240 && (y == 0 || y == 240);
}

/* A game that flips between y 0 and 240 every second VBlank and sends the next
 * picture's list right after the flip. */
enum { OT = 0x80010000 };
static int buffer;                          /* being shown */
static int last_shown = -1;
static int present(void) {
    int crop[4];
    const int repeated = last_shown == buffer;      /* the renderer compares rectangles only */
    last_shown = buffer;
    const int drawn = provide(NULL, 0, buffer * 240, 320, 240, repeated, crop);
    if (drawn) assert(crop[0] == 0 && crop[1] == buffer * 240 && crop[2] == 320 && crop[3] == 240);
    return drawn;
}
static int vblank(uint32_t flags) { psx_draw_list_vblank(flags); return provide ? present() : 0; }
static void flip(void) { buffer ^= 1; cmd->flip(0, buffer * 240, 320, 240); }
static int back_y(void) { return (buffer ^ 1) * 240; }
static void begin_list(void) {
    memset(&state, 0, sizeof state);
    state.area[1] = back_y(); state.area[2] = 319; state.area[3] = back_y() + 239;
    cmd->list(1);
    cmd->command(UINT32_MAX, 0x02);
    draw->fill(&state, 0, back_y(), 320, 240, 0x1F);
}
static void sprite(uint32_t address, int x, int y, uint32_t color) {
    cmd->command(address, 0x60);
    draw->rect(&state, x, y + back_y(), 8, 8, NULL, color, 0, 0, 0);
}
/* Left edge of triangle pair n of the last picture (pair 0 is the clear). */
static float left(int n) {
    const PsxPresentationTriangle *t = &tris[n * 2];
    const PsxPresentationMaterial *m = &mats[t->resource];
    return (float)t->vertices[0].x + (m->flags & PSX_PRESENTATION_PLACED ? (float)m->place_x : 0);
}
static float top(int n) { return (float)(tris[n * 2].vertices[0].y - buffer * 240); }

static uint32_t areas;
static void world(uint32_t address, int x, float z, int proven) {
    const int px[3] = { x, x + 20, x }, py[3] = { back_y() + 10, back_y() + 10, back_y() + 30 };
    const uint32_t c[3] = { 0x808080u, 0x808080u, 0x808080u };
    cmd->command(address, 0x20);
    state.precise = state.depth = proven;
    state.area_changes = areas;
    for (int i = 0; i < 3; ++i) {
        state.precise_xy[i * 2] = px[i] * 65536; state.precise_xy[i * 2 + 1] = py[i] * 65536;
        state.z[i] = z;
    }
    draw->triangle(&state, px, py, NULL, NULL, c, 0, 0, 0, 0, 0);
    state.precise = state.depth = 0;
}
/* Flags of triangle n of the depth scene (0 and 1 are the clear). */
static uint32_t deep(int n) {
    return tris[2 + n].flags & (PSX_PRESENTATION_DEPTH | PSX_PRESENTATION_DEPTH_TEST | PSX_PRESENTATION_DEPTH_RUN |
                                PSX_PRESENTATION_DEPTH_CLEAR);
}
static void depth_scene(int m) {
    begin_list();
    psx_mod_draw_owner_range(OT, OT + 512, 40, 0);
    ++areas;
    world(OT + 0, 10 + m, 2000.0f + (float)m * 10, 1);
    world(OT + 32, 40, 2000, 1);
    world(OT + 64, 70, 500, 1);             /* near the camera: painter order */
    world(OT + 96, 100, 2000, 1);
    world(OT + 128, 130, 2000, 0);          /* not proven 3D */
    world(OT + 160, 160, 2000, 1);
    world(OT + 192, 160, 2000, 1);
    world(OT + 224, 160, 2000, 1);
    world(OT + 256, 160, 2000, 1);          /* a run holds three */
    world(OT + 288, 190, 9000, 1);          /* a new pass over the same place */
    ++state.breaks;
    world(OT + 320, 190, 9000, 1);
    ++areas;
    world(OT + 352, 220, 9000, 1);
    cmd->list(0);
}

/* One 20 pixel tile, two triangles; part is its exact position's fraction, or
 * below 0 when that is not known. */
static void tile(uint64_t owner, int column, int row, int x, float part) {
    const uint32_t address = OT + 1024 + (uint32_t)(row * 8 + column) * 40;
    const int px[4] = { x, x + 20, x, x + 20 }, py[4] = { 0, 0, 20, 20 };
    const uint32_t c[3] = { 0x808080u, 0x808080u, 0x808080u };
    psx_mod_draw_owner_range(address, address + 40, owner, 0);
    cmd->command(address, 0x20);
    for (int t = 0; t < 2; ++t) {
        int tx[3], ty[3];
        for (int i = 0; i < 3; ++i) {
            tx[i] = px[i + t] + column * 20; ty[i] = py[i + t] + back_y() + 60 + row * 20;
            state.precise_xy[i * 2] = (int32_t)(((float)tx[i] + part) * 65536);
            state.precise_xy[i * 2 + 1] = ty[i] * 65536;
        }
        state.precise = part >= 0;
        draw->triangle(&state, tx, ty, NULL, NULL, c, 0, 0, 0, 0, 0);
    }
    state.precise = 0;
}
/* Corner j of triangle n past the clear, in pixels from the picture's top. */
static double at_x(int n, int j) { return tris[2 + n].vertices[j].x; }

static void picture(int x, uint32_t flags) {
    begin_list();
    psx_mod_draw_owner_range(OT, OT + 16, 7, flags);
    sprite(OT + 4, x, 50, 0x102030u);       /* named */
    sprite(OT + 64, x, 90, 0x102030u);      /* never named */
    cmd->list(0);
}

static void start(void) {
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_60);
    psx_mod_draw_interpolation_config(0, 0, 0);
    psx_draw_list_vblank(0);
    assert(cmd && draw && provide);
    flip(); flip();                         /* which buffers there are */
}
static void stop(void) {
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_OFF);
    psx_draw_list_vblank(0);
    assert(!cmd && !draw && !provide && !prepare && live == 0);
}

/* The same packet memory for every picture: a name ends with its list. */
static void used_again(uint32_t late) {
    start();
    psx_mod_draw_interpolation_config(0, 0, late);
    for (int i = 0; i < 2; ++i) {
        if (!late) flip();
        begin_list();
        if (!i) psx_mod_draw_owner_range(OT, OT + 16, 7, 0);
        psx_mod_draw_owner_range(OT + 64, OT + 80, 8, 0);
        sprite(OT + 4, 100 + i * 30, 50, 0); sprite(OT + 68, 10 + i * 10, 90, 0);
        cmd->list(0);
        if (late) flip();
        if (!i) { (void)vblank(0); (void)vblank(0); }
    }
    if (!late) assert(!vblank(0));
    assert(vblank(0) && left(1) == 130.0f && left(2) == 15.0f);
    stop();
}
/* What gpu.c does with a sprite whose place misses the draw area by this many
 * pixels: 1 when the list took it. */
static int beside(uint32_t address, int distance, int x, int y, int textured) {
    const int uv[4] = { 0, 0, 8, 8 };
    cmd->command(address, textured ? 0x64 : 0x60);
    if (!cmd->beside(distance)) { assert(!state.tap_only); return 0; }
    draw->rect(&state, x, y + back_y(), 8, 8, textured ? uv : NULL, 0x808080u, textured ? 640 : 0, 0, textured ? 10 : 0);
    cmd->beside_end();
    assert(!state.tap_only);
    return 1;
}
/* What has just left the picture is still in the one on the way to there. */
static void just_outside(void) {
    start();
    assert(!cmd->beside(1));                /* no list yet */
    for (int i = 0; i < 4; ++i) {
        flip(); begin_list();
        psx_mod_draw_owner_range(OT, OT + 16, 7, 0);
        psx_mod_draw_owner_range(OT + 16, OT + 32, 8, 0);
        psx_mod_draw_owner_range(OT + 32, OT + 48, 9, PSX_MOD_DRAW_HOLD);
        psx_mod_draw_owner_range(OT + 48, OT + 64, 10, PSX_MOD_DRAW_CUT);
        if (i & 1) {
            assert(beside(OT + 4, 12, 331, 50, 0));             /* right */
            assert(beside(OT + 20, 2, 60, 241, 1));             /* below, textured */
        } else {
            sprite(OT + 4, 291, 50, 0);
            const int uv[4] = { 0, 0, 8, 8 };
            cmd->command(OT + 20, 0x64);
            draw->rect(&state, 60, 231 + back_y(), 8, 8, uv, 0x808080u, 640, 0, 10);
        }
        assert(!beside(OT + 36, 1, 320, 90, 0));                /* stays where it is */
        assert(!beside(OT + 52, 1, 320, 90, 0));
        assert(!beside(OT + 68, 1, 320, 90, 0));                /* not named */
        assert(!beside(OT + 8, 49, 368, 90, 0));                /* cannot have come from inside */
        assert(beside(OT + 8, 48, 367, 90, 0));
        state.area[0] = 512; state.area[2] = 800;
        assert(!beside(OT + 12, 1, 801, 90, 0));                /* not of the picture */
        state.area[0] = 0; state.area[2] = 319;
        cmd->list(0);
        const int first = vblank(0), second = vblank(0);
        assert(!first && second == (i > 0));
        if (second) assert(left(1) == 311.0f && top(2) == 236.0f);
    }
    assert(looked_up == 2);

    /* It reads the frame's own picture: not kept, and no reason to stop. */
    for (int i = 0; i < 2; ++i) {
        flip(); begin_list();
        const int v = back_y() ? 240 : 0, uv[4] = { 0, v, 8, v + 8 };
        psx_mod_draw_owner_range(OT, OT + 16, 7, 0);
        sprite(OT + 4, 10 + i * 10, 50, 0);
        cmd->command(OT + 8, 0x64);
        assert(cmd->beside(1));
        draw->rect(&state, 320, back_y(), 8, 8, uv, 0x808080u, 0, 256, 2 << 7);
        cmd->beside_end();
        cmd->list(0);
        assert(!vblank(0) && vblank(0) == i);
    }
    assert(left(1) == 15.0f);

    /* The depth buffer: with the run that is open, and nothing after it is
     * drawn otherwise than without it. */
    rules.on = 1;
    uint32_t flags[2][4];
    for (int with = 0; with < 2; ++with) {
        for (int m = 0; m < 2; ++m) {
            flip(); begin_list();
            psx_mod_draw_owner_range(OT, OT + 512, 40, 0);
            ++areas;
            world(OT, 10 + m * 10, 2000, 1);
            world(OT + 32, 40, 2000, 1);
            if (with) {
                psx_mod_draw_owner_range(OT + 512, OT + 544, 41, 0);
                cmd->command(OT + 512, 0x20);
                assert(cmd->beside(6));
                world(OT + 512, 325, 9000, 1);
                cmd->beside_end();
            }
            world(OT + 64, 70, 2000, 1);
            world(OT + 96, 100, 2000, 1);
            cmd->list(0);
            (void)vblank(0);
            const int between_two = vblank(0);
            assert(between_two || !m);
        }
        assert(tri_count == 6u + (uint32_t)with);
        for (int i = 0, n = 0; i < 4 + with; ++i) if (!with || i != 2) flags[with][n++] = deep(i);
        if (with) assert(deep(2) == (PSX_PRESENTATION_DEPTH | PSX_PRESENTATION_DEPTH_TEST));
    }
    assert(!memcmp(flags[0], flags[1], sizeof flags[0]));
    rules.on = 0;
    stop();
}
/* Named before the flip and drawn after it: still named. */
static void named_before_flip(void) {
    start();
    for (int i = 0; i < 3; ++i) {
        psx_mod_draw_owner_range(OT, OT + 16, 7, 0);
        flip(); begin_list();
        sprite(OT + 4, 10 + i * 10, 50, 0);
        cmd->list(0);
        assert(!vblank(0) && vblank(0) == (i > 0));
    }
    assert(left(1) == 25.0f);
    stop();
}
/* Drawn onto the picture on screen after the next one's list: the native
 * picture has it, an in-between one would not. */
static void drew_on_shown(uint32_t late) {
    start();
    psx_mod_draw_interpolation_config(0, 0, late);
    for (int i = 0; i < 3; ++i) {
        if (late) { picture(10 + i * 10, 0); flip(); } else { flip(); picture(10 + i * 10, 0); }
        if (i < 2) { (void)vblank(0); (void)vblank(0); }
    }
    if (!late) assert(!vblank(0));
    state.area[1] = buffer * 240; state.area[3] = buffer * 240 + 239;
    cmd->command(OT + 64, 0x60);
    draw->rect(&state, 100, buffer * 240 + 100, 8, 8, NULL, 0, 0, 0, 0);
    assert(!vblank(0));
    stop();
}
/* A drawing area over the picture and the texels: what an earlier draw has read
 * is kept when a later one draws over it. */
/* A copy past the right or bottom edge of VRAM goes on at the other side: only
 * the pieces it really touches count. */
static int copied(int i, int x, int y, int w, int h) {
    const int uv[4] = { 0, 0, 8, 8 };
    flip(); begin_list();
    psx_mod_draw_owner_range(OT, OT + 16, 7, 0);
    cmd->command(OT + 4, 0x64);
    draw->rect(&state, 10 + i * 10, 50 + back_y(), 8, 8, uv, 0x808080u, 640, 0, 10);
    cmd->command(OT + 64, 0x80);
    draw->vram(x, y, w, h, 0); draw->vram(x, y, w, h, 1);
    cmd->command(OT + 128, 0x64);
    draw->rect(&state, 200, 50 + back_y(), 8, 8, uv, 0x808080u, 640, 0, 10);
    cmd->list(0);
    (void)vblank(0);
    return vblank(0);
}
static int refused_for_shown(void) {
    static const char key[] = "\"drew_on_shown_picture\":";
    char json[2048];
    assert(psx_draw_list_stats_json(json, sizeof json));
    const char *p = strstr(json, key);
    assert(p);
    return atoi(p + sizeof key - 1);
}
static void copy_wraps(void) {
    /* Where it goes; whether it changes texels the list has read. */
    static const struct { int x, y, w, h, texels; } beside_all[] = {
        { 752, 480, 16, 64, 0 },            /* rows 480-511 and 0-31 */
        { 632, 500, 16, 20, 1 },            /* the same, over the texels at 640,0 */
        { 1008, 482, 32, 20, 0 },           /* columns 1008-1023 and 0-15, below both buffers */
        { 400, 0, 200, 512, 0 },            /* to the edge, not past it */
    };
    start();
    const int before = refused_for_shown();
    (void)copied(0, 900, 0, 16, 16);
    int i = 1;
    for (unsigned k = 0; k < sizeof beside_all / sizeof *beside_all; ++k)
        for (int n = 0; n < 2; ++n, ++i) {
            assert(copied(i, beside_all[k].x, beside_all[k].y, beside_all[k].w, beside_all[k].h));
            assert(left(1) == 5.0f + (float)i * 10);
            /* Kept from before the copy only when it changes them. */
            assert((mats[tris[2].resource].texture_version != mats[tris[4].resource].texture_version) ==
                   beside_all[k].texels);
        }
    assert(refused_for_shown() == before);
    /* The far piece is in the hidden or the shown buffer: seen there. */
    int into = 0;
    for (int n = 0; n < 4; ++n, ++i) {
        (void)copied(i, 1016, 505, 24, 17);     /* also columns 0-15, rows 0-9 */
        into += !back_y();
    }
    assert(into == 2 && refused_for_shown() == before + 2);
    stop();
}
static void drew_on_texels(void) {
    const int uv[4] = { 0, 0, 8, 8 };
    start();
    for (int i = 0; i < 2; ++i) {
        flip(); begin_list();
        state.area[1] = 0; state.area[2] = 1023; state.area[3] = 511;
        psx_mod_draw_owner_range(OT, OT + 64, 9, 0);
        cmd->command(OT + 4, 0x64);
        draw->rect(&state, 10 + i * 10, back_y(), 8, 8, uv, 0x808080u, 640, 0, 10);
        cmd->command(OT + 20, 0x60);
        draw->rect(&state, 640, 0, 16, 16, NULL, 0, 0, 0, 0);
        cmd->command(OT + 32, 0x64);
        draw->rect(&state, 40, back_y() + 20, 8, 8, uv, 0x808080u, 640, 0, 10);
        cmd->list(0);
        (void)vblank(0);
    }
    assert(vblank(0) && left(1) == 15.0f && tri_count == 8);
    assert(mats[tris[2].resource].texture_version && mats[tris[6].resource].texture_version);
    assert(mats[tris[2].resource].texture_version != mats[tris[6].resource].texture_version);
    stop();
}

/* A trail over the picture on screen goes on into the wide margins: one copy a
 * side of what its strips read, drawn in the list's order. */
static void trail(void) {
    start();
    for (int i = 0; i < 4; ++i) {
        const int other = i == 3;           /* copies neither picture's rows */
        flip(); begin_list();
        state.wide_target = 1; state.wide_width = 426; state.wide_offset = 53;
        psx_mod_draw_owner_range(OT, OT + 16, 7, 0);
        sprite(OT + 4, 10 + i * 10, 50, 0);
        cmd->command(OT + 32, 0x66);
        for (int row = 0; row < 2; ++row)
            for (int right = 0; right < 2; ++right)
                draw->wide_feedback(&state, 0, &(WsFeedbackCopy){ right ? 320 : -53, (other ? 485 : buffer * 240) + row * 8, 8, 0, 512,
                                    right ? 320 : -53, back_y() + 100 + row * 8, 53, 8 }, 0x201008u, 0, 0);
        sprite(OT + 48, 200, 50, 0);
        cmd->list(0);
        (void)vblank(0);
        psx_draw_list_vblank(0);
        int crop[4];
        const int drawn = provide(NULL, 0, buffer * 240, 426, 240, 1, crop);
        assert(drawn == (i == 1 || i == 2));
        if (!drawn) continue;
        int n = 0;
        for (uint32_t k = 0; k < tri_count; ++k) {
            const PsxPresentationMaterial *m = &mats[tris[k].resource];
            const PsxPresentationDrawVertex *v = tris[k].vertices;
            if (!(m->flags & PSX_PRESENTATION_WIDE_SOURCE)) continue;
            const int x = n & 1 ? 373 : 0, y = buffer * 240 + 100 + (n >> 1) * 8;
            assert(v[0].x == x && v[1].x == x + 53 && v[0].y == y && v[1].y == y + 8);
            assert(v[0].uv[0] == 0 && v[1].uv[0] == 53 && v[0].uv[1] == (n >> 1) * 8 && m->texture_version && !m->semi);
            ++n;
        }
        assert(n == 4 && !(mats[tris[tri_count - 1].resource].flags & PSX_PRESENTATION_WIDE_SOURCE));
        assert(sides[0] == 373 && sides[1] == buffer * 240 && sides[2] == 53 && sides[3] == 16);
    }
    char json[2048];
    assert(psx_draw_list_stats_json(json, sizeof json) && strstr(json, "\"unsupported_draw\":1"));
    stop();
}

/* The same from two kept margins, one upside down; a third in one picture, or one that changes
 * after it was read, leaves the native picture. */
static void stored(void) {
    start();
    for (int i = 0; i < 6; ++i) {
        flip(); begin_list();
        state.wide_target = 1; state.wide_width = 426; state.wide_offset = 53;
        psx_mod_draw_owner_range(OT, OT + 16, 7, 0);
        draw->wide_keep(GR_WIDE_KEPT(4));
        sprite(OT + 4, 10 + i * 10, 50, 0);
        cmd->command(OT + 32, 0x64);
        for (int k = 0; k < (i == 3 ? 3 : 2); ++k)
            draw->wide_feedback(&state, GR_WIDE_KEPT(4 + k), &(WsFeedbackCopy){ 0, k ? 205 : 6, k ? -200 : 200, k ? 26 : 0, 512,
                                k & 1 ? 320 : -53, back_y() + 10, 53, 200 }, 0x808080u, 0, -1);
        draw->wide_keep(GR_WIDE_KEPT(i == 5 ? 5 : 6));
        cmd->list(0);
        (void)vblank(0);
        psx_draw_list_vblank(0);
        int crop[4], n = 0;
        const int drawn = provide(NULL, 0, buffer * 240, 426, 240, 1, crop);
        assert(drawn == (i == 1 || i == 2));
        for (uint32_t k = 0; drawn && k < tri_count; ++k) {
            const PsxPresentationDrawVertex *v = tris[k].vertices;
            if (!(mats[tris[k].resource].flags & PSX_PRESENTATION_WIDE_SOURCE)) continue;
            assert(v[0].x == (n ? 373 : 0) && v[0].uv[0] == 0 && v[1].uv[0] == 53);
            assert(v[0].uv[1] == (n ? 179 : 0) && v[1].uv[1] == (n ? -21 : 200));       /* the second upside down */
            assert(v[2].uv[0] == 0 && v[2].uv[1] == (n ? 180 : 200));
            ++n;
        }
        assert(n == (drawn ? 2 : 0));
        if (drawn) assert(sides[0] == 0 && sides[1] == 26 && sides[2] == 53 && sides[3] == 180);
    }
    char json[2048];
    assert(psx_draw_list_stats_json(json, sizeof json) && strstr(json, "\"unsupported_draw\":3"));
    stop();
}

/* A drawing area larger than the picture: tiles that end where the texels
 * begin have not drawn over them. */
static void ends_at_texels(void) {
    const uint32_t c[3] = { 0x808080u, 0x808080u, 0x808080u };
    start();
    for (int i = 0; i < 3; ++i) {
        flip(); begin_list();
        state.area[1] = 0; state.area[2] = 1023; state.area[3] = 511;
        psx_mod_draw_owner_range(OT, OT + 512, 9, 0);
        sprite(OT + 4, 10 + i * 10, 50, 0);
        for (int k = 0; k < 8; ++k) {
            const int y = back_y() + k * 16, v = k * 16;
            const int px[4] = { 304, 320, 304, 320 }, py[4] = { y, y, y + 16, y + 16 };
            const int tu[4] = { 0, 15, 0, 15 }, tv[4] = { v, v, v + 15, v + 15 };
            cmd->command(OT + 64 + (uint32_t)k * 40, 0x2C);
            for (int t = 0; t < 2; ++t) draw->triangle(&state, px + t, py + t, tu + t, tv + t, c, 0, 0, 500, 5, 0);
        }
        cmd->list(0);
        (void)vblank(0);
        assert(vblank(0) == (i > 0));
    }
    assert(left(1) == 25.0f);
    stop();
}

/* Post effects: a frame keeps what was set when it was drawn, whatever the title
 * set since, and an in-between picture says where between the two it is. */
static void post_values(uint32_t late) {
    start();
    psx_mod_draw_interpolation_config(0, 0, late);
    between_t = -1;
    for (int i = 0; i < 2; ++i) {
        if (!late) flip();
        camera = 1.0f + (float)i;
        const int into = back_y();
        picture(10 + i * 10, 0);
        if (late) flip();
        if (!late) (void)vblank(0);         /* hands it over */
        assert(asked[0] == 0 && asked[1] == into && asked[2] == 320 && asked[3] == 240);
        camera = 9;                         /* the title is a picture further by now */
        if (late && !i) (void)vblank(0);
        if (!i) { assert(!vblank(0)); assert(between_t == -1); }
    }
    assert(vblank(0) && between_t == 0.5);
    assert(between[0].v[0][0] == 1.0f && between[1].v[0][0] == 2.0f);
    stop();
}

static int titles_own(void *user, int x, int y, int w, int h, int repeated, int crop[4]) {
    (void)user; (void)x; (void)y; (void)w; (void)h; (void)repeated; (void)crop;
    return 0;
}
static uint64_t titles_prepare(void *user, double alpha) { (void)user; (void)alpha; return 0; }
/* The title registers its own pictures while smooth motion is on: they stay. */
static void taken_over(void) {
    start();
    provide = titles_own; prepare = titles_prepare;
    (void)vblank(0);
    assert(!cmd && !draw && !strcmp(psx_mod_draw_interpolation_reason(), "own_pictures"));
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_DISPLAY); (void)vblank(0);
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_OFF); (void)vblank(0);
    assert(provide == titles_own && prepare == titles_prepare && live == 0);
    provide = NULL; prepare = NULL;
}

/* A title that names its packets only while it is told that this is worth it. */
static void asks_first(void) {
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_60);
    (void)vblank(0);
    assert(psx_mod_draw_interpolation_active() && !psx_draw_list_active() && !cmd);
    psx_mod_draw_owner_range(OT, OT + 16, 7, 0);
    (void)vblank(0);
    assert(psx_mod_draw_interpolation_active() && psx_draw_list_active() && cmd);
    stop();
    assert(!psx_mod_draw_interpolation_active() && !psx_draw_list_active());
}

/* Display rate, two extra pictures a VBlank, and the game needs longer for one
 * picture than for the last: 25, 27.5 and never back. */
static void late_picture(void) {
    start(); scale = 8;
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_DISPLAY);
    picture(10, 0); (void)vblank(0); (void)vblank(0);
    flip(); picture(20, 0); (void)vblank(0); (void)vblank(0);
    flip(); picture(30, 0);
    assert(!vblank(0) && prepare(NULL, 0.75) && left(1) == 22.5f);
    assert(vblank(0) && left(1) == 25.0f && prepare(NULL, 0.75) && left(1) == 27.5f);
    assert(vblank(0) && left(1) == 27.5f && prepare(NULL, 0.75) && left(1) == 27.5f);
    flip(); picture(40, 0);                 /* the next pair starts over: three VBlanks */
    assert(!vblank(0) && prepare(NULL, 0.75) && fabsf(left(1) - 31.67f) < 0.1f);
    scale = 1; stop();
}
/* Display rate, a new picture at every VBlank: the extra one is half way. */
static void every_vblank(void) {
    start(); scale = 8;
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_DISPLAY);
    for (int i = 0; i < 4; ++i) {
        flip(); picture(10 + i * 8, 0);
        assert(!vblank(0));
    }
    assert(prepare(NULL, 0.75) && left(1) == 30.0f);
    scale = 1; stop();
}

/* One packet name for many draws: the k-th goes with the k-th of its own name,
 * and one the older list does not have stays where it is. */
static void many_of_one_name(void) {
    start();
    for (int m = 0; m < 2; ++m) {
        flip(); begin_list();
        psx_mod_draw_owner_range(OT, OT + 16, 7, 0); psx_mod_draw_owner_range(OT + 64, OT + 80, 8, 0);
        for (int k = 0; k < 10; ++k) {
            sprite(OT + 4, 20 * k + m * 2 * k, 50, 0);
            if (k < 9 + m) sprite(OT + 68, 20 * k + m * 10, 90, 0);
        }
        cmd->list(0); (void)vblank(0);
    }
    assert(vblank(0) && tri_count == 42);
    for (int k = 0; k < 10; ++k) {
        assert(left(1 + k * 2) == 21.0f * (float)k);
        assert(left(2 + k * 2) == 20.0f * (float)k + (k < 9 ? 5.0f : 10.0f));
    }
    stop();
}

int main(void) {
    char json[2048];
    enum { Z = PSX_PRESENTATION_DEPTH, T = Z | PSX_PRESENTATION_DEPTH_TEST, RUN = T | PSX_PRESENTATION_DEPTH_RUN,
           CLEAR = RUN | PSX_PRESENTATION_DEPTH_CLEAR };
    assert(!strcmp(psx_mod_draw_interpolation_reason(), "off"));
    /* Off, or a title that never asked: nothing is installed. */
    psx_draw_list_vblank(0);
    assert(!cmd && !draw && !provide);
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_60);
    psx_draw_list_vblank(0);
    assert(!cmd && !draw && !provide);
    assert(!strcmp(psx_mod_draw_interpolation_reason(), "not_named"));
    asks_first();
    post_values(0);
    post_values(PSX_MOD_DRAW_INTERPOLATION_LATE);

    start();
    picture(10, 0); assert(!vblank(0));     /* no pair yet */
    assert(!vblank(0));
    flip(); picture(20, 0);
    assert(!vblank(0));                     /* the picture at 10, as drawn */
    assert(vblank(0));                      /* half way to 20 */
    assert(tri_count == 6 && left(1) == 15.0f && top(1) == 50.0f);
    assert(left(2) == 20.0f && top(2) == 90.0f);      /* unnamed: as in the newer list */
    assert(psx_draw_list_stats_json(json, sizeof json));
    assert(strstr(json, "\"blended\":1,\"moved\":0,\"no_partner\":0,\"joined\":0,\"jumped\":0,\"held\":0,\"unnamed\":2"));
    /* The end points by hand. */
    assert(psx_draw_list_write_png("x", 0.0) && left(1) == 10.0f);
    assert(psx_draw_list_write_png("x", 1.0) && left(1) == 20.0f);
    assert(!psx_draw_list_write_png("x", 1.5));
    /* The older one's picture is asked once more than expected: never back. */
    assert(vblank(0) && left(1) == 15.0f);
    /* That one took three VBlanks, so the next is expected to. */
    flip(); picture(26, 0);
    assert(!vblank(0) && vblank(0) && left(1) == 22.0f);
    flip(); picture(20, 0); (void)vblank(0); (void)vblank(0);
    /* At 1x a sprite lands on whole pixels; at 4x on quarters. */
    flip(); picture(21, 0);
    assert(!vblank(0) && vblank(0) && left(1) == 21.0f);
    scale = 4;
    flip(); picture(20, 0);
    assert(!vblank(0) && vblank(0) && left(1) == 20.5f);
    scale = 1;

    /* HOLD and CUT stay as in the newer list, so does a jump. Without any
     * blended primitive the native picture stays. */
    flip(); picture(30, PSX_MOD_DRAW_HOLD);
    assert(!vblank(0) && !vblank(0));
    flip(); picture(40, PSX_MOD_DRAW_CUT);
    assert(!vblank(0) && !vblank(0));
    flip(); picture(200, 0);
    assert(!vblank(0) && !vblank(0));
    assert(psx_draw_list_stats_json(json, sizeof json) && strstr(json, "\"jumped\":1"));
    flip(); picture(210, 0);
    assert(!vblank(0) && vblank(0) && left(1) == 205.0f);

    /* Another owner at the same place in memory is not a partner. */
    flip(); begin_list();
    psx_mod_draw_owner_range(OT, OT + 16, 8, 0);
    sprite(OT + 4, 212, 50, 0);
    cmd->list(0);
    assert(!vblank(0) && !vblank(0));
    assert(psx_draw_list_stats_json(json, sizeof json) && strstr(json, "\"no_partner\":1"));

    /* The same owner in other memory is: only its place in the range counts. */
    flip(); begin_list();
    psx_mod_draw_owner_range(OT + 0x400, OT + 0x410, 8, 0);
    sprite(OT + 0x404, 222, 50, 0);
    cmd->list(0);
    assert(!vblank(0) && vblank(0) && left(1) == 217.0f);

    /* Packets in the aperture, up to its last word; the DMA walker gives their
     * address without the segment. A range past the allocation is refused. */
    for (int i = 0; i < 2; ++i) {
        const uint32_t last = ARENA + ARENA_BYTES - 16;
        flip(); begin_list();
        psx_mod_draw_owner_range(ARENA, ARENA + 16, 20, 0);
        psx_mod_draw_owner_range(last, last + 16, 21, 0);
        psx_mod_draw_owner_range(ARENA + 0x100, last + 32, 22, 0);
        sprite((ARENA & 0x1FFFFFFF) + 4, 10 + i * 10, 50, 0);
        sprite((last & 0x1FFFFFFF) + 4, 30 + i * 10, 50, 0);
        sprite((ARENA & 0x1FFFFFFF) + 0x104, 50 + i * 10, 50, 0);
        cmd->list(0);
        assert(!vblank(0) && vblank(0) == i);
    }
    assert(left(1) == 15.0f && left(2) == 35.0f && left(3) == 60.0f);

    /* The title gives the movement: no partner, one rigid piece, newer colour. */
    flip(); begin_list();
    psx_mod_draw_owner_moved(OT, OT + 32, 6 * 65536, -65536 * 3);
    sprite(OT + 4, 100, 50, 0x0000FFu);
    sprite(OT + 20, 108, 58, 0x00FF00u);
    psx_mod_draw_owner_moved(OT + 0x100, OT + 0x110, 49 * 65536, 0);
    sprite(OT + 0x104, 150, 50, 0);         /* further than max_move */
    psx_mod_draw_owner_moved(OT + 0x200, OT + 0x210, 65536, 0);
    psx_mod_draw_owner_range(OT + 0x200, OT + 0x210, 30, PSX_MOD_DRAW_HOLD);
    sprite(OT + 0x204, 170, 50, 0);         /* the later call wins */
    cmd->list(0);
    assert(!vblank(0) && vblank(0));
    assert(left(1) == 97.0f && top(1) == 52.0f && left(2) == 105.0f && top(2) == 60.0f);
    assert(left(3) == 150.0f && left(4) == 170.0f);
    assert(tris[2].vertices[0].color[0] == 1.0f && tris[4].vertices[0].color[1] == 1.0f);
    assert(psx_draw_list_stats_json(json, sizeof json));
    assert(strstr(json, "\"blended\":0,\"moved\":2,\"no_partner\":0,\"joined\":0,\"jumped\":1,\"held\":1"));

    assert(!strcmp(psx_mod_draw_interpolation_reason(), "none"));

    /* PGXP depth buffer: tested, cleared and grouped as the native renderer
     * does, and a depth moves with its corner. */
    rules.on = 1;
    flip(); depth_scene(0); assert(!vblank(0));
    flip(); depth_scene(10); assert(!vblank(0) && vblank(0) && tri_count == 14);
    {
        const uint32_t want[12] = { CLEAR, T, Z, RUN, 0, RUN, T, T, RUN, CLEAR, RUN, CLEAR };
        for (int i = 0; i < 12; ++i) assert(deep(i) == want[i]);
    }
    assert(tris[2].vertices[0].x == 15.0 && tris[2].vertices[0].color[3] == 2050.0f);
    assert(tris[3].vertices[2].color[3] == 2000.0f && tris[6].vertices[0].color[3] == 1.0f);
    /* A given movement can include the distance; without it that stays the newest. */
    for (int far = 0; far < 2; ++far) {
        flip(); begin_list();
        if (far) psx_mod_draw_owner_moved_far(OT, OT + 32, 6 * 65536, 0, 100 * 65536);
        else psx_mod_draw_owner_moved(OT, OT + 32, 6 * 65536, 0);
        world(OT + 0, 100, 2000, 1);
        cmd->list(0);
        assert(!vblank(0) && vblank(0) && tri_count == 3);
        assert(tris[2].vertices[0].x == 97.0 && tris[2].vertices[0].color[3] == (far ? 1950.0f : 2000.0f));
    }
    rules.on = 0;                           /* off: known, not tested */
    flip(); depth_scene(20); (void)vblank(0); (void)vblank(0);
    flip(); depth_scene(30); assert(!vblank(0) && vblank(0) && deep(0) == Z && deep(4) == 0 && deep(9) == Z);

    /* Tiles that meet stay together: a new one, and one behind it that only
     * touches that, go with the tiles that were there. One tile's exact place
     * is not known in the older picture. */
    flip(); begin_list(); tile(100, 0, 0, 100, 0.25f); tile(101, 1, 0, 100, -1); cmd->list(0); (void)vblank(0); (void)vblank(0);
    flip(); begin_list();
    tile(100, 0, 0, 104, 0.75f); tile(101, 1, 0, 104, 0.75f); tile(103, 3, 0, 104, 0.75f); tile(102, 2, 0, 104, 0.75f);
    tile(104, 1, 3, 104, 0.75f);            /* new and by itself: where it is */
    tile(105, 4, 1, 104, 0.75f);            /* touches one corner only: too */
    cmd->list(0);
    assert(!vblank(0) && vblank(0) && tri_count == 14);
    assert(at_x(0, 0) == 102.5 && at_x(0, 1) == 122.5);
    /* Its far edge has no exact neighbour: it came 4 whole pixels. */
    assert(at_x(2, 0) == 122.5 && at_x(2, 1) == 142.75);
    assert(at_x(6, 0) == 142.75 && at_x(6, 1) == 162.75);
    assert(at_x(4, 0) == 162.75 && at_x(4, 1) == 182.75 && at_x(5, 2) == 182.75);
    assert(at_x(8, 0) == 124.75 && at_x(10, 0) == 184.75);
    assert(psx_draw_list_stats_json(json, sizeof json));
    assert(strstr(json, "\"blended\":2,\"moved\":0,\"no_partner\":2,\"joined\":2,"));

    /* HD replacements: each textured draw keeps the one it was drawn with
     * (pack 9: not in it), and the title can ask why when one was dropped. */
    for (int i = 0; i < 3; ++i) {
        flip(); begin_list();
        for (int k = 0; k < 3; ++k) {
            const int uv[4] = { 0, 0, 8, 8 };
            pack = k == 1 ? 9 : 5 + k;
            psx_mod_draw_owner_range(OT + 64 + (uint32_t)k * 40, OT + 104 + (uint32_t)k * 40, 7 + (uint64_t)k, 0);
            cmd->command(OT + 64 + (uint32_t)k * 40, 0x64);
            draw->rect(&state, 10 + k * 20 + i * 10, back_y(), 8, 8, uv, 0x808080u, 640, 0, 10);
        }
        cmd->list(0);
        pack = 0;
        held = i < 2;
        const int first = vblank(0), second = vblank(0);
        assert(!first && second == (i == 1));
        if (i != 1) continue;
        assert(tri_count == 8 && left(1) == 15.0f && mats[tris[0].resource].replacement.alpha_mode == 0);
        assert(mats[tris[2].resource].replacement.key == 5 && mats[tris[3].resource].replacement.key == 5);
        assert(mats[tris[4].resource].replacement.alpha_mode == 0 && mats[tris[6].resource].replacement.key == 7);
    }
    assert(!strcmp(psx_mod_draw_interpolation_reason(), "replacement_textures"));
    held = 1;
    flip(); picture(10, 0); (void)vblank(0);
    flip(); picture(10, 0); (void)vblank(0);
    assert(!strcmp(psx_mod_draw_interpolation_reason(), "none"));
    flip(); picture(200, 0); (void)vblank(0);

    /* A cut: called with the list sent, it is for the next one; called with
     * the list still to come, for that one (and, harmlessly, the one after). */
    flip(); picture(10, 0); assert(!vblank(0) && !vblank(0));
    psx_mod_draw_interpolation_cut();
    flip(); picture(20, 0); assert(!vblank(0) && !vblank(0));
    flip(); picture(30, 0); assert(!vblank(0) && vblank(0) && left(1) == 25.0f);
    flip(); psx_mod_draw_interpolation_cut();
    picture(40, 0); assert(!vblank(0) && !vblank(0));
    flip(); picture(50, 0); assert(!vblank(0) && !vblank(0));
    flip(); picture(60, 0); assert(!vblank(0) && vblank(0) && left(1) == 55.0f);

    /* Fast-forward and loaded states start over. */
    flip(); picture(70, 0); assert(!vblank(PSX_DRAW_LIST_SUSPEND));
    assert(!cmd && !draw && !strcmp(psx_mod_draw_interpolation_reason(), "suspended"));
    psx_draw_list_vblank(0);
    flip(); flip();
    picture(10, 0); assert(!vblank(0) && !vblank(0));
    psx_draw_list_reset();
    psx_draw_list_vblank(0);
    flip(); flip();
    picture(14, 0); assert(!vblank(0) && !vblank(0));
    flip(); picture(20, 0); assert(!vblank(0) && vblank(0) && left(1) == 17.0f);

    /* A list still being drawn at the VBlank is not used half finished, and
     * drawing after the hand-over takes the picture back. */
    flip(); begin_list();
    psx_mod_draw_owner_range(OT, OT + 16, 7, 0);
    sprite(OT + 4, 26, 50, 0);
    assert(!vblank(0) && !vblank(0));
    cmd->list(0);
    flip(); picture(30, 0);
    assert(!vblank(0));
    sprite(OT + 4, 30, 100, 0);
    assert(!vblank(0));

    /* Textures: an upload over what this frame has read keeps the older texels. */
    for (int i = 0; i < 2; ++i) {
        const int uv[4] = { 0, 0, 8, 8 };
        flip(); begin_list();
        psx_mod_draw_owner_range(OT, OT + 32, 9, 0);
        cmd->command(OT + 4, 0x64);
        draw->rect(&state, 10 + i * 10, back_y(), 8, 8, uv, 0x808080u, 640, 0, 10);
        draw->vram(640, 0, 16, 16, 0); draw->vram(640, 0, 16, 16, 1);
        cmd->command(OT + 16, 0x64);
        draw->rect(&state, 40, back_y() + 20, 8, 8, uv, 0x808080u, 640, 0, 10);
        cmd->list(0);
        assert(!vblank(0));
        if (i) assert(vblank(0)); else (void)vblank(0);
    }
    assert(left(1) == 15.0f && mat_count == 3);
    assert(mats[1].texture_version && mats[2].texture_version &&
           mats[1].texture_version != mats[2].texture_version);

    /* A draw into the picture on screen: the list is not all of it. */
    flip(); begin_list();
    state.area[1] = buffer * 240; state.area[3] = buffer * 240 + 239;
    cmd->command(OT + 4, 0x60);
    draw->rect(&state, 10, buffer * 240, 8, 8, NULL, 0, 0, 0, 0);
    cmd->list(0);
    assert(!vblank(0) && !vblank(0));
    assert(psx_draw_list_stats_json(json, sizeof json) && strstr(json, "\"drew_on_shown_picture\":1"));
    /* A renderer with no snapshot to spare: native, and nothing leaks. */
    refuse = 1;
    flip(); picture(10, 0); assert(!vblank(0) && !vblank(0));
    refuse = 0;

    /* Two flips between two presents: the same rectangle, but a new picture. */
    flip(); picture(10, 0); (void)vblank(0);
    flip(); picture(20, 0); (void)vblank(0);
    flip(); picture(30, 0); flip(); picture(40, 0);
    assert(!vblank(0) && vblank(0) && left(1) == 35.0f);
    /* No lists meanwhile: the last in-between does not stay up. */
    refuse = 1;
    for (int i = 0; i < 3; ++i) {
        flip(); picture(50, 0); flip(); picture(60, 0);
        assert(!vblank(0));
    }
    refuse = 0;
    stop();

    /* Late submission: the list goes out just before the flip. */
    start();
    psx_mod_draw_interpolation_config(0, 0, PSX_MOD_DRAW_INTERPOLATION_LATE);
    picture(10, 0); flip(); (void)vblank(0); (void)vblank(0);
    picture(20, 0); flip();
    assert(vblank(0) && left(1) == 15.0f);  /* on its way to 20 */
    assert(!vblank(0));                     /* there: the native picture */
    picture(40, 0); flip();
    assert(vblank(0) && left(1) == 30.0f);
    refuse = 1;
    picture(50, 0); flip(); (void)vblank(0); (void)vblank(0);
    picture(60, 0); flip();
    assert(!vblank(0));                     /* not the way to 40 once more */
    refuse = 0;
    stop();

    many_of_one_name();
    used_again(0);
    used_again(PSX_MOD_DRAW_INTERPOLATION_LATE);
    named_before_flip();
    just_outside();
    drew_on_shown(0);
    drew_on_shown(PSX_MOD_DRAW_INTERPOLATION_LATE);
    copy_wraps();
    drew_on_texels();
    ends_at_texels();
    trail();
    stored();

    /* Display rate: places between the native ones. */
    start();
    psx_mod_draw_interpolation_config(0, 0, 0);
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_DISPLAY);
    scale = 8;
    assert(prepare);
    picture(10, 0); (void)vblank(0); (void)vblank(0);
    flip();
    assert(!vblank(0));
    assert(prepare(NULL, 0.75) == PSX_PRESENTATION_NOT_READY);
    picture(20, 0);
    assert(vblank(0) && left(1) == 15.0f);
    assert(prepare(NULL, 0.75) && left(1) > 15.0f && left(1) < 20.0f);
    /* The next picture's list is ready before its own present. */
    flip(); picture(30, 0); psx_draw_list_vblank(0);
    assert(!prepare(NULL, 0.75));
    stop();

    late_picture();
    every_vblank();

    /* The title draws its own in-between pictures: keep out of the way. */
    taken_over();
    provide = titles_own;
    psx_draw_list_set_mode(PSX_SMOOTH_MOTION_60);
    psx_draw_list_vblank(0);
    assert(!psx_mod_draw_interpolation_active());
    assert(!cmd && !draw && provide == titles_own && !strcmp(psx_mod_draw_interpolation_reason(), "own_pictures"));
    provide = NULL; backend = GR_BACKEND_VULKAN;
    psx_draw_list_vblank(0);
    assert(!cmd && !draw && !provide && !strcmp(psx_mod_draw_interpolation_reason(), "not_opengl"));
    assert(!psx_mod_draw_interpolation_active());
    return 0;
}
