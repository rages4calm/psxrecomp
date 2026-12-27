#ifndef PSX_WS_KEPT_SIDES_H
#define PSX_WS_KEPT_SIDES_H

#include <stdint.h>

/* A game that shows a picture again later stores it with VRAM copies, often one
 * for each half. VRAM has no native-wide margins, so a copy that takes the first
 * or last column of a framebuffer also keeps the margin beyond that column. One
 * entry is one margin; it holds until something else is written where the
 * columns went. */
enum { WS_KEPT_SIDES = 8 };

typedef struct {
    int32_t x, y, w, h;             /* where the columns went, w = 0: free */
    int32_t to_x, to_y;             /* a VRAM place there plus this = the kept image's */
    int32_t cols, rows;             /* the kept image */
    int32_t right;
    uint32_t age;
} WsKeptSide;

/* One axis of VRAM goes on at the other edge. */
static inline int ws_kept_axis(int32_t a, int32_t n, int32_t b, int32_t m, int32_t size) {
    return ((b - a) & (size - 1)) < n || ((a - b) & (size - 1)) < m;
}
/* Something was written to this part of VRAM. Returns how many were given up. */
static inline int ws_kept_written(WsKeptSide *t, int32_t x, int32_t y, int32_t w, int32_t h,
                                  int32_t vram_w, int32_t vram_h) {
    int n = 0;
    for (int i = 0; i < WS_KEPT_SIDES; ++i)
        if (t[i].w && w > 0 && h > 0 && ws_kept_axis(t[i].x, t[i].w, x, w, vram_w) &&
            ws_kept_axis(t[i].y, t[i].h, y, h, vram_h)) { t[i].w = 0; ++n; }
    return n;
}
/* A free entry, or the oldest. */
static inline int ws_kept_slot(const WsKeptSide *t) {
    int best = 0;
    for (int i = 0; i < WS_KEPT_SIDES; ++i) {
        if (!t[i].w) return i;
        if ((int32_t)(t[i].age - t[best].age) < 0) best = i;
    }
    return best;
}

/* The first entry from row y on, within h rows, for a sprite with VRAM column x
 * beside that margin; -1 when there is none. Entries never share a place. */
static inline int ws_kept_next(const WsKeptSide *t, int right, int32_t x, int32_t y, int32_t h) {
    int best = -1;
    for (int i = 0; i < WS_KEPT_SIDES; ++i)
        if (t[i].w && t[i].right == right && x >= t[i].x && x < t[i].x + t[i].w && t[i].y < y + h &&
            t[i].y + t[i].h > y && (best < 0 || t[i].y < t[best].y)) best = i;
    return best;
}

/* What a copy keeps: base, width and place are the framebuffer's first column,
 * its width and that column's place in its wide surface of wide columns. Fills
 * e and the surface rectangle from[4] = x, y, w, h; 0 when that margin stays, as
 * it does for a copy onto itself. */
static inline int ws_kept_from_copy(WsKeptSide *e, int right, int32_t base, int32_t width, int32_t place,
                                    int32_t wide, int32_t sx, int32_t sy, int32_t dx, int32_t dy,
                                    int32_t w, int32_t h, int32_t vram_w, int32_t vram_h, int32_t from[4]) {
    const int32_t edge = right ? base + width - 1 : base;
    if (sx == dx && sy == dy) return 0;
    if (width <= 0 || w <= 0 || h <= 0 || edge < sx || edge >= sx + w) return 0;
    if (dx + w > vram_w || dy + h > vram_h || sy + h > vram_h) return 0;
    from[0] = right ? place + width : 0;
    from[1] = sy;
    from[2] = right ? wide - from[0] : place;
    from[3] = h;
    if (from[0] < 0 || from[2] <= 0 || from[0] + from[2] > wide) return 0;
    e->x = dx; e->y = dy; e->w = w; e->h = h;
    e->to_x = sx - dx - base + place - from[0];
    e->to_y = -dy;
    e->cols = from[2]; e->rows = h;
    e->right = right;
    return 1;
}

#endif
