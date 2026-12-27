#ifdef NDEBUG
#undef NDEBUG
#endif
/* Draws just outside the draw area (GpuCommandTap.beside): every GP0 drawing
 * command asks, with its distance in native pixels, and is drawn only when the
 * tap takes it, between that answer and beside_end. Inside the area, and
 * without a tap, nothing is asked. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/gpu.c"

/* The stubs' drawing calls under other names, and ones that count. */
#define gr_draw_flat_triangle stub_flat_triangle
#define gr_draw_gouraud_triangle stub_gouraud_triangle
#define gr_draw_textured_triangle stub_textured_triangle
#define gr_draw_shaded_textured_triangle stub_shaded_textured_triangle
#define gr_draw_flat_rect stub_flat_rect
#define gr_draw_textured_rect stub_textured_rect
#define gr_draw_textured_rect_scaled stub_textured_rect_scaled
#define gr_draw_line stub_line
#define gr_draw_shaded_line stub_shaded_line
#include "gpu_exec_stubs.inc"
#undef gr_draw_flat_triangle
#undef gr_draw_gouraud_triangle
#undef gr_draw_textured_triangle
#undef gr_draw_shaded_textured_triangle
#undef gr_draw_flat_rect
#undef gr_draw_textured_rect
#undef gr_draw_textured_rect_scaled
#undef gr_draw_line
#undef gr_draw_shaded_line

static int taken, asked, ended, distance, reach, native, kept;
static void drew(void) { if (taken) ++kept; else ++native; }
void gr_draw_flat_triangle(int a, int b, int c, int d, int e, int f, uint16_t g) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; drew();
}
void gr_draw_gouraud_triangle(int a, int b, uint32_t c, int d, int e, uint32_t f, int g, int h, uint32_t i) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; drew();
}
void gr_draw_textured_triangle(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int k,
                               int l, uint16_t m, uint16_t n, uint16_t o) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k;
    (void)l; (void)m; (void)n; (void)o; drew();
}
void gr_draw_shaded_textured_triangle(int a, int b, int c, int d, uint32_t e, int f, int g, int h, int i,
                                      uint32_t j, int k, int l, int m, int n, uint32_t o, uint16_t p,
                                      uint16_t q, uint16_t r, int s) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k;
    (void)l; (void)m; (void)n; (void)o; (void)p; (void)q; (void)r; (void)s; drew();
}
void gr_draw_flat_rect(int a, int b, int c, int d, uint16_t e) {
    (void)a; (void)b; (void)c; (void)d; (void)e; drew();
}
void gr_draw_textured_rect(int a, int b, int c, int d, int e, int f, uint16_t g, uint16_t h, uint16_t i) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; drew();
}
void gr_draw_textured_rect_scaled(int a, int b, int c, int d, int e, int f, int g, int h, uint16_t i,
                                  uint16_t j, uint16_t k) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; drew();
}
void gr_draw_line(int a, int b, int c, int d, uint16_t e) {
    (void)a; (void)b; (void)c; (void)d; (void)e; drew();
}
void gr_draw_shaded_line(int a, int b, uint32_t c, int d, int e, uint32_t f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; drew();
}

static void tap_command(uint32_t address, uint8_t opcode) { (void)address; (void)opcode; }
static void tap_nothing(void) {}
static int tap_beside(int d) {
    assert(!taken);
    ++asked; distance = d;
    return taken = d <= reach;
}
static void tap_beside_end(void) { assert(taken); taken = 0; ++ended; }
static const GpuCommandTap tap = { tap_command, NULL, NULL, tap_nothing, tap_beside, tap_beside_end };

/* One command covering SIZE x SIZE pixels from x, y (its last pixel is
 * SIZE - 1 further, or SIZE for a polygon or line, whose far corner counts). */
enum { SIZE = 16 };
static int far_corner(int op) { return op >= 0x68 && op < 0x70 ? 0 : op >= 0x70 && op < 0x78 ? 7 : op >= 0x60 ? SIZE - 1 : SIZE; }
static void send(int op, int x, int y) {
    uint32_t w[12] = { 0 };
    int n = 0;
    const int polygon = op < 0x40, line = op >= 0x40 && op < 0x60;
    if (polygon || line) {
        const int corners = line ? 2 : op & 8 ? 4 : 3, shaded = op & 0x10, textured = polygon && (op & 4);
        for (int i = 0; i < corners; ++i) {
            if (!i || shaded) w[n++] = 0x808080u;
            const int cx = x + (i & 1 ? SIZE : 0), cy = y + (line ? i : i >> 1) * SIZE;
            w[n++] = (uint16_t)cx | (uint32_t)(uint16_t)cy << 16;
            if (textured) w[n++] = (uint32_t)(i & 1 ? SIZE - 1 : 0) | (uint32_t)(i >> 1) * 0xF00u;
        }
    } else {
        w[n++] = 0x808080u;
        w[n++] = (uint16_t)x | (uint32_t)(uint16_t)y << 16;
        if (op & 4) w[n++] = 0;
        if (op < 0x68) w[n++] = SIZE | SIZE << 16;
    }
    w[0] |= (uint32_t)op << 24;
    asked = ended = native = kept = 0;
    for (int i = 0; i < n; ++i) gpu_write_gp0(w[i]);
    assert(!taken && !gp0_beside && asked == ended + (asked && distance > reach));
}

int main(void) {
    static const int ops[] = { 0x20, 0x24, 0x28, 0x2C, 0x30, 0x34, 0x38, 0x3C, 0x2E, 0x40, 0x50,
                               0x60, 0x64, 0x66, 0x68, 0x70, 0x74, 0x7C };
    enum { L = 32, T = 16, R = 351, B = 255 };
    gpu_init();
    gpu_write_gp0(0xE1000000u);
    gpu_write_gp0(0xE3000000u | L | T << 10);
    gpu_write_gp0(0xE4000000u | R | B << 10);
    gpu_write_gp0(0xE5000000u);
    for (unsigned i = 0; i < sizeof ops / sizeof *ops; ++i) {
        const int op = ops[i], end = far_corner(op);
        gpu_set_command_tap(NULL);
        send(op, 100, 100);
        const int draws = native;
        assert(draws && !asked);
        send(op, R + 1, 100); assert(!native && !asked);
        gpu_set_command_tap(&tap);
        reach = 48;
        send(op, 100, 100); assert(native == draws && !asked);
        send(op, R, 100); assert(native == draws && !asked);
        for (int side = 0; side < 4; ++side)
            for (int d = 1; d <= 49; d += 24) {
                const int x = side == 0 ? R + d : side == 1 ? L - d - end : 100;
                const int y = side == 2 ? B + d : side == 3 ? T - d - end : 100;
                send(op, x, y);
                if (asked != 1 || distance != d || native || kept != (d <= reach ? draws : 0)) {
                    printf("op %02x side %d distance %d: asked %d for %d, drawn %d, kept %d\n",
                           op, side, d, asked, distance, native, kept);
                    return 1;
                }
            }
        /* Both ways out: the further one counts. */
        send(op, R + 5, B + 20); assert(asked == 1 && distance == 20 && kept == draws);
        /* The next one is an ordinary draw again. */
        send(op, 100, 100); assert(native == draws && !kept && !asked);
    }
    gpu_set_command_tap(NULL);
    return 0;
}
