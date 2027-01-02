/* In-between pictures from two frames' draw lists (presentation_list.h).
 *
 * Emulation thread: the taps below record every primitive the game draws into
 * the buffer it will show next, with the name its title gave the packet. A
 * finished frame goes to the GL owner behind an ordered VRAM snapshot, so its
 * textures are the ones its own draws used.
 * GL owner: at a repeated native present the shown frame and the next one
 * already drawn (or, for a title that draws late, the previous and the shown
 * one) are paired, and the newer list is drawn into the private target. */
#include "presentation_list.h"
#include "gpu.h"
#include "gpu_gl_renderer.h"
#include "gpu_line_quad.h"
#include "gpu_render.h"
#include "gpu_uv.h"
#include "mod_memory.h"
#include "mod_plugins.h"
#include "presentation_gpu.h"
#include "presentation_wide.h"
#include "psx_memory.h"
#include "ws_feedback_rect.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VRAM_W 1024
#define MAX_W PSX_PRESENTATION_MAX_WIDTH        /* of a native-wide picture */
#define VRAM_H 512

/* The native renderer's backdrop-stretch policy (bd_prim_gate). */
extern int g_ws_bd_stretch_on, g_ws_bd_stretch_pct, g_ws_bd_phase_mode, g_ws_tex_edge_pct;
extern int psx_ws_prim_in_backdrop(void);
extern int gpu_ws_nw_flat_backdrop_enabled(void);
extern int gpu_ws_background_requires_full_composite(void);
extern int gpu_ws_local_split_source_width(void);

enum { FRAMES = 6, EPOCHS = 3, MAX_DRAWS = 131072 };
enum { SHAPE_TRI, SHAPE_LINE, SHAPE_SIDE };     /* SIDE: a WsFeedbackCopy by two corners, see Side */
enum { IN_NATIVE = 1, IN_WIDE = 2 };

/* Why a frame has no in-between picture. */
enum {
    WHY_NONE, WHY_NO_TARGET, WHY_FRONT, WHY_FEEDBACK, WHY_UNSUPPORTED, WHY_UPLOADS,
    WHY_BUFFER, WHY_EMPTY, WHY_ROOM, WHY_BUSY, WHY_TEXTURES, WHY_COUNT
};
static const char *const why_name[WHY_COUNT] = {
    "none", "single_buffer", "drew_on_shown_picture", "samples_own_picture", "unsupported_draw",
    "too_many_vram_changes", "unexpected_buffer", "no_draws", "too_many_draws", "renderer_busy",
    "replacement_textures"
};

typedef struct Rect { int x, y, w, h; } Rect;
typedef struct Draw {
    float x[3], y[3], q[3], u[3], v[3];
    uint32_t color[3];
    uint32_t material;
    uint32_t replacement;           /* recorded: the draw's tag; handed over: 1 + its replacement */
    uint8_t shape, where, precise, perspective;
    int16_t shift, clip0, clip1;    /* native-wide: view shift, inclusive columns */
    uint8_t stretch;                /* native-wide backdrop: 0, 1, 2 (edges only) */
    uint8_t wide_space;             /* x already counts wide columns */
    uint8_t fill;                   /* colour is a 5-bit GP0(02h) clear */
    uint8_t depth, depth_test;      /* z is known; the depth buffer tests it */
    uint8_t side;                   /* SHAPE_SIDE: Frame.side it reads, u and v in its surface,
                                     * u[2] and v[2] the rows from and to */
    float z[3];
    uint32_t run, clear;            /* tested: its run and depth clear, counted */
    /* A polygon's corners as the game sent them: where two are the same, the
     * polygons share that corner. upright: a four-cornered one that is a plain
     * rectangle in this picture (as_rect in gpu.c). */
    uint8_t polygon, upright;
    int16_t px[3], py[3];
    /* Newer frame: how far each corner came, and whether that is a whole number
     * of native pixels. */
    uint8_t moves, whole_move[3];
    float mx[3], my[3];
} Draw;
typedef struct Command {
    uint64_t owner;
    uint32_t sub, first, draws;
    uint16_t kind;
    uint8_t named, flags, moved;
    uint8_t lone;                   /* newer frame: no partner, stands still */
    float move[3];                  /* moved: new minus old place, native pixels, and distance */
    uint32_t match;                 /* newer frame: 1 + the older command */
} Command;
typedef struct Material { PsxPresentationMaterial m; uint32_t epoch; } Material;
/* What tagged sprites read for the wide margins: columns and rows of the
 * native-wide surface of the picture on screen (left, right), or of a margin
 * kept with a stored picture (two of those). Either may change before this
 * picture's in-betweens are drawn, so a copy is kept. */
enum { SIDES_SHOWN = 2, SIDES = 4 };
typedef struct Side { Rect r; int base; uint64_t version; } Side;

enum { FRAME_FREE, FRAME_BUILD, FRAME_SENT, FRAME_ORPHAN };
typedef struct Frame {
    _Atomic int state;
    _Atomic int late;               /* more was drawn after it was handed over */
    uint32_t serial, shown, generation, period;
    int cut, why, accurate;
    Rect region;
    int ops, wide, wide_width, wide_offset;   /* wide: 1 usable, -1 not */
    int whole;                      /* the wide surface's middle is its own too */
    Draw *draws;
    Command *commands;
    Material *materials;
    PsxPresentationReplacement *replacements;   /* GL owner */
    uint32_t replacement_count, replacement_room;
    uint32_t draw_count, draw_room, command_count, command_room, material_count, material_room;
    uint64_t version[EPOCHS];
    Side side[SIDES];
    int sides_sent;
    uint32_t epoch;
    GlPostPicture post;             /* what the post effects are told about it */
    /* GL owner: the result of pairing with an older frame. */
    uint32_t paired;
    uint32_t blended, moved, alone, joined, jumped, held, unnamed;
} Frame;

static Frame s_frames[FRAMES];
static int s_mode, s_supported, s_installed;
static uint32_t s_max_move = 48, s_lists_per_frame, s_flags;
static _Atomic uint32_t s_generation = 1;

static struct {
    _Atomic uint64_t frames, shown, rendered, why[WHY_COUNT], late, not_ready, cut, wide_native;
    _Atomic uint32_t primitives, blended, moved, alone, joined, jumped, held, unnamed, period;
} s_stats;
static _Atomic int s_last_why, s_suspended, s_wide_refused;

/* ---- names -------------------------------------------------------------- */
enum { NAMES = 65536 };
/* One entry per word a DMA tag can reach: main RAM and, above it, the packet
 * aperture (mod_memory.h). Untouched pages of it cost nothing. */
enum { NAME_WORDS = (PSX_MOD_GPU_DMA_APERTURE_BASE + PSX_MOD_GPU_DMA_APERTURE_SIZE) / 4u };
typedef struct Name {
    uint64_t owner;
    uint32_t id, first, flags, flip;
    uint32_t used;                  /* the picture whose list used it, 0 = none yet */
    int32_t dx, dy, dz;
    uint8_t moved;
} Name;
static Name *s_names;
static uint32_t *s_name_map, s_name_next = 1;
static uint32_t s_flips;

static int smooth_wanted(void) { return s_mode != PSX_SMOOTH_MOTION_OFF && s_supported; }

static void name_range(uint32_t first, uint32_t end, Name name) {
    s_supported = 1;
    if (s_mode == PSX_SMOOTH_MOTION_OFF) return;
    first &= 0x1FFFFFFCu;
    end = ((end - 1u) & 0x1FFFFFFFu) + 1u;
    if (first >= end || (end > psx_ram_live_bytes() &&
                         !psx_mod_gpu_dma_memory_contains(first, end - first))) return;
    if (!s_name_map) s_name_map = (uint32_t *)calloc(NAME_WORDS, sizeof *s_name_map);
    if (!s_names) s_names = (Name *)calloc(NAMES, sizeof *s_names);
    if (!s_name_map || !s_names) return;
    name.id = s_name_next++;
    if (!s_name_next) s_name_next = 1;
    name.first = first;
    name.flip = s_flips;
    s_names[name.id % NAMES] = name;
    for (uint32_t w = first / 4u; w < (end + 3u) / 4u; ++w) s_name_map[w] = name.id;
}
void psx_mod_draw_owner_range(uint32_t first, uint32_t end, uint64_t owner, uint32_t flags) {
    Name n = { 0 };
    n.owner = owner; n.flags = flags;
    name_range(first, end, n);
}
void psx_mod_draw_owner_moved_far(uint32_t first, uint32_t end, int32_t dx, int32_t dy, int32_t dz) {
    Name n = { 0 };
    n.moved = 1; n.dx = dx; n.dy = dy; n.dz = dz;
    name_range(first, end, n);
}
void psx_mod_draw_owner_moved(uint32_t first, uint32_t end, int32_t dx, int32_t dy) {
    psx_mod_draw_owner_moved_far(first, end, dx, dy, 0);
}

/* A name is for the lists of one picture, the first that uses it: this one or,
 * for a list built before the flip and drawn after it, the next. The same
 * memory in a later list is something else until it is named again. */
static const Name *name_of(uint32_t address, uint32_t picture) {
    if (address == UINT32_MAX || !s_name_map || !s_names) return NULL;
    const uint32_t w = (address & 0x1FFFFFFFu) / 4u;
    if (w >= NAME_WORDS || !s_name_map[w]) return NULL;
    Name *n = &s_names[s_name_map[w] % NAMES];
    if (n->id != s_name_map[w] || s_flips - n->flip > 1u) return NULL;
    if (!n->used) n->used = picture;
    return n->used == picture ? n : NULL;
}

/* ---- recording ---------------------------------------------------------- */
static struct {
    Frame *frame;                   /* being drawn, NULL when not recording */
    Frame *sent;                    /* already handed over, not shown yet */
    Frame *last;                    /* the last one handed over */
    int ended;                      /* why this frame is not recorded */
    Rect shown, target;
    int have_shown, have_target, cut_next;
    int list_open;
    uint32_t lists, last_lists, vblanks, flip_vblank, period, flags;
    /* the current command */
    uint32_t address;
    uint8_t opcode, stretch, named, name_flags, moved;
    float move[3];
    uint64_t owner;
    uint32_t sub;
    int open;                       /* its Command exists */
    uint64_t sampled[VRAM_H / 16];  /* 16x16 cells read by this epoch's draws */
    /* The native renderer's depth buffer (depth_before_tri, flush_tex_batch). */
    GlPgxpDepthRules rules;
    int depth_kept, run_open, run_length;
    uint32_t run, clear, area_changes;
    float last_z;
    struct { int textured, mask, stretch; uint32_t window, breaks; } key;
} R;

static int overlap(const Rect *a, const Rect *b) {
    return a->w > 0 && a->h > 0 && b->w > 0 && b->h > 0 && a->x < b->x + b->w &&
           b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
}
static int contains(const Rect *a, const Rect *b) {
    return a->x <= b->x && a->y <= b->y && a->x + a->w >= b->x + b->w && a->y + a->h >= b->y + b->h;
}
static Rect common(const Rect *a, const Rect *b) {
    const int x0 = a->x > b->x ? a->x : b->x, y0 = a->y > b->y ? a->y : b->y;
    const int x1 = a->x + a->w < b->x + b->w ? a->x + a->w : b->x + b->w;
    const int y1 = a->y + a->h < b->y + b->h ? a->y + a->h : b->y + b->h;
    const Rect r = { x0, y0, x1 - x0, y1 - y0 };
    return r;
}
static Rect rect_of(int x0, int y0, int x1, int y1) {   /* inclusive corners */
    const Rect r = { x0, y0, x1 - x0 + 1, y1 - y0 + 1 };
    return r;
}

static void frame_free(Frame *f) { atomic_store(&f->state, FRAME_FREE); }

static void count_why(int why) {
    atomic_fetch_add(&s_stats.why[why], 1);
    atomic_store(&s_last_why, why);
}

/* Give up on the frame being recorded. Its earlier snapshots may still be in
 * the renderer's queue, so only an ordered callback may reuse it then. */
static void frame_drop(int why) {
    Frame *f = R.frame;
    R.ended = why;
    R.frame = NULL;
    if (!f) return;
    count_why(why);
    if (f->epoch || f->sides_sent) atomic_store(&f->state, FRAME_ORPHAN);
    else frame_free(f);
}

static void frame_release_versions(Frame *f) {
    for (unsigned i = 0; i < EPOCHS; ++i)
        if (f->version[i]) { psx_presentation_gpu_release(f->version[i]); f->version[i] = 0; }
    for (unsigned i = 0; i < SIDES; ++i)
        if (f->side[i].version) { psx_presentation_gpu_release(f->side[i].version); f->side[i].version = 0; }
}
static void orphan_ready(void *user, uint64_t version) {
    Frame *f = (Frame *)user;
    if (version) psx_presentation_gpu_release(version);
    frame_release_versions(f);
    frame_free(f);
}
static void collect_orphans(void) {
    for (unsigned i = 0; i < FRAMES; ++i)
        if (atomic_load(&s_frames[i].state) == FRAME_ORPHAN) {
            atomic_store(&s_frames[i].state, FRAME_SENT);
            if (!psx_presentation_gpu_snapshot_async(orphan_ready, &s_frames[i])) {
                atomic_store(&s_frames[i].state, FRAME_ORPHAN);
                return;
            }
        }
}

static void version_ready(void *user, uint64_t version) { *(uint64_t *)user = version; }

/* Freeze VRAM as this frame's draws so far have read it, before it changes. */
static int epoch_close(void) {
    Frame *f = R.frame;
    if (f->epoch + 1 >= EPOCHS) { frame_drop(WHY_UPLOADS); return 0; }
    if (!psx_presentation_gpu_snapshot_async(version_ready, &f->version[f->epoch])) {
        frame_drop(WHY_BUSY);
        return 0;
    }
    ++f->epoch;
    memset(R.sampled, 0, sizeof R.sampled);
    R.run_open = 0;                 /* a snapshot draws what is queued */
    return 1;
}

static void *grow(void *p, uint32_t *room, uint32_t need, size_t size) {
    if (need <= *room) return p;
    uint32_t n = *room ? *room * 2u : 1024u;
    while (n < need) n *= 2u;
    void *q = realloc(p, n * size);
    if (q) *room = n;
    return q;
}

static uint32_t material_index(const PsxPresentationMaterial *m) {
    Frame *f = R.frame;
    if (f->material_count) {
        const Material *last = &f->materials[f->material_count - 1];
        if (last->epoch == f->epoch && !memcmp(&last->m, m, sizeof *m)) return f->material_count - 1;
    }
    Material *p = (Material *)grow(f->materials, &f->material_room, f->material_count + 1, sizeof *p);
    if (!p) { frame_drop(WHY_ROOM); return 0; }
    f->materials = p;
    p[f->material_count].m = *m;
    p[f->material_count].epoch = f->epoch;
    return f->material_count++;
}

/* The command a draw belongs to; commands that draw nothing have none. */
static int command_open(void) {
    Frame *f = R.frame;
    if (R.open) return 1;
    Command *p = (Command *)grow(f->commands, &f->command_room, f->command_count + 1, sizeof *p);
    if (!p) { frame_drop(WHY_ROOM); return 0; }
    f->commands = p;
    Command *c = &p[f->command_count++];
    memset(c, 0, sizeof *c);
    c->owner = R.owner; c->sub = R.sub; c->first = f->draw_count;
    c->kind = R.opcode >> 2;        /* without the blend and raw-texture bits */
    c->named = R.named; c->flags = R.name_flags;
    c->moved = R.moved; c->move[0] = R.move[0]; c->move[1] = R.move[1]; c->move[2] = R.move[2];
    R.open = 1;
    return 1;
}

static void draw_push(const Draw *d, const PsxPresentationMaterial *m) {
    Frame *f = R.frame;
    if (!f || !command_open()) return;
    if (f->draw_count >= MAX_DRAWS) { frame_drop(WHY_ROOM); return; }
    const uint32_t material = material_index(m);
    if (!R.frame) return;
    Draw *p = (Draw *)grow(f->draws, &f->draw_room, f->draw_count + 1, sizeof *p);
    if (!p) { frame_drop(WHY_ROOM); return; }
    f->draws = p;
    p[f->draw_count] = *d;
    p[f->draw_count].material = material;
    ++f->draw_count;
    ++f->commands[f->command_count - 1].draws;
}

static void quad_push(int x, int y, int w, int h, const int uv[4], uint32_t color, Draw base,
                      const PsxPresentationMaterial *m) {
    const float x0 = (float)x, x1 = (float)(x + w), y0 = (float)y, y1 = (float)(y + h);
    const float u0 = uv ? (float)uv[0] : 0, v0 = uv ? (float)uv[1] : 0;
    const float u1 = uv ? (float)uv[2] : 0, v1 = uv ? (float)uv[3] : 0;
    /* A four-cornered polygon that happens to be a rectangle (as_rect in gpu.c) is
     * split as a slanted one is: it can be one in the next picture. */
    if (R.opcode >= 0x20 && R.opcode < 0x40) {
        const int16_t px[4] = { (int16_t)x, (int16_t)(x + w), (int16_t)x, (int16_t)(x + w) };
        const int16_t py[4] = { (int16_t)y, (int16_t)y, (int16_t)(y + h), (int16_t)(y + h) };
        static const uint8_t of[2][3] = { { 0, 1, 2 }, { 2, 1, 3 } };
        base.shape = SHAPE_TRI;
        base.polygon = base.upright = 1;
        for (int i = 0; i < 2; ++i) {
            for (int j = 0; j < 3; ++j) {
                const int k = of[i][j];
                base.px[j] = px[k]; base.py[j] = py[k];
                base.x[j] = k & 1 ? x1 : x0; base.y[j] = k & 2 ? y1 : y0;
                base.u[j] = k & 1 ? u1 : u0; base.v[j] = k & 2 ? v1 : v0;
                base.color[j] = color;
            }
            draw_push(&base, m);
        }
        return;
    }
    /* The native renderer's corner order (gpu_flat_rect, gpu_textured_rect). */
    const float xs[2][3] = { { x0, x1, x0 }, { x1, x0, x1 } }, ys[2][3] = { { y0, y0, y1 }, { y0, y1, y1 } };
    const float us[2][3] = { { u0, u1, u0 }, { u1, u0, u1 } }, vs[2][3] = { { v0, v0, v1 }, { v0, v1, v1 } };
    base.shape = SHAPE_TRI;
    for (int j = 0; j < 3; ++j) base.color[j] = color;
    for (int i = 0; i < 2; ++i) {
        memcpy(base.x, xs[i], sizeof base.x); memcpy(base.y, ys[i], sizeof base.y);
        memcpy(base.u, us[i], sizeof base.u); memcpy(base.v, vs[i], sizeof base.v);
        draw_push(&base, m);
    }
}

static void clip_set(PsxPresentationMaterial *m, int x0, int y0, int x1, int y1) {
    m->clip[0] = (int16_t)(x0 < 0 ? 0 : x0 >= MAX_W ? MAX_W - 1 : x0);
    m->clip[1] = (int16_t)(y0 < 0 ? 0 : y0 >= VRAM_H ? VRAM_H - 1 : y0);
    m->clip[2] = (int16_t)(x1 >= MAX_W ? MAX_W - 1 : x1 < -1 ? -1 : x1);
    m->clip[3] = (int16_t)(y1 >= VRAM_H ? VRAM_H - 1 : y1 < -1 ? -1 : y1);
}

/* Draw a rectangle of VRAM as it is now: a picture the CPU or a copy put into
 * the frame, or what was there when the frame does not clear it first. */
static void image_push(Rect r) {
    Frame *f = R.frame;
    const Rect all = { 0, 0, VRAM_W, VRAM_H };
    if (!f || !contains(&all, &r)) { frame_drop(WHY_UPLOADS); return; }
    f->wide = -1;                   /* its wide columns are not in VRAM */
    R.open = 0;
    R.named = R.name_flags = 0; R.owner = 0; R.sub = 0; R.opcode = 0x80;
    Draw d;
    memset(&d, 0, sizeof d);
    d.where = IN_NATIVE;
    for (int y = r.y; y < r.y + r.h;) {
        const int v = y & 255, h = r.y + r.h - y < 256 - v ? r.y + r.h - y : 256 - v;
        for (int x = r.x; x < r.x + r.w;) {
            const int u = x & 63, w = r.x + r.w - x < 256 - u ? r.x + r.w - x : 256 - u;
            const int uv[4] = { u, v, u + w, v + h };
            int limits[4];
            PsxPresentationMaterial m;
            memset(&m, 0, sizeof m);
            m.flags = PSX_PRESENTATION_TEXTURED | PSX_PRESENTATION_RAW_TEXTURE;
            m.texpage = (uint16_t)((x >> 6) | (y >> 8) << 4 | 2 << 7);
            m.semi = -1;
            clip_set(&m, r.x, r.y, r.x + r.w - 1, r.y + r.h - 1);
            psx_uv_rect_limits(uv[0], uv[1], uv[2], uv[3], limits);
            for (int k = 0; k < 4; ++k) m.uv_limits[k] = (uint16_t)limits[k];
            quad_push(x, y, w, h, uv, 0, d, &m);
            if (!R.frame) return;
            x += w;
        }
        y += h;
    }
    ++f->ops;
    R.open = 0;
    (void)epoch_close();
}

static void sample(int x, int y, int w, int h) {
    for (int cy = y >> 4; cy <= (y + h - 1) >> 4; ++cy)
        for (int cx = x >> 4; cx <= (x + w - 1) >> 4; ++cx)
            R.sampled[cy & 31] |= 1ull << (cx & 63);
}
static int sampled(Rect r) {
    if (r.w <= 0 || r.h <= 0) return 0;
    for (int cy = r.y >> 4; cy <= (r.y + r.h - 1) >> 4; ++cy)
        for (int cx = r.x >> 4; cx <= (r.x + r.w - 1) >> 4; ++cx)
            if (R.sampled[cy & 31] >> (cx & 63) & 1) return 1;
    return 0;
}

/* Something is drawn onto the picture on screen: its list is not all of it now. */
static void shown_change(void) {
    if (R.last && R.last->serial == s_flips) atomic_store(&R.last->late, 1);
}
/* Where a draw or fill over r goes: 1 into the frame being recorded (for a
 * draw, r is its clip and touched what it can reach of it). Other
 * VRAM is texture memory: keep what earlier draws read from it. */
static int goes_into_frame(const Rect *r, const Rect *touched) {
    const int front = overlap(touched, &R.shown);
    if (front) shown_change();
    if (!R.frame) {
        if (R.sent && (front || overlap(r, &R.target))) atomic_store(&R.sent->late, 1);
        return 0;
    }
    if (front) { frame_drop(WHY_FRONT); return 0; }
    return overlap(r, &R.target);
}
static void texture_change(Rect r) { if (R.frame && sampled(r)) (void)epoch_close(); }

/* The draws' first test: is this primitive part of the frame, and does the
 * frame start with something that covers it? */
static int begin_draw(const GrDrawState *s, Rect bounds, int covers) {
    const Rect area = rect_of(s->area[0], s->area[1], s->area[2], s->area[3]);
    const Rect inside = common(&bounds, &area);
    if (!goes_into_frame(&area, &inside)) { texture_change(inside); return 0; }
    if (!contains(&R.target, &inside)) texture_change(inside);     /* reaches texels too */
    if (!R.frame) return 0;
    if (!R.frame->ops && !(covers && contains(&area, &R.target))) {
        const uint8_t opcode = R.opcode, named = R.named, flags = R.name_flags;
        const uint64_t owner = R.owner;
        const uint32_t sub = R.sub;
        image_push(R.target);
        if (!R.frame) return 0;
        R.opcode = opcode; R.named = named; R.name_flags = flags; R.owner = owner; R.sub = sub;
    }
    ++R.frame->ops;
    return 1;
}

/* Native-wide state of a draw. */
static void wide_state(const GrDrawState *s, Draw *d) {
    Frame *f = R.frame;
    d->where = IN_NATIVE;
    if (!s->wide_target || s->wide_width <= 0 || f->wide < 0) return;
    if (s->wide_base != R.target.x || s->wide_width > MAX_W || gpu_ws_local_split_source_width() ||
        (f->wide > 0 && (f->wide_width != s->wide_width || f->wide_offset != s->wide_offset)) ||
        (g_ws_bd_stretch_on && !g_ws_bd_phase_mode)) {
        f->wide = -1;
        return;
    }
    f->wide = 1; f->wide_width = s->wide_width; f->wide_offset = s->wide_offset;
    f->whole = s->view_enabled;
    d->where |= IN_WIDE;
    d->shift = (int16_t)s->view_shift;
    d->clip0 = (int16_t)s->view_pad_left;
    d->clip1 = (int16_t)(s->wide_width - s->view_pad_right - 1);
    d->stretch = R.stretch;
}

static void material_state(const GrDrawState *s, PsxPresentationMaterial *m) {
    memset(m, 0, sizeof *m);
    m->semi = (int16_t)(s->semi ? s->semi_mode & 3 : -1);
    if (s->mask_set) m->flags |= PSX_PRESENTATION_MASK_SET;
    if (s->mask_check) m->flags |= PSX_PRESENTATION_MASK_CHECK;
    clip_set(m, s->area[0], s->area[1], s->area[2], s->area[3]);
}

/* Texture part of a material; 0 when the draw reads the frame it belongs to. */
static int material_texture(const GrDrawState *s, PsxPresentationMaterial *m, uint16_t clut_x,
                            uint16_t clut_y, uint16_t texpage, int raw, int rect, const int limits[4]) {
    int depth = texpage >> 7 & 3;
    if (depth > 2) { depth = 2; texpage = (uint16_t)((texpage & ~0x180u) | 0x100u); }
    m->flags |= PSX_PRESENTATION_TEXTURED | (raw ? PSX_PRESENTATION_RAW_TEXTURE : 0) |
                (s->dither && !raw && !rect ? PSX_PRESENTATION_DITHER : 0);
    m->texture_window = s->texture_window & 0xFFFFFu;
    m->texpage = texpage;
    m->clut_x = clut_x & (VRAM_W - 1); m->clut_y = clut_y & (VRAM_H - 1);
    for (int k = 0; k < 4; ++k) m->uv_limits[k] = (uint16_t)limits[k];
    const int filter = gr_texture_filter(), world = !rect && (s->precise || s->perspective);
    m->filter = (uint8_t)((filter == 2 && !world ? 0 : filter & 3) | (world ? PSX_PRESENTATION_FILTER_LOD : 0));

    const int whole = (s->texture_window & 0x3FFu) != 0;
    const int u0 = whole ? 0 : limits[0], u1 = whole ? 255 : limits[2];
    const int v0 = whole ? 0 : limits[1], v1 = whole ? 255 : limits[3];
    const int px = (texpage & 15) * 64, py = (texpage >> 4 & 1) * 256, down = 2 - depth;
    const Rect texels = { px + (u0 >> down), py + v0, (u1 >> down) - (u0 >> down) + 1, v1 - v0 + 1 };
    const Rect clut = { m->clut_x, m->clut_y, depth == 0 ? 16 : depth == 1 ? 256 : 0, 1 };
    if (overlap(&texels, &R.target) || overlap(&clut, &R.target)) return 0;
    sample(texels.x, texels.y, texels.w, texels.h);
    if (clut.w) sample(clut.x, clut.y, clut.w, 1);
    return 1;
}

/* `past`: pixels beyond the last corner. A polygon at whole pixels does not draw
 * its right and bottom edge (-1), one at an exact place may touch one more. */
static Rect bounds_of(const int *x, const int *y, int n, int past) {
    int x0 = x[0], x1 = x[0], y0 = y[0], y1 = y[0];
    for (int i = 1; i < n; ++i) {
        if (x[i] < x0) x0 = x[i];
        if (x[i] > x1) x1 = x[i];
        if (y[i] < y0) y0 = y[i];
        if (y[i] > y1) y1 = y[i];
    }
    return rect_of(x0, y0, x1 + past, y1 + past);
}

/* Whether the depth buffer tests this triangle, what it has been cleared of,
 * and which run of triangles it joins: the native renderer draws its queued
 * triangles together, and those do not hide each other. */
static void depth_state(const GrDrawState *s, int textured, Draw *d) {
    const GlPgxpDepthRules *r = &R.rules;
    d->depth = s->precise && s->depth;
    if (d->depth) memcpy(d->z, s->z, sizeof d->z);
    if (s->tap_only) {      /* not in the native renderer's runs: it joins the open one */
        if (!r->on || s->semi || !d->depth || fminf(d->z[0], fminf(d->z[1], d->z[2])) < r->near_sz) return;
        if (!R.run_open) ++R.run;
        d->depth_test = 1;
        d->run = R.run; d->clear = R.clear;
        return;
    }
    if (!r->on || s->semi || !d->depth || fminf(d->z[0], fminf(d->z[1], d->z[2])) < r->near_sz) {
        R.run_open = 0;
        return;
    }
    const float z = (d->z[0] + d->z[1] + d->z[2]) * (1.0f / 3.0f);
    if (s->area_changes != R.area_changes || (r->threshold > 0 && z - R.last_z >= r->threshold)) R.depth_kept = 0;
    R.area_changes = s->area_changes;
    R.last_z = z;
    if (!R.depth_kept) { ++R.clear; R.run_open = 0; }
    R.depth_kept = 1;
    const uint32_t window = r->window_batching && !s->mask_check ? 0 : s->texture_window;
    if (!R.run_open || R.run_length >= r->run || R.key.textured != textured || R.key.mask != s->mask_set ||
        R.key.stretch != R.stretch || R.key.breaks != s->breaks || (textured && R.key.window != window)) {
        ++R.run;
        R.run_length = 0;
    }
    R.run_open = 1;
    ++R.run_length;
    R.key.textured = textured; R.key.mask = s->mask_set; R.key.stretch = R.stretch;
    R.key.window = window; R.key.breaks = s->breaks;
    d->depth_test = 1;
    d->run = R.run; d->clear = R.clear;
}

/* Which replacement the pack has for this draw. */
static uint32_t replacement_tag(const GrDrawState *s, const PsxPresentationMaterial *m, const int limits[4]) {
    return s->tap_only ? psx_presentation_gpu_tag_texture(m->texpage, m->clut_x, m->clut_y, limits, s->semi)
                       : psx_presentation_gpu_tag_draw();
}

static void tap_triangle(const GrDrawState *s, const int x[3], const int y[3], const int *u, const int *v,
                         const uint32_t c[3], int gouraud, uint16_t clut_x, uint16_t clut_y,
                         uint16_t texpage, int raw) {
    Draw d;
    PsxPresentationMaterial m;
    memset(&d, 0, sizeof d);
    const int recorded = begin_draw(s, bounds_of(x, y, 3, s->precise ? 1 : -1), 0);
    depth_state(s, u != NULL, &d);
    if (!recorded) return;
    wide_state(s, &d);
    material_state(s, &m);
    d.precise = s->precise != 0;
    d.polygon = 1;
    for (int i = 0; i < 3; ++i) {
        d.px[i] = (int16_t)x[i]; d.py[i] = (int16_t)y[i];
        d.x[i] = s->precise ? (float)s->precise_xy[i * 2] / 65536.0f : (float)x[i];
        d.y[i] = s->precise ? (float)s->precise_xy[i * 2 + 1] / 65536.0f : (float)y[i];
        d.color[i] = c[i];
    }
    if (u) {
        int mu[3] = { u[0], u[1], u[2] }, mv[3] = { v[0], v[1], v[2] }, limits[4];
        d.perspective = s->perspective && s->q[0] > 0 && s->q[1] > 0 && s->q[2] > 0;
        psx_uv_tri_center_sample(x, y, mu, mv, d.perspective, limits);
        const int ends = psx_uv_tri_open_ends(x, y, u, v, d.perspective, limits);
        for (int i = 0; i < 3; ++i) {
            d.u[i] = (float)mu[i]; d.v[i] = (float)mv[i];
            d.q[i] = d.perspective ? s->q[i] : 0;
        }
        if (!material_texture(s, &m, clut_x, clut_y, texpage, raw, 0, limits)) {
            if (!s->tap_only) frame_drop(WHY_FEEDBACK);
            return;
        }
        d.replacement = replacement_tag(s, &m, limits);
        m.filter |= (uint8_t)(ends * PSX_PRESENTATION_FILTER_END_U);
    } else if (gouraud && s->dither) m.flags |= PSX_PRESENTATION_DITHER;
    draw_push(&d, &m);
}

static void tap_rect(const GrDrawState *s, int x, int y, int w, int h, const int *uv, uint32_t c,
                     uint16_t clut_x, uint16_t clut_y, uint16_t texpage) {
    if (w <= 0 || h <= 0) return;
    const Rect r = { x, y, w, h };
    if (!s->tap_only) R.run_open = 0;
    if (!begin_draw(s, r, !uv && !s->semi && !s->mask_check && contains(&r, &R.target))) return;
    Draw d;
    PsxPresentationMaterial m;
    memset(&d, 0, sizeof d);
    wide_state(s, &d);
    material_state(s, &m);
    if (uv) {
        int limits[4], u0 = uv[0], v0 = uv[1], u1 = uv[2], v1 = uv[3];
        psx_uv_rect_limits(u0, v0, u1, v1, limits);
        psx_uv_rect_mirror_offset(&u0, &v0, &u1, &v1);
        const int shifted[4] = { u0, v0, u1, v1 };
        if (!material_texture(s, &m, clut_x, clut_y, texpage, s->mod_raw, 1, limits)) {
            if (!s->tap_only) frame_drop(WHY_FEEDBACK);
            return;
        }
        d.replacement = replacement_tag(s, &m, limits);
        quad_push(x, y, w, h, shifted, c, d, &m);
        return;
    }
    if ((d.where & IN_WIDE) && psx_presentation_wide_flat_cover(x, w, s->wide_base,
                                   s->wide_width - 2 * s->wide_offset)) {
        /* A full-screen filter covers the whole wide picture (gpu_flat_rect). */
        Draw wide = d;
        d.where = IN_NATIVE;
        wide.where = IN_WIDE; wide.wide_space = 1; wide.stretch = 0; wide.shift = 0;
        wide.clip0 = 0; wide.clip1 = (int16_t)(s->wide_width - 1);
        quad_push(0, y, s->wide_width, h, NULL, c, wide, &m);
        if (!R.frame) return;
    }
    quad_push(x, y, w, h, NULL, c, d, &m);
}

static void tap_line(const GrDrawState *s, int x0, int y0, uint32_t c0, int x1, int y1, uint32_t c1,
                     int gouraud) {
    const int x[2] = { x0, x1 }, y[2] = { y0, y1 };
    if (!s->tap_only) R.run_open = 0;
    if (!begin_draw(s, bounds_of(x, y, 2, 1), 0)) return;
    Draw d;
    PsxPresentationMaterial m;
    memset(&d, 0, sizeof d);
    wide_state(s, &d);
    material_state(s, &m);
    if (gouraud && s->dither) m.flags |= PSX_PRESENTATION_DITHER;
    d.shape = SHAPE_LINE;
    d.stretch = 0;
    d.x[0] = (float)x0; d.y[0] = (float)y0; d.color[0] = c0;
    d.x[1] = (float)x1; d.y[1] = (float)y1; d.color[1] = c1;
    draw_push(&d, &m);
}

static void clear_push(Rect r, uint16_t color, int where) {
    Draw d;
    PsxPresentationMaterial m;
    memset(&d, 0, sizeof d);
    memset(&m, 0, sizeof m);
    m.semi = -1;
    clip_set(&m, r.x, r.y, r.x + r.w - 1, r.y + r.h - 1);
    d.where = (uint8_t)where; d.fill = 1;
    d.wide_space = where == IN_WIDE;
    d.clip0 = m.clip[0]; d.clip1 = m.clip[2];
    quad_push(r.x, r.y, r.w, r.h, NULL, color, d, &m);
}

static void tap_fill(const GrDrawState *s, int x, int y, int w, int h, uint16_t color) {
    (void)s;
    const Rect r = { x, y, w, h };
    R.run_open = R.depth_kept = 0;
    if (w <= 0 || h <= 0) return;
    const int into = goes_into_frame(&r, &r);
    texture_change(r);
    if (!into || !R.frame) return;
    if (!R.frame->ops && !contains(&r, &R.target)) {
        image_push(R.target);
        if (!R.frame) return;
        R.opcode = 0x02;
    }
    ++R.frame->ops;
    clear_push(r, color, IN_NATIVE);
}

static void tap_wide_clear(const GrDrawState *s, int base_x, int y, int h, uint16_t color, int sides) {
    Frame *f = R.frame;
    const Rect rows = { R.target.x, y, R.target.w, h };
    if (!f || !R.have_target || base_x != R.target.x || !overlap(&rows, &R.target) || f->wide < 0) return;
    const int w = s->wide_width, margin = s->wide_offset;
    if (w <= 0 || w > MAX_W) return;
    if (f->wide > 0 && (f->wide_width != w || f->wide_offset != margin)) { f->wide = -1; return; }
    f->wide = 1; f->wide_width = w; f->wide_offset = margin;
    const Rect full = { 0, y, w, h }, left = { 0, y, margin, h }, right = { w - margin, y, margin, h };
    if (sides & 4) clear_push(full, color, IN_WIDE);
    if (R.frame && (sides & 1) && margin > 0) clear_push(left, color, IN_WIDE);
    if (R.frame && (sides & 2) && margin > 0) clear_push(right, color, IN_WIDE);
}

static void vram_piece(Rect r, int after) {
    if (!after) { texture_change(r); return; }
    if (goes_into_frame(&r, &r)) image_push(R.frame->ops ? common(&r, &R.target) : R.target);
}
/* What passes the right or bottom edge goes on at the other side. */
static void tap_vram(int x, int y, int w, int h, int after) {
    if (w <= 0 || h <= 0) return;
    R.run_open = 0;
    x &= VRAM_W - 1; y &= VRAM_H - 1;
    if (w > VRAM_W) w = VRAM_W;
    if (h > VRAM_H) h = VRAM_H;
    const int w0 = x + w > VRAM_W ? VRAM_W - x : w, h0 = y + h > VRAM_H ? VRAM_H - y : h;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            const Rect r = { i ? 0 : x, j ? 0 : y, i ? w - w0 : w0, j ? h - h0 : h0 };
            if (r.w > 0 && r.h > 0) vram_piece(r, after);
        }
}

static void tap_unsupported(void) { frame_drop(WHY_UNSUPPORTED); }

/* The rect before this was recorded as any other; here it goes on into a margin
 * from the surface of the picture it copies (glb_wide_feedback_rect). */
static void tap_wide_feedback(const GrDrawState *s, int src_base, const WsFeedbackCopy *copy,
                              uint32_t c, int raw, int semi) {
    Frame *f = R.frame;
    WsFeedbackCopy at = *copy;
    if (!f || !f->ops || at.w <= 0 || at.h <= 0 || !s->wide_target || s->wide_base != R.target.x) return;
    if (at.from < 0) at.from = 0;
    if (at.to > VRAM_H) at.to = VRAM_H;
    const int place = s->wide_offset + s->view_shift;
    const int kept = src_base < 0;
    at.dst_x += place - R.target.x;
    if (!kept) at.src_x += place - src_base;
    if (!ws_feedback_rect_cut(&at.src_x, &at.dst_x, &at.w, s->wide_width) ||
        !ws_feedback_seen(&at, R.target.y, R.target.y + R.target.h)) return;
    const Rect now = { at.src_x, at.from, at.w, at.to - at.from };
    /* Buffers one above the other have one surface: only the rows tell. */
    const Rect source = { src_base, now.y, 1, now.h };
    if (!kept && (!R.have_shown || src_base != R.shown.x || !overlap(&source, &R.shown) || overlap(&source, &R.target))) { tap_unsupported(); return; }
    Draw d;
    PsxPresentationMaterial m;
    memset(&d, 0, sizeof d);
    wide_state(s, &d);
    if (!(d.where & IN_WIDE)) return;
    material_state(s, &m);
    m.flags = PSX_PRESENTATION_WIDE_SOURCE | (raw ? PSX_PRESENTATION_RAW_TEXTURE : 0);
    m.semi = (int16_t)semi;
    int side = 2 * now.x + now.w > s->wide_width;
    if (kept) for (side = SIDES_SHOWN; side < SIDES && f->side[side].r.w && f->side[side].base != src_base; ++side) {}
    if (side == SIDES) { tap_unsupported(); return; }
    f->side[side].base = src_base;
    Rect *all = &f->side[side].r;
    if (!all->w) *all = now;
    else {
        const int x0 = now.x < all->x ? now.x : all->x, y0 = now.y < all->y ? now.y : all->y;
        const int x1 = now.x + now.w > all->x + all->w ? now.x + now.w : all->x + all->w;
        const int y1 = now.y + now.h > all->y + all->h ? now.y + now.h : all->y + all->h;
        *all = (Rect){ x0, y0, x1 - x0, y1 - y0 };
    }
    d.shape = SHAPE_SIDE;
    d.where = IN_WIDE; d.wide_space = 1; d.shift = 0; d.stretch = 0;
    d.side = (uint8_t)side;
    for (int i = 0; i < 2; ++i) {
        d.x[i] = (float)(at.dst_x + i * at.w); d.y[i] = (float)(at.dst_y + i * at.h);
        d.u[i] = (float)(at.src_x + i * at.w); d.v[i] = (float)(at.src_y + i * at.src_h);
        d.color[i] = c;
    }
    d.u[2] = (float)at.from; d.v[2] = (float)at.to;
    draw_push(&d, &m);
}

/* What this picture has read of a kept margin is copied when it is handed over. */
static void tap_wide_keep(int src_base) {
    for (int i = SIDES_SHOWN; R.frame && i < SIDES; ++i)
        if (R.frame->side[i].r.w && R.frame->side[i].base == src_base) tap_unsupported();
}

static void tap_command(uint32_t address, uint8_t opcode) {
    const Name *n = name_of(address, s_flips + 1u);     /* a list not recorded uses it too */
    if (!R.frame) return;
    R.address = address; R.opcode = opcode; R.open = 0;
    R.named = n != NULL;
    R.owner = n ? n->owner : 0;
    R.name_flags = n ? (uint8_t)n->flags : 0;
    R.moved = n ? n->moved : 0;
    R.move[0] = n ? (float)n->dx / 65536.0f : 0;
    R.move[1] = n ? (float)n->dy / 65536.0f : 0;
    R.move[2] = n ? (float)n->dz / 65536.0f : 0;
    R.sub = n ? ((address & 0x1FFFFFFFu) - n->first) / 4u : 0;
    /* As bd_prim_gate, asked while the command is the current one. */
    R.stretch = 0;
    if (gr_draw_state()->wide_target && g_ws_bd_stretch_on && opcode >= 0x20 && opcode < 0x80 &&
        !(opcode >= 0x40 && opcode < 0x60))
        R.stretch = (uint8_t)(!(opcode & 4) && gpu_ws_nw_flat_backdrop_enabled() ? 1
                                                                 : psx_ws_prim_in_backdrop());
}

/* A draw beside the picture. The picture on the way back can show it when it
 * is named, moves, and is no further away than it may have come. */
static int tap_beside(int distance) {
    const GrDrawState *s = gr_draw_state();
    const Rect area = rect_of(s->area[0], s->area[1], s->area[2], s->area[3]);
    if (!R.frame || !R.frame->ops || !R.named || (R.name_flags & (PSX_MOD_DRAW_CUT | PSX_MOD_DRAW_HOLD)) ||
        distance > (int)s_max_move || !overlap(&area, &R.target)) return 0;
    gr_set_tap_only(1);
    return 1;
}
static void tap_beside_end(void) { gr_set_tap_only(0); }
static void tap_list(int begin) {
    R.list_open = begin;
    if (!begin) ++R.lists;
}

/* ---- handing frames over ------------------------------------------------ */
static void frame_ready(void *user, uint64_t version);

static void frame_send(uint32_t shown) {
    Frame *f = R.frame;
    if (!f->command_count) { frame_drop(WHY_EMPTY); return; }
    f->shown = shown;
    f->period = R.period;
    f->accurate = (R.flags & PSX_DRAW_LIST_ACCURATE) != 0;
    f->generation = atomic_load(&s_generation);
    gl_renderer_post_picture(f->region.x, f->region.y, f->region.w, f->region.h, &f->post);
    f->whole = f->whole || gpu_ws_background_requires_full_composite();
    /* Nobody has drawn onto the picture on screen since the trails read it. */
    for (int i = 0; i < SIDES; ++i) {
        const Rect *r = &f->side[i].r;
        if (!r->w) continue;
        if (!psx_presentation_gpu_snapshot_wide_async(f->side[i].base, r->x, r->y, r->w, r->h, version_ready, &f->side[i].version)) {
            frame_drop(WHY_BUSY);
            return;
        }
        f->sides_sent = 1;
    }
    atomic_store(&f->state, FRAME_SENT);
    if (!psx_presentation_gpu_snapshot_async(frame_ready, f)) {
        atomic_store(&f->state, FRAME_BUILD);
        frame_drop(WHY_BUSY);
        return;
    }
    atomic_fetch_add(&s_stats.frames, 1);
    atomic_store(&s_last_why, WHY_NONE);
    R.sent = R.last = f;
    R.frame = NULL;
    R.ended = WHY_NONE;
    R.run_open = 0;
}

static void frame_begin(void) {
    R.frame = R.sent = NULL;
    R.lists = 0;
    R.ended = WHY_NONE;
    memset(R.sampled, 0, sizeof R.sampled);
    if (!R.have_target) { R.ended = WHY_NO_TARGET; count_why(WHY_NO_TARGET); return; }
    for (unsigned i = 0; i < FRAMES; ++i) {
        Frame *f = &s_frames[i];
        if (atomic_load(&f->state) != FRAME_FREE) continue;
        f->serial = s_flips + 1u;
        f->cut = R.cut_next; f->why = 0; f->region = R.target;
        f->ops = f->wide = f->wide_width = f->wide_offset = f->whole = 0;
        f->draw_count = f->command_count = f->material_count = f->epoch = f->paired = 0;
        memset(f->version, 0, sizeof f->version);
        memset(f->side, 0, sizeof f->side);
        f->sides_sent = 0;
        atomic_store(&f->late, 0);
        atomic_store(&f->state, FRAME_BUILD);
        R.frame = f;
        R.cut_next = 0;
        R.open = 0;
        R.named = R.name_flags = 0;
        return;
    }
    R.ended = WHY_BUSY;
    count_why(WHY_BUSY);
}

static void tap_flip(int x, int y, int width, int height) {
    const Rect now = { x, y, width, height };
    ++s_flips;
    R.period = R.vblanks - R.flip_vblank;
    R.flip_vblank = R.vblanks;
    if (R.frame) {
        if (x != R.target.x || y != R.target.y) frame_drop(WHY_BUFFER);
        else if (!R.frame->ops) frame_drop(WHY_EMPTY);
        else frame_send(s_flips);
    } else if (R.sent && atomic_load(&R.sent->late)) atomic_fetch_add(&s_stats.late, 1);
    R.last_lists = R.lists;
    R.have_target = R.have_shown && !overlap(&now, &R.shown);
    R.target = R.shown;
    R.target.w = width; R.target.h = height;
    if (R.target.x + width > VRAM_W || R.target.y + height > VRAM_H) R.have_target = 0;
    R.shown = now;
    R.have_shown = width > 0 && height > 0;
    frame_begin();
}

static const GrDrawTap s_draw_tap = {
    tap_triangle, tap_rect, tap_line, tap_fill, tap_wide_clear, tap_vram, tap_unsupported,
    tap_wide_feedback, tap_wide_keep
};
static const GpuCommandTap s_command_tap = { tap_command, tap_list, tap_flip, tap_unsupported,
                                             tap_beside, tap_beside_end };

/* ---- pictures (GL owner) ------------------------------------------------ */
static struct {
    Frame *older, *shown, *next;
    int current;                    /* the last present is of the shown frame */
    uint32_t repeats;               /* VBlanks since the shown frame's first */
    int x, y, w, h, wide;           /* the last present's rectangle */
    double reached;                 /* the furthest place drawn on the way ... */
    uint32_t toward;                /* ... to this frame */
    PsxPresentationTriangle *triangles;
    PsxPresentationMaterial *materials;
    uint32_t triangle_room, material_room;
    uint32_t *hash, hash_room;
    struct Corner *corners;
    uint32_t corner_room;
} G;
static _Atomic int s_hold_mode;
static _Atomic uint32_t s_move_limit = 48;

static void frame_done(Frame *f) {
    if (!f) return;
    frame_release_versions(f);
    frame_free(f);
}
static void forget_all(void) {
    frame_done(G.older); frame_done(G.shown); frame_done(G.next);
    G.older = G.shown = G.next = NULL;
}
static void show_frame(Frame *f) {
    G.current = 0;
    frame_done(G.older);
    G.older = NULL;
    if (G.shown && f->serial == G.shown->serial + 1u) G.older = G.shown;
    else frame_done(G.shown);
    G.shown = f;
    if (G.next == f) G.next = NULL;
}
/* The HD replacement of each draw is the one its native draw used: what the
 * residency and the decoder say now may be something else. */
static int find_replacements(Frame *f) {
    f->replacement_count = 0;
    for (uint32_t i = 0; i < f->draw_count; ++i) {
        Draw *d = &f->draws[i];
        PsxPresentationReplacement used;
        if (!d->replacement) continue;
        if (!psx_presentation_gpu_tagged_replacement(d->replacement, &used)) return 0;
        d->replacement = 0;
        if (!used.alpha_mode) continue;
        if (!f->replacement_count || memcmp(&f->replacements[f->replacement_count - 1u], &used, sizeof used)) {
            PsxPresentationReplacement *p = (PsxPresentationReplacement *)grow(f->replacements, &f->replacement_room,
                                                                               f->replacement_count + 1u, sizeof *p);
            if (!p) return 0;
            f->replacements = p;
            p[f->replacement_count++] = used;
        }
        d->replacement = f->replacement_count;
    }
    return 1;
}
static void frame_ready(void *user, uint64_t version) {
    Frame *f = (Frame *)user;
    f->version[f->epoch] = version;
    int ok = f->generation == atomic_load(&s_generation);
    for (uint32_t i = 0; i <= f->epoch; ++i) ok = ok && f->version[i];
    for (int i = 0; i < SIDES; ++i)
        if (ok && f->side[i].r.w && !f->side[i].version) { count_why(WHY_BUSY); ok = 0; }
    if (ok && !find_replacements(f)) { count_why(WHY_TEXTURES); ok = 0; }
    if (!ok) { frame_done(f); return; }
    /* It was sent while frame f->shown was on screen. */
    if (G.next && G.next->serial <= f->shown) show_frame(G.next);
    if (G.next) { frame_done(G.next); G.next = NULL; }
    if (f->serial <= f->shown) show_frame(f);
    else G.next = f;
}

enum { MATCH_MOVED = -1 };          /* Command.match: by its own movement */
static uint32_t hash_of(const Command *c) {
    uint64_t h = c->owner * 0x9E3779B97F4A7C15ull;
    h ^= (uint64_t)c->sub << 16 | c->kind;
    h *= 0xD6E8FEB86659FD93ull;
    return (uint32_t)(h >> 32);
}
static int same_command(const Command *a, const Command *b) {
    return a->owner == b->owner && a->sub == b->sub && a->kind == b->kind;
}

/* A primitive's place in its picture, whichever buffer it was drawn into. */
static float place_x(const Frame *f, const Draw *d, int i) {
    return d->x[i] - (d->wide_space ? 0.0f : (float)f->region.x) + (float)d->shift;
}
static float place_y(const Frame *f, const Draw *d, int i) { return d->y[i] - (float)f->region.y; }

/* ---- corners ------------------------------------------------------------ *
 * Polygons that share an edge in the picture must still share it halfway. By
 * themselves they would not: one that has just come into view has no partner
 * and would stand still, and one whose exact position is known in only one of
 * the two lists comes a fraction of a pixel further than its neighbour. So a
 * corner has one movement for all polygons that meet there. */
typedef struct Corner {
    uint32_t at, from;              /* whole pixels in the newer and older picture */
    float mx, my;
    uint32_t uses;                  /* 0: free entry */
    uint8_t exact;
} Corner;
static uint32_t corner_key(const Frame *f, const Draw *d, int i) {
    const int x = d->px[i] - (d->wide_space ? 0 : f->region.x) + d->shift, y = d->py[i] - f->region.y;
    return (uint32_t)(x & 0xFFFF) << 16 | (uint32_t)(y & 0xFFFF);
}
static uint32_t corner_first(uint32_t at) { return at * 2654435761u >> 7 & (G.corner_room - 1u); }
static void corner_add(uint32_t at, uint32_t from, float mx, float my, int exact) {
    uint32_t i = corner_first(at);
    for (; G.corners[i].uses; i = (i + 1u) & (G.corner_room - 1u)) {
        Corner *c = &G.corners[i];
        if (c->at != at || c->from != from) continue;
        if (exact && !c->exact) { c->mx = mx; c->my = my; c->exact = 1; }
        ++c->uses;
        return;
    }
    G.corners[i] = (Corner){ at, from, mx, my, 1, (uint8_t)exact };
}
/* from: the older place, or NULL for the one most polygons came from. */
static const Corner *corner_find(uint32_t at, const uint32_t *from) {
    const Corner *best = NULL;
    for (uint32_t i = corner_first(at); G.corners[i].uses; i = (i + 1u) & (G.corner_room - 1u)) {
        const Corner *c = &G.corners[i];
        if (c->at == at && (from ? c->from == *from : !best || c->uses > best->uses)) best = c;
    }
    return best;
}

/* A command without a partner that shares an edge with ones that have one goes
 * with them; a corner of its own goes as far as the shared ones on average. */
static int join_neighbours(Frame *b, Command *c) {
    uint32_t seen = 0;
    int shared = 0, edge = 0;
    float mx = 0, my = 0;
    for (uint32_t k = 0; k < c->draws; ++k) {
        const Draw *d = &b->draws[c->first + k];
        if (!d->polygon) return 0;
        for (int j = 0; j < 3; ++j) {
            const uint32_t at = corner_key(b, d, j);
            const Corner *n = corner_find(at, NULL);
            if (!n) continue;
            edge |= shared && at != seen;
            seen = at;
            ++shared; mx += n->mx; my += n->my;
        }
    }
    if (!edge) return 0;
    mx /= (float)shared; my /= (float)shared;
    for (uint32_t k = 0; k < c->draws; ++k) {
        Draw *d = &b->draws[c->first + k];
        for (int j = 0; j < 3; ++j) {
            const uint32_t at = corner_key(b, d, j);
            const Corner *n = corner_find(at, NULL);
            if (!n) { corner_add(at, at, mx, my, 1); n = corner_find(at, NULL); }
            d->mx[j] = n->mx; d->my[j] = n->my; d->whole_move[j] = !n->exact;
        }
        d->moves = 1;
    }
    return 1;
}

static int move_corners(const Frame *a, Frame *b) {
    uint32_t room = 1024;
    while (room < b->draw_count * 6u) room *= 2u;
    if (room > G.corner_room) {
        Corner *p = (Corner *)realloc(G.corners, room * sizeof *p);
        if (!p) return 0;
        G.corners = p; G.corner_room = room;
    }
    memset(G.corners, 0, G.corner_room * sizeof *G.corners);
    for (uint32_t i = 0; i < b->draw_count; ++i) b->draws[i].moves = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (uint32_t i = 0; i < b->command_count; ++i) {
            const Command *c = &b->commands[i];
            if (!c->match || c->match == (uint32_t)MATCH_MOVED) continue;
            const Draw *o = &a->draws[a->commands[c->match - 1u].first];
            for (uint32_t k = 0; k < c->draws; ++k, ++o) {
                Draw *d = &b->draws[c->first + k];
                if (!d->polygon || !o->polygon) continue;
                for (int j = 0; j < 3; ++j) {
                    const uint32_t at = corner_key(b, d, j), from = corner_key(a, o, j);
                    if (!pass) {
                        const int exact = d->precise && o->precise;
                        corner_add(at, from,
                                   exact ? place_x(b, d, j) - place_x(a, o, j) : (float)((int16_t)(at >> 16) - (int16_t)(from >> 16)),
                                   exact ? place_y(b, d, j) - place_y(a, o, j) : (float)((int16_t)at - (int16_t)from), exact);
                        continue;
                    }
                    const Corner *n = corner_find(at, &from);
                    d->mx[j] = n->mx; d->my[j] = n->my; d->whole_move[j] = !n->exact;
                }
                d->moves = 1;
            }
        }
    /* A row of new tiles: each one that joined gives the next its corners. */
    for (int again = 1, round = 0; again && round < 8; ++round) {
        again = 0;
        for (uint32_t i = 0; i < b->command_count; ++i) {
            Command *c = &b->commands[i];
            if (!c->lone || !join_neighbours(b, c)) continue;
            c->lone = 0;
            --b->alone; ++b->joined;
            again = 1;
        }
    }
    return 1;
}

/* An upright polygon was recorded from its top left corner on. The game may have
 * sent a mirrored one, and then another corner is the first one of the slanted
 * polygon it is in the other picture: take the order in which the corners come
 * the shortest way. u: the upright one's two triangles, p: the other's. */
static void turn_upright(const Frame *fu, Draw *u, const Frame *fp, const Draw *p) {
    static const uint8_t of[2][3] = { { 0, 1, 2 }, { 2, 1, 3 } };
    const Draw was[2] = { u[0], u[1] };
    int best = 0;
    float least = 0;
    for (int turn = 0; turn < 4; ++turn) {          /* 1: left and right, 2: top and bottom */
        float way = 0;
        for (int i = 0; i < 2; ++i)
            for (int j = 0; j < 3; ++j) {
                const int k = of[i][j] ^ turn, t = k == 3, c = t ? 2 : k;
                way += fabsf(place_x(fu, &was[t], c) - place_x(fp, &p[i], j)) +
                       fabsf(place_y(fu, &was[t], c) - place_y(fp, &p[i], j));
            }
        if (!turn || way < least) { best = turn; least = way; }
    }
    if (!best) return;
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 3; ++j) {
            const int k = of[i][j] ^ best, t = k == 3, c = t ? 2 : k;
            const Draw *from = &was[t];
            u[i].x[j] = from->x[c]; u[i].y[j] = from->y[c]; u[i].px[j] = from->px[c]; u[i].py[j] = from->py[c];
            u[i].u[j] = from->u[c]; u[i].v[j] = from->v[c]; u[i].q[j] = from->q[c]; u[i].z[j] = from->z[c];
            u[i].color[j] = from->color[c];
            u[i].mx[j] = from->mx[c]; u[i].my[j] = from->my[c]; u[i].whole_move[j] = from->whole_move[c];
        }
}

/* Find each named command of b in a. The older frame's names are in a hash
 * table and the uses of one name in a chain: the k-th matches the k-th. */
static int pair_frames(Frame *a, Frame *b) {
    if (b->paired == a->serial + 1u) return 1;
    uint32_t room = 1024;
    while (room < a->command_count * 2u) room *= 2u;
    if (room > G.hash_room) {
        uint32_t *p = (uint32_t *)realloc(G.hash, (room + room / 2u) * sizeof *p);
        if (!p) return 0;
        G.hash = p; G.hash_room = room;
    }
    uint32_t *const follows = G.hash + room;    /* by command: 1 + the next use of its name */
    memset(G.hash, 0, room * sizeof *G.hash);
    for (uint32_t i = a->command_count; i-- > 0;) {     /* backwards: the first use ends up in front */
        const Command *c = &a->commands[i];
        if (!c->named || c->moved) continue;
        uint32_t at = hash_of(c) & (room - 1u);
        while (G.hash[at] && !same_command(&a->commands[G.hash[at] - 1u], c)) at = (at + 1u) & (room - 1u);
        follows[i] = G.hash[at];
        G.hash[at] = i + 1u;
    }
    const float limit = (float)atomic_load(&s_move_limit);
    b->blended = b->moved = b->alone = b->joined = b->jumped = b->held = b->unnamed = 0;
    for (uint32_t i = 0; i < b->command_count; ++i) {
        Command *c = &b->commands[i];
        c->match = 0;
        c->lone = 0;
        if (!c->named) { ++b->unnamed; continue; }
        if (c->flags & (PSX_MOD_DRAW_CUT | PSX_MOD_DRAW_HOLD)) { ++b->held; continue; }
        if (c->moved) {             /* the title knows: no partner needed */
            if (fabsf(c->move[0]) > limit || fabsf(c->move[1]) > limit) { ++b->jumped; continue; }
            c->match = (uint32_t)MATCH_MOVED;
            ++b->moved;
            continue;
        }
        uint32_t at = hash_of(c) & (room - 1u), found = 0;
        for (; G.hash[at]; at = (at + 1u) & (room - 1u)) {
            if (G.hash[at] == UINT32_MAX) continue;      /* earlier twins took all its uses */
            if (same_command(&a->commands[G.hash[at] - 1u], c)) {
                found = G.hash[at];
                G.hash[at] = follows[found - 1u] ? follows[found - 1u] : UINT32_MAX;
                break;
            }
        }
        if (!found) { ++b->alone; c->lone = 1; continue; }
        const Command *o = &a->commands[found - 1u];
        if (o->draws != c->draws) { ++b->alone; c->lone = 1; continue; }
        if (c->draws == 2) {
            Draw *n = &b->draws[c->first], *p = &a->draws[o->first];
            /* Two upright ones too: the older may have been turned to the one before it. */
            if (n->upright && p->polygon) turn_upright(b, n, a, p);
            else if (p->upright && n->polygon) turn_upright(a, p, b, n);
        }
        int usable = 1, near_enough = 1;
        for (uint32_t k = 0; k < c->draws && usable; ++k) {
            const Draw *n = &b->draws[c->first + k], *p = &a->draws[o->first + k];
            usable = n->shape == p->shape && n->where == p->where && n->wide_space == p->wide_space;
            for (int j = 0; j < (n->shape == SHAPE_TRI ? 3 : 2); ++j)
                if (fabsf(place_x(b, n, j) - place_x(a, p, j)) > limit ||
                    fabsf(place_y(b, n, j) - place_y(a, p, j)) > limit) near_enough = 0;
        }
        if (!usable) { ++b->alone; c->lone = 1; continue; }
        if (!near_enough) { ++b->jumped; continue; }
        c->match = found;
        ++b->blended;
    }
    if (!move_corners(a, b)) return 0;
    b->paired = a->serial + 1u;
    atomic_store(&s_stats.primitives, b->command_count);
    atomic_store(&s_stats.blended, b->blended);
    atomic_store(&s_stats.moved, b->moved);
    atomic_store(&s_stats.alone, b->alone);
    atomic_store(&s_stats.joined, b->joined);
    atomic_store(&s_stats.jumped, b->jumped);
    atomic_store(&s_stats.held, b->held);
    atomic_store(&s_stats.unnamed, b->unnamed);
    atomic_store(&s_stats.period, b->period);
    return 1;
}

/* The stretch that reaches only past the 4:3 edges (the vertex shader's
 * negative u_xscale); the other one is the material's. */
static float edge_stretch(const Frame *f, float x) {
    const int native = f->wide_width - 2 * f->wide_offset;
    const float scale = g_ws_tex_edge_pct > 0 ? (float)g_ws_tex_edge_pct / 100.0f
                      : g_ws_bd_stretch_pct > 0 ? (float)g_ws_bd_stretch_pct / 100.0f
                      : (float)f->wide_width / (float)native;
    const float center = (float)f->region.x + (float)native * 0.5f, half = (float)f->wide_width * 0.5f / scale;
    if (x < center - half) return center - half + (x - (center - half)) * scale;
    if (x > center + half) return center + half + (x - (center + half)) * scale;
    return x;
}

static void fill_color(uint32_t c, int accurate, float out[4]) {
    for (int k = 0; k < 3; ++k) {
        const uint32_t five = c >> (5 * k) & 31u;
        out[k] = accurate ? (float)(five << 3) / 255.0f : (float)five / 31.0f;
    }
    out[3] = 1;
}

/* A line as the native renderer draws it (gpu_line_quad.h). */
static void line_corners(const PsxPresentationDrawVertex end[2], int whole, PsxPresentationDrawVertex out[6]) {
    float x[4], y[4], t[4];
    psx_line_quad(end[0].x, end[0].y, end[1].x, end[1].y, psx_presentation_gpu_line_sample(), whole, x, y, t);
    for (int i = 0; i < 6; ++i) {
        const int k = i < 3 ? i : i - 2;
        out[i] = end[0];
        out[i].x = x[k];
        out[i].y = y[k];
        for (int e = 0; e < 4; ++e) out[i].color[e] += t[k] * (end[1].color[e] - end[0].color[e]);
    }
}

/* Draw b's list with its matched commands at t between a and b, where frame
 * `at` is in VRAM: the caller shows the place that is already on screen. */
enum { PASS_NATIVE, PASS_WIDE, PASS_CENTER };
typedef struct Output {
    uint32_t triangles, materials;
    int ox, oy;
    float grid, back;
    int tested;                     /* this pass has depth-tested triangles: */
    uint32_t run, clear;            /* the last one's */
} Output;

static int emit_material(Output *out, const Frame *b, const Draw *d, int pass) {
    const Material *source = &b->materials[d->material];
    const int native = b->wide_width - 2 * b->wide_offset;
    PsxPresentationMaterial m = source->m;
    int x0 = m.clip[0], x1 = m.clip[2];
    if (m.flags & PSX_PRESENTATION_TEXTURED) m.texture_version = b->version[source->epoch];
    if (d->shape == SHAPE_SIDE) m.texture_version = b->side[d->side].version;
    if (d->replacement) m.replacement = b->replacements[d->replacement - 1u];
    if (pass == PASS_NATIVE) { x0 += out->ox; x1 += out->ox; }
    if (pass == PASS_WIDE) { x0 = d->clip0; x1 = d->clip1; }
    if (pass == PASS_CENTER) {
        const int shift = b->wide_offset - b->region.x;
        x0 += shift; x1 += shift;
        if (x0 < b->wide_offset) x0 = b->wide_offset;
        if (x1 > b->wide_offset + native - 1) x1 = b->wide_offset + native - 1;
    }
    if (x1 < x0) return 0;
    clip_set(&m, x0, m.clip[1] + out->oy, x1, m.clip[3] + out->oy);
    if ((pass != PASS_NATIVE && !d->wide_space) || (pass == PASS_NATIVE && out->ox)) {
        m.flags |= PSX_PRESENTATION_PLACED;
        m.scale_x = 1;
        m.place_x = (int16_t)(pass == PASS_NATIVE ? out->ox : b->wide_offset - b->region.x +
                                                              (pass == PASS_WIDE ? d->shift : 0));
        if (pass == PASS_WIDE && d->stretch == 1) {
            m.scale_x = g_ws_bd_stretch_pct > 0 ? (float)g_ws_bd_stretch_pct / 100.0f
                                                : (float)b->wide_width / (float)native;
            m.center_x = (float)b->region.x + (float)native * 0.5f;
        }
    }
    if (!out->materials || memcmp(&G.materials[out->materials - 1u], &m, sizeof m)) {
        if (out->materials >= 65536u) return -1;
        /* Dropped since: not this picture, a mix of both would flicker. */
        if (m.replacement.alpha_mode && !psx_presentation_gpu_replacement_held(&m.replacement)) {
            count_why(WHY_TEXTURES);
            return -1;
        }
        G.materials[out->materials++] = m;
    }
    return 1;
}

/* o: the same draw in the older list. move: how far it came instead. */
static int emit_draw(Output *out, const Frame *a, const Frame *b, const Draw *d, const Draw *o,
                     const float *move, int pass) {
    PsxPresentationDrawVertex v[3];
    const int n = d->shape == SHAPE_TRI ? 3 : 2;
    const Rect *from = d->shape == SHAPE_SIDE ? &b->side[d->side].r : NULL;
    float lo = 0, hi = 0;
    memset(v, 0, sizeof v);
    for (int j = 0; j < n; ++j) {
        float x = d->x[j], y = d->y[j], now[4];
        if (d->fill) fill_color(d->color[j], b->accurate, now);
        else for (int e = 0; e < 4; ++e) now[e] = e < 3 ? (float)(d->color[j] >> (8 * e) & 255u) / 255.0f : 1.0f;
        if (o || move || d->moves) {
            float mx = out->back * (d->moves ? d->mx[j] : move ? move[0] : place_x(b, d, j) - place_x(a, o, j));
            float my = out->back * (d->moves ? d->my[j] : move ? move[1] : place_y(b, d, j) - place_y(a, o, j));
            if ((d->moves ? d->whole_move[j] : !d->precise) && out->grid > 0) {   /* whole output pixels keep sprites sharp */
                mx = floorf(mx * out->grid + 0.5f) / out->grid;
                my = floorf(my * out->grid + 0.5f) / out->grid;
            }
            x += mx; y += my;
            if (o && !d->fill && !o->fill)
                for (int e = 0; e < 3; ++e)
                    now[e] += out->back * (now[e] - (float)(o->color[j] >> (8 * e) & 255u) / 255.0f);
        }
        if (pass == PASS_WIDE && d->stretch == 2) x = edge_stretch(b, x);
        if (!j || x < lo) lo = x;
        if (!j || x > hi) hi = x;
        v[j].x = x; v[j].y = y + (float)out->oy;
        v[j].reciprocal_z = d->q[j];
        v[j].uv[0] = d->u[j] - (from ? (float)from->x : 0); v[j].uv[1] = d->v[j] - (from ? (float)from->y : 0);
        if (d->depth) {
            const float far_z = d->z[j] > 65535.0f ? 2147483648.0f : 65535.0f;
            now[3] = d->z[j] + (o && o->depth ? out->back * (d->z[j] - o->z[j]) : move ? out->back * move[2] : 0);
            now[3] = now[3] < 1 ? 1 : now[3] > far_z ? far_z : now[3];
        }
        memcpy(v[j].color, now, sizeof now);
    }
    if (from) { v[2].uv[0] = d->u[2] - (float)from->y; v[2].uv[1] = d->v[2] - (float)from->y; }
    /* Nothing of it in the margins: the centre comes from the 4:3 draws. */
    if (pass == PASS_WIDE && !b->whole && !d->stretch && !d->wide_space && !d->shift &&
        lo >= (float)b->region.x + 1 && hi < (float)(b->region.x + b->wide_width - 2 * b->wide_offset) - 1) return 1;
    const int usable = emit_material(out, b, d, pass);
    if (usable <= 0) return !usable;
    PsxPresentationTriangle *t = &G.triangles[out->triangles];
    memset(t, 0, 2 * sizeof *t);
    t->resource = out->materials - 1u;
    t->flags = PSX_PRESENTATION_GAME_LIST | (d->perspective ? 0 : PSX_PRESENTATION_AFFINE_UV);
    if (d->depth) t->flags |= PSX_PRESENTATION_DEPTH;
    if (d->depth_test) {
        t->flags |= PSX_PRESENTATION_DEPTH_TEST;
        if (!out->tested || out->run != d->run) t->flags |= PSX_PRESENTATION_DEPTH_RUN;
        if (!out->tested || out->clear != d->clear) t->flags |= PSX_PRESENTATION_DEPTH_CLEAR;
        out->tested = 1; out->run = d->run; out->clear = d->clear;
    }
    if (d->shape != SHAPE_LINE) {
        memcpy(t->vertices, v, sizeof v);
        ++out->triangles;
    } else {
        PsxPresentationDrawVertex q[6];
        line_corners(v, out->grid != 1, q);
        t[1].resource = t->resource; t[1].flags = t->flags;
        memcpy(t[0].vertices, q, 3 * sizeof *q);
        memcpy(t[1].vertices, q + 3, 3 * sizeof *q);
        out->triangles += 2;
    }
    return 1;
}

static uint64_t render_between(Frame *a, Frame *b, const Frame *at, double t, int wide) {
    if (wide && (b->wide <= 0 || b->wide_width <= 2 * b->wide_offset)) return 0;
    if (!pair_frames(a, b)) return 0;
    const uint32_t room = b->draw_count * 4u + 2u;     /* two passes, lines are two each */
    if (room > G.triangle_room) {
        void *p = realloc(G.triangles, room * sizeof *G.triangles);
        if (!p) return 0;
        G.triangles = (PsxPresentationTriangle *)p; G.triangle_room = room;
    }
    if (room > G.material_room) {
        void *p = realloc(G.materials, room * sizeof *G.materials);
        if (!p) return 0;
        G.materials = (PsxPresentationMaterial *)p; G.material_room = room;
    }
    Output out = { 0 };
    out.ox = wide ? 0 : at->region.x - b->region.x;
    out.oy = at->region.y - b->region.y;
    out.grid = (float)psx_presentation_gpu_output_scale();
    out.back = (float)(t - 1.0);
    /* A wide picture is its margins from the wide draws and its middle from the
     * 4:3 ones, as the native present puts it together, or the wide draws alone. */
    const int first = wide ? PASS_WIDE : PASS_NATIVE, last = !wide ? PASS_NATIVE : b->whole ? PASS_WIDE : PASS_CENTER;
    for (int pass = first; pass <= last; ++pass, out.tested = 0)
        for (uint32_t i = 0; i < b->command_count; ++i) {
            const Command *c = &b->commands[i];
            const float *move = c->match == (uint32_t)MATCH_MOVED ? c->move : NULL;
            const Draw *o = c->match && !move ? &a->draws[a->commands[c->match - 1u].first] : NULL;
            for (uint32_t k = 0; k < c->draws; ++k) {
                const Draw *d = &b->draws[c->first + k];
                if ((d->where & (pass == PASS_WIDE ? IN_WIDE : IN_NATIVE)) &&
                    !emit_draw(&out, a, b, d, o ? o + k : NULL, move, pass)) return 0;
            }
        }
    psx_presentation_gpu_set_area(wide ? 0 : at->region.x, at->region.y,
                                  wide ? b->wide_width : at->region.w, at->region.h);
    if (!out.triangles || !psx_presentation_gpu_render(G.triangles, out.triangles, G.materials, out.materials)) return 0;
    atomic_fetch_add(&s_stats.rendered, 1);
    return psx_presentation_gpu_output_version();
}

/* The pair and place for a moment `after` (0..1) past the last native present.
 * 1 = draw it, 0 = the native picture is right, -1 = the next frame is still
 * being drawn. */
static int moment(double after, Frame **a, Frame **b, double *t) {
    const int hold = atomic_load(&s_hold_mode);
    *a = hold ? G.older : G.shown;
    *b = hold ? G.shown : G.next;
    if (!G.current || !G.shown || G.shown->generation != atomic_load(&s_generation)) return 0;
    if (!*b) return -1;
    if (!*a || (*b)->serial != (*a)->serial + 1u || (*b)->generation != atomic_load(&s_generation)) return 0;
    if ((*b)->cut) { atomic_fetch_add(&s_stats.cut, 1); return 0; }
    if (atomic_load(&(*b)->late)) return 0;
    const uint32_t period = (*b)->period ? (*b)->period : 1u;
    if (hold) {
        *t = (G.repeats + 1.0 + after) / (period < 2u ? 2u : period);
        return *t < 1.0;
    }
    if (G.toward != (*b)->serial) { G.toward = (*b)->serial; G.reached = 0; }
    /* A game running late keeps its last in-between: never a step back. */
    *t = (G.repeats + after) / period;
    if (*t >= 1.0) *t = period < 2u ? 0.5 : (period - 1.0) / period;
    if (*t < G.reached) *t = G.reached;
    return *t > 0.0;
}

static uint64_t draw_moment(double after, int *waiting) {
    Frame *a, *b;
    double t;
    const int found = moment(after, &a, &b, &t);
    if (waiting) *waiting = found < 0;
    if (found <= 0 || !pair_frames(a, b) || !(b->blended || b->moved)) return 0;
    atomic_store(&s_wide_refused, G.wide && b->wide <= 0);
    if (G.wide && b->wide <= 0) { atomic_fetch_add(&s_stats.wide_native, 1); return 0; }
    const uint64_t version = render_between(a, b, G.shown, t, G.wide);
    if (version) {
        G.reached = t;
        gl_renderer_post_picture_between(&a->post, &b->post, t);
    }
    return version;
}

static int provider(void *user, int x, int y, int w, int h, int repeated, int crop[4]) {
    (void)user;
    (void)repeated;                 /* only the rectangle: two flips between two presents repeat it too */
    const uint64_t tag = psx_presentation_gpu_present_tag();
    const uint32_t flip = (uint32_t)(tag >> 32);
    if (G.next && G.next->generation != atomic_load(&s_generation)) { frame_done(G.next); G.next = NULL; }
    if (G.next && (int32_t)(flip - G.next->serial) >= 0) show_frame(G.next);
    G.repeats = (uint32_t)tag;
    G.x = x; G.y = y; G.w = w; G.h = h;
    const Frame *f = G.shown;
    G.current = f && f->serial == flip && f->region.x == x && y >= f->region.y &&
                y + h <= f->region.y + f->region.h;
    if (!G.current) return 0;
    G.wide = w != f->region.w;
    int waiting = 0;
    if (!draw_moment(0.0, &waiting)) {
        if (waiting && G.repeats) atomic_fetch_add(&s_stats.not_ready, 1);
        return 0;
    }
    crop[0] = G.wide ? 0 : x; crop[1] = y; crop[2] = w; crop[3] = h;
    atomic_fetch_add(&s_stats.shown, 1);
    return 1;
}

static uint64_t prepare(void *user, double alpha) {
    (void)user;
    int waiting = 0;
    const uint64_t version = draw_moment((alpha - 0.5) * 2.0, &waiting);
    return waiting ? PSX_PRESENTATION_NOT_READY : version;
}

/* ---- switching ---------------------------------------------------------- */
static void apply_rate(void) {
    const int extras = s_installed && s_mode == PSX_SMOOTH_MOTION_DISPLAY;
    psx_presentation_gpu_set_display_rate(extras ? prepare : NULL);
    psx_presentation_gpu_set_native_display_rate(extras);
    psx_presentation_gpu_set_wide_display_rate(extras);
}
static void capture(int on) {
    gr_set_draw_tap(on ? &s_draw_tap : NULL);
    gpu_set_command_tap(on ? &s_command_tap : NULL);
    if (on) return;
    if (R.frame) frame_drop(WHY_NONE);
    memset(&R, 0, sizeof R);
}
static void install(int on) {
    if (on == s_installed) return;
    s_installed = on;
    capture(0);
    /* A title that has registered its own since then has the switches too. */
    if (on || psx_presentation_gpu_provider() == provider) {
        psx_presentation_gpu_set_provider(on ? provider : NULL, NULL);
        apply_rate();
        psx_presentation_gpu_set_wide_replace(on);
    }
    if (on) return;
    psx_presentation_gpu_set_area(0, 0, 0, 0);
    psx_presentation_gpu_acquire();     /* every queued snapshot has run */
    forget_all();
    for (unsigned i = 0; i < FRAMES; ++i)
        if (atomic_load(&s_frames[i].state) == FRAME_ORPHAN) frame_done(&s_frames[i]);
}

void psx_draw_list_set_mode(int mode) {
    s_mode = mode < 0 || mode > 2 ? 0 : mode;
    if (s_installed) apply_rate();
}
int psx_draw_list_mode(void) { return s_mode; }

void psx_draw_list_reset(void) {
    if (!s_installed) return;
    atomic_fetch_add(&s_generation, 1);
    capture(0);
}

void psx_draw_list_vblank(uint32_t flags) {
    static int capturing;
    const PsxPresentationProvider now = psx_presentation_gpu_provider();
    const int want = smooth_wanted() && gr_backend() == GR_BACKEND_OPENGL &&
                     (!now || now == provider);     /* else the title draws its own */
    if (want != s_installed) { install(want); capturing = 0; }
    if (!s_installed) return;
    collect_orphans();
    const int record = !(flags & PSX_DRAW_LIST_SUSPEND);
    atomic_store(&s_suspended, !record);
    if (record != capturing) {
        if (!record) psx_draw_list_reset();
        capturing = record;
    }
    if (!record) return;
    capture(1);
    R.flags = flags;
    psx_presentation_gpu_tag_present((uint64_t)s_flips << 32 | (R.vblanks - R.flip_vblank));
    ++R.vblanks;
    const int depth_was_on = R.rules.on;
    gl_renderer_pgxp_depth_rules(&R.rules);
    /* This VBlank's present draws what is queued and clears the depth. */
    if (R.rules.on || depth_was_on) R.run_open = R.depth_kept = 0;
    /* The whole next picture is drawn: hand it over now, so the repeats of the
     * one on screen can move toward it without delaying anything. */
    const uint32_t lists = s_lists_per_frame ? s_lists_per_frame : R.last_lists;
    if (R.frame && !(s_flags & PSX_MOD_DRAW_INTERPOLATION_LATE) && !R.list_open &&
        R.lists && R.lists >= lists && R.frame->ops) frame_send(s_flips);
}

/* ---- title and debug entry points ---------------------------------------- */
void psx_mod_draw_interpolation_config(uint32_t max_move, uint32_t lists_per_frame, uint32_t flags) {
    s_supported = 1;
    s_max_move = max_move ? max_move : 48u;
    s_lists_per_frame = lists_per_frame;
    s_flags = flags;
    atomic_store(&s_move_limit, s_max_move);
    atomic_store(&s_hold_mode, (flags & PSX_MOD_DRAW_INTERPOLATION_LATE) != 0);
}
void psx_mod_draw_interpolation_cut(void) {
    if (R.frame) R.frame->cut = 1;
    R.cut_next = 1;
}
/* Also before anything is named: a title that asks first would never start. */
int psx_mod_draw_interpolation_active(void) {
    return s_installed || (s_mode != PSX_SMOOTH_MOTION_OFF && gr_backend() == GR_BACKEND_OPENGL &&
                           !psx_presentation_gpu_has_provider());
}
int psx_draw_list_active(void) { return s_installed; }
const char *psx_mod_draw_interpolation_reason(void) {
    if (s_mode == PSX_SMOOTH_MOTION_OFF) return "off";
    if (!s_supported) return "not_named";
    if (gr_backend() != GR_BACKEND_OPENGL) return "not_opengl";
    if (!s_installed) return "own_pictures";
    if (atomic_load(&s_suspended)) return "suspended";
    if (psx_presentation_gpu_too_large()) return "too_large";
    const int why = atomic_load(&s_last_why);
    return why == WHY_NONE && atomic_load(&s_wide_refused) ? "wide_native" : why_name[why];
}

int psx_draw_list_stats_json(char *out, size_t capacity) {
    static const char *const modes[3] = { "off", "60", "display" };
    int n = snprintf(out, capacity,
        "\"mode\":\"%s\",\"supported\":%s,\"active\":%s,\"late_mode\":%s,\"max_move\":%u,"
        "\"frames\":%llu,\"shown\":%llu,\"rendered\":%llu,"
        "\"last\":{\"primitives\":%u,\"blended\":%u,\"moved\":%u,\"no_partner\":%u,\"joined\":%u,\"jumped\":%u,\"held\":%u,"
        "\"unnamed\":%u,\"vblanks\":%u},"
        "\"next_not_drawn\":%llu,\"drew_after_handover\":%llu,\"cut\":%llu,\"wide_native\":%llu,\"native\":{",
        modes[s_mode], s_supported ? "true" : "false", s_installed ? "true" : "false",
        atomic_load(&s_hold_mode) ? "true" : "false", s_max_move,
        (unsigned long long)atomic_load(&s_stats.frames), (unsigned long long)atomic_load(&s_stats.shown),
        (unsigned long long)atomic_load(&s_stats.rendered), atomic_load(&s_stats.primitives),
        atomic_load(&s_stats.blended), atomic_load(&s_stats.moved), atomic_load(&s_stats.alone),
        atomic_load(&s_stats.joined),
        atomic_load(&s_stats.jumped),
        atomic_load(&s_stats.held), atomic_load(&s_stats.unnamed), atomic_load(&s_stats.period),
        (unsigned long long)atomic_load(&s_stats.not_ready), (unsigned long long)atomic_load(&s_stats.late),
        (unsigned long long)atomic_load(&s_stats.cut), (unsigned long long)atomic_load(&s_stats.wide_native));
    for (int i = 1; i < WHY_COUNT && n > 0 && (size_t)n < capacity; ++i)
        n += snprintf(out + n, capacity - (size_t)n, "%s\"%s\":%llu", i > 1 ? "," : "", why_name[i],
                      (unsigned long long)atomic_load(&s_stats.why[i]));
    if (n > 0 && (size_t)n < capacity) n += snprintf(out + n, capacity - (size_t)n, "}");
    return n > 0 && (size_t)n < capacity;
}

int psx_draw_list_write_png(const char *path, double t) {
    if (!s_installed || !path || !(t >= 0.0 && t <= 1.0)) return 0;
    psx_presentation_gpu_acquire();
    Frame *a = G.shown, *b = G.next;
    if (!a || !b || b->serial != a->serial + 1u) { a = G.older; b = G.shown; }
    if (!a || !b || b->serial != a->serial + 1u) return 0;
    const int wide = G.wide && b->wide > 0;
    if (!render_between(a, b, b, t, wide)) return 0;
    return psx_presentation_gpu_write_png(path, wide ? 0 : b->region.x, b->region.y,
                                          wide ? b->wide_width : b->region.w, b->region.h);
}
