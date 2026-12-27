#ifndef PSX_WS_FEEDBACK_RECT_H
#define PSX_WS_FEEDBACK_RECT_H

#include <stdint.h>

/* A title-tagged sprite that copies a framebuffer 1:1 (motion blur, trails)
 * only covers the canonical columns. Each span below continues it into one
 * native-wide band, sampling the source buffer's own band the same way. */
typedef struct {
    int32_t dst_x;
    int32_t src_x;
    int32_t w;
} WsFeedbackSpan;

/* x/w: the sprite in VRAM X; src_x0: the source VRAM X drawn at x;
 * left/width: the canonical draw area; margin: the band width. Writes the
 * left band first; returns 0..2. */
static inline int ws_feedback_rect_spans(int32_t x, int32_t w, int32_t src_x0,
                                         int32_t left, int32_t width,
                                         int32_t margin, WsFeedbackSpan out[2]) {
    if (w <= 0 || width <= 0 || margin <= 0) return 0;
    int count = 0;
    if (x <= left && x + w > left) {
        out[count].dst_x = left - margin;
        out[count].src_x = src_x0 + (left - margin - x);
        out[count].w = margin;
        count++;
    }
    if (x < left + width && x + w >= left + width) {
        out[count].dst_x = left + width;
        out[count].src_x = src_x0 + (left + width - x);
        out[count].w = margin;
        count++;
    }
    return count;
}

/* One copy into a wide surface: |src_h| rows of the source shown on h rows, from
 * src_y down where src_h > 0 and from src_y up where it is negative (upside
 * down), as a textured rectangle samples v. Of these only the source rows from
 * `from` up to `to` (excluded) are drawn. The columns are 1:1. */
typedef struct {
    int src_x, src_y, src_h, from, to;
    int dst_x, dst_y, w, h;
} WsFeedbackCopy;

/* The source row, both sides counted in 1/scale pixels, on row k of the copy. */
static inline int ws_feedback_row(const WsFeedbackCopy *c, int k, int scale) {
    const int64_t n = c->src_h < 0 ? -(int64_t)c->src_h : c->src_h;
    const int off = (int)(n * k / c->h);
    return c->src_h < 0 ? (c->src_y + 1) * scale - 1 - off : c->src_y * scale + off;
}
/* Narrow from and to to the rows seen on the target's rows top..bottom
 * (excluded). 0 = none. */
static inline int ws_feedback_seen(WsFeedbackCopy *c, int top, int bottom) {
    if (c->w <= 0 || c->h <= 0) return 0;
    top = top > c->dst_y ? top - c->dst_y : 0;
    bottom = bottom < c->dst_y + c->h ? bottom - c->dst_y : c->h;
    if (top >= bottom) return 0;
    const int64_t n = c->src_h < 0 ? -(int64_t)c->src_h : c->src_h;
    const int first = (int)(n * top / c->h), last = n ? (int)((n * bottom - 1) / c->h) : 0;
    const int from = c->src_h < 0 ? c->src_y - last : c->src_y + first;
    const int to = (c->src_h < 0 ? c->src_y - first : c->src_y + last) + 1;
    if (c->from < from) c->from = from;
    if (c->to > to) c->to = to;
    return c->from < c->to;
}

/* Cut one axis of a copy to where its source of `size` pixels has something. */
static inline int ws_feedback_rect_cut(int *src, int *dst, int *n, int size) {
    if (*src < 0) { *dst -= *src; *n += *src; *src = 0; }
    if (*n > size - *src) *n = size - *src;
    return *n > 0;
}

#endif
