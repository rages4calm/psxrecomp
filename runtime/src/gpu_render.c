/* gpu_render.c — renderer facade / backend dispatch.
 *
 * gpu.c and main.cpp call the gr_* functions; this file forwards each to the
 * selected backend's vtable.  The software rasterizer is the default and the
 * fallback.  The OpenGL backend (gpu_gl_renderer.c) is selected via
 * gr_set_backend(GR_BACKEND_OPENGL) and supplies its table through
 * gl_backend_get(); if that returns NULL (GL unavailable / init failed) we
 * stay on software so a misconfigured [video] renderer never bricks boot.
 *
 * The software backend table points straight at the existing sw_* functions,
 * so the software path is byte-for-byte unchanged. */

#include "gpu_render.h"
#include "gpu_sw_renderer.h"
#include "gpu_render_record.h"
#include "gpu_hd_textures.h"
#include "gpu_uv.h"
#include "gpu_gl_renderer.h"
#include "mod_plugins.h"
#include "psx_board_config.h"
#include "ws_feedback_rect.h"
#include "ws_kept_sides.h"
#include <stdio.h>
#include <string.h>

static const GpuRenderBackend SW_BACKEND = {
    .name                          = "software",
    .init                          = sw_renderer_init,
    .set_scale                     = sw_renderer_set_scale,
    .scale                         = sw_renderer_scale,
    .set_texture_filter            = sw_set_texture_filter,
    .texture_filter                = sw_texture_filter,
    .set_semi_transparency         = sw_set_semi_transparency,
    .set_mask_bits                 = sw_set_mask_bits,
    .set_texture_window            = sw_set_texture_window,
    .set_color_modulation          = sw_set_color_modulation,
    .set_precise_triangle          = sw_set_precise_triangle,
    .set_perspective_triangle      = sw_set_perspective_triangle,
    .fill_rect                     = sw_fill_rect,
    .copy_rect                     = sw_copy_rect,
    .draw_flat_triangle            = sw_draw_flat_triangle,
    .draw_gouraud_triangle         = sw_draw_gouraud_triangle,
    .draw_textured_triangle        = sw_draw_textured_triangle,
    .draw_shaded_textured_triangle = sw_draw_shaded_textured_triangle,
    .draw_flat_rect                = sw_draw_flat_rect,
    .draw_textured_rect            = sw_draw_textured_rect,
    .draw_textured_rect_scaled     = sw_draw_textured_rect_scaled,
    .draw_line                     = sw_draw_line,
    .draw_shaded_line              = sw_draw_shaded_line,
    .render_display                = sw_render_display,
    .render_display_hires          = sw_render_display_hires,
    .vram_write                    = sw_vram_write,
    .vram_read                     = sw_vram_read,
    .vram_transfer_in              = sw_vram_transfer_in,
    .vram_transfer_out             = sw_vram_transfer_out,
    .set_draw_area                 = sw_set_draw_area,
    .get_draw_area                 = sw_get_draw_area,
    .set_draw_offset               = sw_set_draw_offset,
    .wide_configure                = sw_wide_configure,
    .wide_set_view                 = sw_wide_set_view,
    .wide_set_target               = sw_wide_set_target,
    .wide_disable_target           = sw_wide_disable_target,
    .wide_clear                    = sw_wide_clear,
    .wide_clear_margins            = sw_wide_clear_margins,
    .render_wide_display           = sw_render_wide_display,
    .wide_dump_full                = sw_wide_dump_full,
    .wide_feedback_rect            = sw_wide_feedback_rect,
    .wide_keep                     = sw_wide_keep,
};

/* Supplied by gpu_gl_renderer.c; returns NULL until the GL backend is ready. */
extern const GpuRenderBackend *gl_backend_get(void);
/* Supplied by gpu_vk_renderer.c; returns NULL until the Vulkan backend is
 * ready (init succeeded). When Vulkan isn't compiled in it returns NULL. */
extern const GpuRenderBackend *vk_backend_get(void);

static const GpuRenderBackend *g_b         = &SW_BACKEND;
static GrBackend               g_effective = GR_BACKEND_SOFTWARE;
/* Installed by gpu_render_record.c while a recording is open, so the facade
 * has no link dependency on the recorder. */
static int (*g_record_stop)(void);
void gr_record_set_stop_hook(int (*stop)(void)) { g_record_stop = stop; }
const GpuRenderBackend *gr_backend_table(void) { return g_b; }
void gr_backend_table_replace(const GpuRenderBackend *table) { g_b = table; }
int gr_backend_is_software(void) { return g_effective == GR_BACKEND_SOFTWARE; }
/* Observer (gpu_render.h). The state is kept whether or not a tap is set, so
 * one installed mid-game starts from what the game last set. */
static const GrDrawTap *g_tap;
static GrDrawState g_ds;
void gr_set_draw_tap(const GrDrawTap *tap) { g_tap = tap; }
const GrDrawState *gr_draw_state(void) { return &g_ds; }
/* Margins kept with stored pictures, and whether there are any. */
enum { KEPT_VRAM_W = 1024, KEPT_VRAM_H = PSX_GPU_VRAM_HEIGHT };
static WsKeptSide g_kept[WS_KEPT_SIDES];
static int g_kept_count;
static uint32_t g_kept_age;
static void kept_written(int x, int y, int w, int h) {
    if (g_kept_count) g_kept_count -= ws_kept_written(g_kept, x, y, w, h, KEPT_VRAM_W, KEPT_VRAM_H);
}
void gr_wide_forget_kept(void) { memset(g_kept, 0, sizeof g_kept); g_kept_count = 0; }
static uint32_t tap_555(uint16_t c) {
    return (uint32_t)(c & 0x1F) << 3 | (uint32_t)((c >> 5) & 0x1F) << 11 |
           (uint32_t)((c >> 10) & 0x1F) << 19;
}
static uint32_t tap_mod(void) {
    return (uint32_t)(g_ds.mod_r & 255) | (uint32_t)(g_ds.mod_g & 255) << 8 |
           (uint32_t)(g_ds.mod_b & 255) << 16;
}
/* The precise, perspective and depth overrides belong to one triangle. */
static void tap_consumed(void) { g_ds.precise = g_ds.perspective = g_ds.depth = 0; }

static uint32_t g_hd_texture_window;
static int g_hd_semi, g_hd_perspective;
void gr_set_tap_only(int on) {
    static GrDrawState state;
    static int semi, perspective;
    if (!g_ds.tap_only == !on) return;
    if (on) {
        state = g_ds; semi = g_hd_semi; perspective = g_hd_perspective;
        g_ds.tap_only = 1;
    } else { g_ds = state; g_hd_semi = semi; g_hd_perspective = perspective; }
}
/* Only the OpenGL renderer knows it. For the others the bit never gets past the packet. */
static int g_palette_leave_out = -1;
uint16_t gr_palette_leave_out_bit(void) {
    return g_palette_leave_out >= 0 && g_effective == GR_BACKEND_OPENGL ? PSX_MOD_PALETTE_LEAVE_OUT_PAGE : 0;
}
int psx_mod_set_palette_leave_out(int index) {
    g_palette_leave_out = index >= 0 && index < 256 ? index : -1;
    if (g_effective != GR_BACKEND_OPENGL) return 0;
    gl_renderer_set_palette_leave_out(g_palette_leave_out);
    return 1;
}
static void hd_observe_triangle(int x0,int y0,int u0,int v0,int x1,int y1,int u1,int v1,
    int x2,int y2,int u2,int v2,uint16_t cx,uint16_t cy,uint16_t tp) {
    if (g_effective == GR_BACKEND_OPENGL || !gpu_hd_textures_dump_enabled()) return;
    if (g_effective == GR_BACKEND_VULKAN) g_b->vram_read(0,0);
    int limits[4], xs[3]={x0,x1,x2},ys[3]={y0,y1,y2},us[3]={u0,u1,u2},vs[3]={v0,v1,v2};
    if (g_hd_perspective) psx_uv_tri_world_limits(us,vs,limits);
    else psx_uv_tri_limits(xs,ys,us,vs,limits);
    gpu_hd_textures_observe_draw(tp,cx,cy,limits,g_hd_texture_window,g_hd_semi);
}
static void hd_observe_rect(int u0,int v0,int u1,int v1,uint16_t cx,uint16_t cy,uint16_t tp) {
    if (g_effective == GR_BACKEND_OPENGL || !gpu_hd_textures_dump_enabled()) return;
    if (g_effective == GR_BACKEND_VULKAN) g_b->vram_read(0,0);
    int limits[4]; psx_uv_rect_limits(u0,v0,u1,v1,limits);
    gpu_hd_textures_observe_draw(tp,cx,cy,limits,g_hd_texture_window,g_hd_semi);
}

/* A backend that replays commands on another thread (the GL render thread)
 * owns its VRAM copy there, so residency changes travel with its commands. */
static void hd_note(int op, int x, int y, int w, int h, const uint16_t *words) {
    if (!gpu_hd_textures_active()) return;
    if (g_b->hd_texture_note) { g_b->hd_texture_note(op, x, y, w, h, 0, 0); return; }
    if (op == GR_HD_NOTE_TRACK_UPLOAD) gpu_hd_textures_track_upload(x, y, w, h, words);
    else if (op == GR_HD_NOTE_BEGIN_UPLOAD) gpu_hd_textures_begin_upload(x, y, w, h);
    else gpu_hd_textures_invalidate(x, y, w, h);
}

/* Residency describes guest native words, so any draw/copy which can touch
 * an upload ends its identity. Run after submission: an overlapping texture
 * draw must resolve its source before the destination invalidates it. The
 * coordinates of every gr_draw_* call include the draw offset already. */
static void hd_invalidate_draw(int x0, int y0, int x1, int y1) {
    int ax0, ay0, ax1, ay1;
    if (g_kept_count) {
        const int *a = g_ds.area;
        const int kx0 = x0 > a[0] ? x0 : a[0], ky0 = y0 > a[1] ? y0 : a[1];
        const int kx1 = x1 < a[2] ? x1 : a[2], ky1 = y1 < a[3] ? y1 : a[3];
        if (kx0 <= kx1 && ky0 <= ky1) kept_written(kx0, ky0, kx1 - kx0 + 1, ky1 - ky0 + 1);
    }
    if (!gpu_hd_textures_active()) return;
    g_b->get_draw_area(&ax0, &ay0, &ax1, &ay1);
    if (x0 < ax0) x0 = ax0; if (x1 > ax1) x1 = ax1;
    if (y0 < ay0) y0 = ay0; if (y1 > ay1) y1 = ay1;
    if (x0 <= x1 && y0 <= y1)
        hd_note(GR_HD_NOTE_INVALIDATE, x0, y0, x1 - x0 + 1, y1 - y0 + 1, NULL);
}
static void hd_invalidate_triangle(int x0, int y0, int x1, int y1, int x2, int y2) {
    int xmin = x0, xmax = x0, ymin = y0, ymax = y0;
    if (x1 < xmin) xmin = x1; if (x2 < xmin) xmin = x2;
    if (x1 > xmax) xmax = x1; if (x2 > xmax) xmax = x2;
    if (y1 < ymin) ymin = y1; if (y2 < ymin) ymin = y2;
    if (y1 > ymax) ymax = y1; if (y2 > ymax) ymax = y2;
    hd_invalidate_draw(xmin, ymin, xmax, ymax);
}

void gr_set_backend(GrBackend backend) {
    gr_wide_forget_kept();
    if (g_record_stop) g_record_stop();   /* a recording covers one backend */
    if (backend == GR_BACKEND_OPENGL) {
        const GpuRenderBackend *gl = gl_backend_get();
        if (gl) {
            g_b = gl;
            g_effective = GR_BACKEND_OPENGL;
            fprintf(stdout, "psxrecomp: renderer = opengl (%s)\n", gl->name);
            return;
        }
        fprintf(stdout, "psxrecomp: renderer = opengl requested but unavailable "
                        "— falling back to software\n");
    } else if (backend == GR_BACKEND_VULKAN) {
        const GpuRenderBackend *vk = vk_backend_get();
        if (vk) {
            g_b = vk;
            g_effective = GR_BACKEND_VULKAN;
            fprintf(stdout, "psxrecomp: renderer = vulkan (%s)\n", vk->name);
            return;
        }
        fprintf(stdout, "psxrecomp: renderer = vulkan requested but unavailable "
                        "— falling back to software\n");
    }
    g_b = &SW_BACKEND;
    g_effective = GR_BACKEND_SOFTWARE;
}

GrBackend gr_backend(void) { return g_effective; }

/* Re-fetch the OpenGL table after the render thread starts or stops
 * (gl_backend_get then returns the recording table, or the direct one). The
 * effective backend does not change. */
void gr_refresh_backend(void) {
    if (g_effective == GR_BACKEND_OPENGL) {
        const GpuRenderBackend *gl = gl_backend_get();
        if (gl) g_b = gl;
    }
}

/* ---- Dispatch wrappers (one line each; forward to the active backend) ---- */
void gr_init(uint16_t *vram)                         { gpu_hd_textures_set_vram(vram); g_b->init(vram); memset(&g_ds, 0, sizeof g_ds); g_hd_texture_window = 0; g_hd_semi = g_hd_perspective = 0; gr_wide_forget_kept(); }
void gr_set_scale(int scale)                         { g_b->set_scale(scale); }
int  gr_scale(void)                                  { return g_b->scale(); }
void gr_set_texture_filter(int bilinear)             { g_b->set_texture_filter(bilinear); }
int  gr_texture_filter(void)                         { return g_b->texture_filter(); }
void gr_set_semi_transparency(int e, int m)          { if (!g_ds.tap_only) g_b->set_semi_transparency(e, m); g_hd_semi=e; g_ds.semi=e; g_ds.semi_mode=m; }
void gr_set_mask_bits(int s, int c)                  { g_b->set_mask_bits(s, c); g_ds.breaks += !g_ds.mask_check != !c; g_ds.mask_set=s; g_ds.mask_check=c; }
void gr_set_texture_window(uint32_t raw)             { g_b->set_texture_window(raw); g_hd_texture_window=raw; g_ds.texture_window=raw; }
void gr_set_color_modulation(int r, int g, int b, int raw) { if (!g_ds.tap_only) g_b->set_color_modulation(r, g, b, raw); g_ds.mod_r=r; g_ds.mod_g=g; g_ds.mod_b=b; g_ds.mod_raw=raw; }
void gr_set_precise_triangle(int enabled, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                             int32_t x2, int32_t y2) {
    g_ds.precise = enabled;
    if (enabled) {
        const int32_t xy[6] = { x0, y0, x1, y1, x2, y2 };
        memcpy(g_ds.precise_xy, xy, sizeof xy);
    }
    if (g_b->set_precise_triangle && !g_ds.tap_only)
        g_b->set_precise_triangle(enabled, x0, y0, x1, y1, x2, y2);
}
void gr_set_perspective_triangle(int enabled, float q0, float q1, float q2) {
    g_hd_perspective = enabled && q0 > 0 && q1 > 0 && q2 > 0;
    g_ds.perspective = enabled; g_ds.q[0] = q0; g_ds.q[1] = q1; g_ds.q[2] = q2;
    if (g_b->set_perspective_triangle && !g_ds.tap_only)
        g_b->set_perspective_triangle(enabled, q0, q1, q2);
}
void gr_set_dither(int enabled) {
    g_ds.dither = enabled;
    if (g_b->set_dither) g_b->set_dither(enabled);
}
void gr_set_depth_triangle(int enabled, float z0, float z1, float z2) {
    g_ds.depth = enabled && z0 > 0 && z1 > 0 && z2 > 0;
    g_ds.z[0] = z0; g_ds.z[1] = z1; g_ds.z[2] = z2;
    if (g_b->set_depth_triangle && !g_ds.tap_only)
        g_b->set_depth_triangle(enabled, z0, z1, z2);
}
void gr_fill_rect(int x, int y, int w, int h, uint16_t c)  { if (g_tap) g_tap->fill(&g_ds, x, y, w, h, c); g_b->fill_rect(x, y, w, h, c); kept_written(x, y, w, h); hd_note(GR_HD_NOTE_INVALIDATE, x, y, w, h, NULL); }
static void copy_rect(int sx, int sy, int dx, int dy, int w, int h) {
    if (!gpu_hd_textures_active()) { g_b->copy_rect(sx, sy, dx, dy, w, h); return; }
    if (g_b->hd_texture_note) {
        /* Pre/post copy observations against the backend's own VRAM. */
        g_b->hd_texture_note(GR_HD_NOTE_BEGIN_COPY, dx, dy, w, h, sx, sy);
        g_b->copy_rect(sx, sy, dx, dy, w, h);
        g_b->hd_texture_note(GR_HD_NOTE_END_COPY, 0, 0, 0, 0, 0, 0);
        return;
    }
    if (g_effective == GR_BACKEND_VULKAN) g_b->vram_read(0,0);
    gpu_hd_textures_begin_copy(sx,sy,dx,dy,w,h);
    g_b->copy_rect(sx, sy, dx, dy, w, h);
    if (g_effective == GR_BACKEND_VULKAN) g_b->vram_read(0,0);
    gpu_hd_textures_end_copy();
}
void gr_copy_rect(int sx, int sy, int dx, int dy, int w, int h) {
    /* Onto itself: the same picture, and the same words unless they get bit 15. */
    const int moves = sx != dx || sy != dy, changes = moves || g_ds.mask_set;
    if (g_tap && changes) g_tap->vram(dx, dy, w, h, 0);
    copy_rect(sx, sy, dx, dy, w, h);
    if (moves) kept_written(dx, dy, w, h);
    if (g_tap && changes) g_tap->vram(dx, dy, w, h, 1);
}
static void tap_triangle(int x0, int y0, int x1, int y1, int x2, int y2, const int *u, const int *v,
                         uint32_t c0, uint32_t c1, uint32_t c2, int gouraud,
                         uint16_t clut_x, uint16_t clut_y, uint16_t texpage, int raw) {
    const int x[3] = { x0, x1, x2 }, y[3] = { y0, y1, y2 };
    const uint32_t c[3] = { c0, c1, c2 };
    g_tap->triangle(&g_ds, x, y, u, v, c, gouraud, clut_x, clut_y, texpage, raw);
}
void gr_draw_flat_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
    if (g_tap) tap_triangle(x0, y0, x1, y1, x2, y2, NULL, NULL,
                            tap_555(c), tap_555(c), tap_555(c), 0, 0, 0, 0, 0);
    tap_consumed();
    if (g_ds.tap_only) return;
    g_b->draw_flat_triangle(x0, y0, x1, y1, x2, y2, c);
    hd_invalidate_triangle(x0, y0, x1, y1, x2, y2);
    g_hd_perspective = 0;
}
void gr_draw_gouraud_triangle(int x0, int y0, uint32_t c0, int x1, int y1, uint32_t c1,
                              int x2, int y2, uint32_t c2) {
    if (g_tap) tap_triangle(x0, y0, x1, y1, x2, y2, NULL, NULL, c0, c1, c2, 1, 0, 0, 0, 0);
    tap_consumed();
    if (g_ds.tap_only) return;
    g_b->draw_gouraud_triangle(x0, y0, c0, x1, y1, c1, x2, y2, c2);
    hd_invalidate_triangle(x0, y0, x1, y1, x2, y2);
    g_hd_perspective = 0;
}
void gr_draw_textured_triangle(int x0, int y0, int u0, int v0, int x1, int y1, int u1, int v1,
                               int x2, int y2, int u2, int v2,
                               uint16_t clut_x, uint16_t clut_y, uint16_t texpage) {
    if (g_tap) {
        const int u[3] = { u0, u1, u2 }, v[3] = { v0, v1, v2 };
        const uint32_t c = tap_mod();
        tap_triangle(x0, y0, x1, y1, x2, y2, u, v, c, c, c, 0, clut_x, clut_y, texpage, g_ds.mod_raw);
    }
    tap_consumed();
    if (g_ds.tap_only) return;
    hd_observe_triangle(x0,y0,u0,v0,x1,y1,u1,v1,x2,y2,u2,v2,clut_x,clut_y,texpage);
    g_b->draw_textured_triangle(x0, y0, u0, v0, x1, y1, u1, v1, x2, y2, u2, v2,
                                clut_x, clut_y, texpage);
    hd_invalidate_triangle(x0, y0, x1, y1, x2, y2);
    g_hd_perspective = 0;
}
void gr_draw_shaded_textured_triangle(int x0, int y0, int u0, int v0, uint32_t c0,
                                      int x1, int y1, int u1, int v1, uint32_t c1,
                                      int x2, int y2, int u2, int v2, uint32_t c2,
                                      uint16_t clut_x, uint16_t clut_y,
                                      uint16_t texpage, int raw) {
    if (g_tap) {
        const int u[3] = { u0, u1, u2 }, v[3] = { v0, v1, v2 };
        tap_triangle(x0, y0, x1, y1, x2, y2, u, v, c0, c1, c2, 1, clut_x, clut_y, texpage, raw);
    }
    tap_consumed();
    if (g_ds.tap_only) return;
    hd_observe_triangle(x0,y0,u0,v0,x1,y1,u1,v1,x2,y2,u2,v2,clut_x,clut_y,texpage);
    g_b->draw_shaded_textured_triangle(x0, y0, u0, v0, c0, x1, y1, u1, v1, c1,
                                       x2, y2, u2, v2, c2, clut_x, clut_y, texpage, raw);
    hd_invalidate_triangle(x0, y0, x1, y1, x2, y2);
    g_hd_perspective = 0;
}
void gr_draw_flat_rect(int x, int y, int w, int h, uint16_t c) { if (g_tap) g_tap->rect(&g_ds, x, y, w, h, NULL, tap_555(c), 0, 0, 0); if (g_ds.tap_only) return; g_b->draw_flat_rect(x, y, w, h, c); if (w > 0 && h > 0) hd_invalidate_draw(x,y,x+w-1,y+h-1); }
void gr_draw_textured_rect(int x, int y, int w, int h, int u, int v,
                           uint16_t clut_x, uint16_t clut_y, uint16_t texpage) {
    if (g_tap) {
        const int uv[4] = { u, v, u + w, v + h };
        g_tap->rect(&g_ds, x, y, w, h, uv, tap_mod(), clut_x, clut_y, texpage);
    }
    if (g_ds.tap_only) return;
    hd_observe_rect(u,v,u+w,v+h,clut_x,clut_y,texpage);
    g_b->draw_textured_rect(x, y, w, h, u, v, clut_x, clut_y, texpage);
    if (w > 0 && h > 0) hd_invalidate_draw(x,y,x+w-1,y+h-1);
}
void gr_draw_textured_rect_scaled(int x, int y, int w, int h, int u0, int v0, int u1, int v1,
                                  uint16_t clut_x, uint16_t clut_y, uint16_t texpage) {
    if (g_tap) {
        const int uv[4] = { u0, v0, u1, v1 };
        g_tap->rect(&g_ds, x, y, w, h, uv, tap_mod(), clut_x, clut_y, texpage);
    }
    if (g_ds.tap_only) return;
    hd_observe_rect(u0,v0,u1,v1,clut_x,clut_y,texpage);
    g_b->draw_textured_rect_scaled(x, y, w, h, u0, v0, u1, v1, clut_x, clut_y, texpage);
    if (w > 0 && h > 0) hd_invalidate_draw(x,y,x+w-1,y+h-1);
}
void gr_draw_line(int x0, int y0, int x1, int y1, uint16_t c) { if (g_tap) g_tap->line(&g_ds, x0, y0, tap_555(c), x1, y1, tap_555(c), 0); if (g_ds.tap_only) return; g_b->draw_line(x0, y0, x1, y1, c); hd_invalidate_triangle(x0,y0,x1,y1,x1,y1); }
void gr_draw_shaded_line(int x0, int y0, uint32_t c0, int x1, int y1, uint32_t c1) {
    if (g_tap) g_tap->line(&g_ds, x0, y0, c0, x1, y1, c1, 1);
    if (g_ds.tap_only) return;
    g_b->draw_shaded_line(x0, y0, c0, x1, y1, c1);
    hd_invalidate_triangle(x0,y0,x1,y1,x1,y1);
}
int gr_render_display(uint32_t *o, int p, int dx, int dy, int dw, int dh) {
    return g_b->render_display(o, p, dx, dy, dw, dh);
}
int gr_render_display_hires(uint32_t *o, int p, int dx, int dy, int dw, int dh) {
    return g_b->render_display_hires(o, p, dx, dy, dw, dh);
}
void gr_vram_upload_begin(int x, int y, int w, int h) {
    if (g_b->vram_upload_open) g_b->vram_upload_open(1);
    hd_note(GR_HD_NOTE_BEGIN_UPLOAD, x, y, w, h, NULL);
}
void gr_vram_upload_commit(int x, int y, int w, int h, const uint16_t *d) {
    gr_vram_transfer_in(x, y, w, h, d);
    if (g_b->vram_upload_open) g_b->vram_upload_open(0);
}
void gr_vram_upload_set_open(int open) { if (g_b->vram_upload_open) g_b->vram_upload_open(open ? 1 : 0); }
void gr_vram_write(int x, int y, uint16_t pixel)     { if (g_tap) g_tap->vram(x, y, 1, 1, 0); g_b->vram_write(x, y, pixel); kept_written(x, y, 1, 1); hd_note(GR_HD_NOTE_INVALIDATE, x, y, 1, 1, NULL); if (g_tap) g_tap->vram(x, y, 1, 1, 1); }
uint16_t gr_vram_read(int x, int y)                  { return g_b->vram_read(x, y); }
void gr_vram_transfer_in(int x, int y, int w, int h, const uint16_t *d)  { if (g_tap) g_tap->vram(x, y, w, h, 0); g_b->vram_transfer_in(x, y, w, h, d); kept_written(x, y, w, h); hd_note(GR_HD_NOTE_TRACK_UPLOAD, x, y, w, h, d);
    if (g_effective == GR_BACKEND_OPENGL && gpu_hd_textures_active())
        gpu_hd_textures_ask_palettes(x, y, w, h, d, g_b->hd_palette_note ? g_b->hd_palette_note : gpu_hd_textures_set_palette_original);
    if (g_tap) g_tap->vram(x, y, w, h, 1); }
void gr_vram_transfer_out(int x, int y, int w, int h, uint16_t *d)       { g_b->vram_transfer_out(x, y, w, h, d); }
void gr_set_draw_area(int x1, int y1, int x2, int y2) {
    g_b->set_draw_area(x1, y1, x2, y2);
    g_ds.area_changes += g_ds.area[0] != x1 || g_ds.area[1] != y1 || g_ds.area[2] != x2 || g_ds.area[3] != y2;
    ++g_ds.breaks;
    g_ds.area[0] = x1; g_ds.area[1] = y1; g_ds.area[2] = x2; g_ds.area[3] = y2;
}
void gr_get_draw_area(int *x1, int *y1, int *x2, int *y2) { g_b->get_draw_area(x1, y1, x2, y2); }
void gr_set_draw_offset(int x, int y)                { g_b->set_draw_offset(x, y); ++g_ds.breaks; }

/* Native-wide compositor — present only on backends that supply it. */
int  gr_wide_supported(void) { return g_b->render_wide_display != 0; }
void gr_wide_configure(int wide_w, int offset) {
    if (g_ds.wide_width != wide_w) gr_wide_forget_kept();
    g_ds.wide_width = wide_w; g_ds.wide_offset = offset;
    if (g_b->wide_configure) g_b->wide_configure(wide_w, offset);
}
void gr_wide_set_view(int enabled, int shift, int pad_left, int pad_right) {
    g_ds.breaks += g_ds.view_enabled != enabled || g_ds.view_shift != shift ||
                   g_ds.view_pad_left != pad_left || g_ds.view_pad_right != pad_right;
    g_ds.view_enabled = enabled; g_ds.view_shift = shift;
    g_ds.view_pad_left = pad_left; g_ds.view_pad_right = pad_right;
    if (g_b->wide_set_view) g_b->wide_set_view(enabled, shift, pad_left, pad_right);
}
void gr_wide_set_target(int base_x) {
    g_ds.wide_target = 1; g_ds.wide_base = base_x; ++g_ds.breaks;
    if (g_b->wide_set_target) g_b->wide_set_target(base_x);
}
void gr_wide_disable_target(void) {
    g_ds.wide_target = 0; ++g_ds.breaks;
    if (g_b->wide_disable_target) g_b->wide_disable_target();
}
void gr_wide_clear(int base_x, int y, int h, uint16_t color) {
    if (g_tap) g_tap->wide_clear(&g_ds, base_x, y, h, color, 4);
    if (g_b->wide_clear) g_b->wide_clear(base_x, y, h, color);
}
void gr_wide_clear_margins(int base_x, int y, int h, uint16_t color, int sides) {
    if (g_tap) g_tap->wide_clear(&g_ds, base_x, y, h, color, sides & 3);
    if (g_b->wide_clear_margins)
        g_b->wide_clear_margins(base_x, y, h, color, sides);
}
void gr_wide_feedback_rect(int src_base, const WsFeedbackCopy *c, int r, int g, int b, int raw, int semi) {
    if (g_tap) g_tap->wide_feedback(&g_ds, src_base, c, (uint32_t)(r | g << 8 | b << 16), raw, semi);
    if (g_b->wide_feedback_rect) g_b->wide_feedback_rect(src_base, c, r, g, b, raw, semi);
}
void gr_wide_keep(int base, int width, int src_x, int src_y, int dst_x, int dst_y, int w, int h) {
    if (!g_b->wide_keep || g_ds.wide_width <= 0) return;
    for (int right = 0; right < 2; ++right) {
        WsKeptSide e;
        int32_t from[4];
        if (!ws_kept_from_copy(&e, right, base, width, g_ds.wide_offset + g_ds.view_shift, g_ds.wide_width,
                               src_x, src_y, dst_x, dst_y, w, h, KEPT_VRAM_W, KEPT_VRAM_H, from)) continue;
        const int slot = ws_kept_slot(g_kept);
        g_kept_count += !g_kept[slot].w;
        e.age = ++g_kept_age;
        g_kept[slot] = e;
        if (g_tap) g_tap->wide_keep(GR_WIDE_KEPT(slot));
        g_b->wide_keep(slot, base, from[0], from[1], from[2], from[3]);
    }
}
void gr_wide_feedback_side(int src_base, int right, int edge_x, const WsFeedbackCopy *c,
                           int r, int g, int b, int raw, int semi) {
    WsFeedbackCopy all = *c;
    all.from = 0; all.to = KEPT_VRAM_H;
    if (!ws_feedback_seen(&all, 0, KEPT_VRAM_H)) return;
    while (all.from < all.to) {
        const int slot = g_kept_count ? ws_kept_next(g_kept, right, edge_x, all.from, all.to - all.from) : -1;
        const WsKeptSide *e = slot >= 0 ? &g_kept[slot] : NULL;
        const int next = !e ? all.to : e->y > all.from ? e->y : e->y + e->h;
        WsFeedbackCopy part = all;
        if (part.to > next) part.to = next;
        if (e && e->y <= all.from) {
            part.src_x += e->to_x; part.src_y += e->to_y; part.from += e->to_y; part.to += e->to_y;
            if (ws_feedback_rect_cut(&part.src_x, &part.dst_x, &part.w, e->cols))
                gr_wide_feedback_rect(GR_WIDE_KEPT(slot), &part, r, g, b, raw, semi);
        } else if (src_base >= 0) gr_wide_feedback_rect(src_base, &part, r, g, b, raw, semi);
        all.from = next;
    }
}
int gr_render_wide_display(uint32_t *out, int pitch, int base_x,
                           int disp_y, int disp_h) {
    if (g_b->render_wide_display)
        return g_b->render_wide_display(out, pitch, base_x, disp_y, disp_h);
    return 0;
}
int gr_wide_dump_full(uint32_t *out, int cap_pixels, int *ow, int *oh, int base_x) {
    if (g_b->wide_dump_full)
        return g_b->wide_dump_full(out, cap_pixels, ow, oh, base_x);
    return 0;
}

/* GP1 display registers are already updated by the caller. */
void gr_display_mode_changed(void) {
    if (g_b->display_mode_changed) g_b->display_mode_changed();
}
