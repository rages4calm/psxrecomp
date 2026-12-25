/* gpu_line_quad.h: a PS1 line as a quad one native pixel thick.
 *
 * The console draws one pixel for every step along the line's longer axis, both
 * end points included, at the nearest place across it. A tie goes the way the
 * line runs from left to right, or to the smaller x of a steep line. OpenGL's
 * own lines leave the last pixel out, and widths above 1 are optional.
 *
 * sample: native pixel x is sampled at x + sample; above internal resolution 1
 * that is its first sample, the one read back as the console's memory.
 * whole 0 (resolution 1): the line runs through those samples, so the quad
 * covers the console's pixels; `tie` settles the ties. It is not more on a
 * coarser vertex grid: that would move places that are no tie. whole 1 (above 1): it runs through the pixels' centres, so
 * the quad covers their whole area.
 *
 * Corners: 0 and 1 at the low end, 2 and 3 at the high end; triangles 0-1-2 and
 * 1-2-3. t: the corner's colour is c0 + t * (c1 - c0), a little outside 0..1,
 * which makes every pixel's sample the console's colour. */
#ifndef PSX_GPU_LINE_QUAD_H
#define PSX_GPU_LINE_QUAD_H
#include <math.h>

static inline void psx_line_quad(float x0, float y0, float x1, float y1,
                                 float sample, int whole,
                                 float x[4], float y[4], float t[4]) {
    const int steep = fabsf(y1 - y0) > fabsf(x1 - x0);
    const float a0 = steep ? y0 : x0, a1 = steep ? y1 : x1;    /* along the longer axis */
    const float b0 = steep ? x0 : y0, b1 = steep ? x1 : y1;    /* across it */
    const int back = a1 < a0;
    const float low = back ? a1 : a0, length = fabsf(a1 - a0);
    const float slope = length > 0.0f ? (b1 - b0) / (a1 - a0) : 0.0f;
    const float tie = 1.0f / 256.0f;
    const float centre = whole ? 0.5f : sample;
    const float across = whole ? centre : centre + (!steep && slope > 0.0f ? tie : -tie);
    for (int i = 0; i < 4; ++i) {
        const int high = i >> 1;
        const float side = high ? 0.5f : -0.5f;
        const float a = low + (high ? length : 0.0f) + centre + side;
        const float b = (high != back ? b1 : b0) + side * slope + across + ((i & 1) ? 0.5f : -0.5f);
        const float from_low = length > 0.0f ? (a - sample - low) / length : 0.0f;
        x[i] = steep ? b : a;
        y[i] = steep ? a : b;
        t[i] = back ? 1.0f - from_low : from_low;
    }
}

#endif
