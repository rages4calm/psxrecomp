#ifndef PSX_GPU_RENDER_H
#define PSX_GPU_RENDER_H

/* Renderer facade.  gpu.c (command processing) and main.cpp (present) call
 * these gr_* entry points instead of a specific backend.  The facade
 * dispatches to a selected backend: the software rasterizer (gpu_sw_renderer.c,
 * the default + fallback) or a hardware OpenGL backend (gpu_gl_renderer.c).
 *
 * The gr_* signatures mirror the software renderer's interface exactly, so a
 * backend is just a table of the same functions.  Select the backend with
 * gr_set_backend() BEFORE gr_init(); gr_backend() reports the EFFECTIVE backend
 * (a requested backend that fails to initialize falls back to software). */

#include <stdint.h>
#include "ws_feedback_rect.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GR_BACKEND_SOFTWARE = 0,
    GR_BACKEND_OPENGL   = 1,
    GR_BACKEND_VULKAN   = 2
} GrBackend;

void      gr_set_backend(GrBackend backend);  /* call before gr_init() */
GrBackend gr_backend(void);                   /* effective backend after init */
void      gr_refresh_backend(void);           /* re-fetch the GL table (render thread) */

/* Lifecycle / global state */
void gr_init(uint16_t *vram);
/* Call right after the GP1(08h) display-mode registers change, before any
 * later GP0 command. Optional backend transition work (GL 15/24-bit VRAM
 * ownership); software keeps no deferred state. */
void gr_display_mode_changed(void);
void gr_set_scale(int scale);
int  gr_scale(void);
/* psx_mod_set_palette_leave_out(): the bit of a packet's page word that means something now, 0 = none. */
uint16_t gr_palette_leave_out_bit(void);

/* Compile-time ceiling for the OpenGL backend's internal-resolution scale. The
 * effective scale is decided at GL context init from the driver's size limits
 * and a memory budget (gl_scale_limits.h), so this is only an upper bound.
 * Software and Vulkan stay at SW_MAX_INTERNAL_SCALE (4). */
#define GL_MAX_INTERNAL_SCALE 32
void gr_set_texture_filter(int bilinear);
int  gr_texture_filter(void);

/* Per-primitive draw state */
void gr_set_semi_transparency(int enabled, int mode);
void gr_set_mask_bits(int set_bit, int check_bit);
void gr_set_texture_window(uint32_t raw);
void gr_set_color_modulation(int r, int g, int b, int raw_texture);

/* Sub-pixel vertex override for the NEXT triangle ([video] geometry_correction).
 * x/y are signed 16.16 screen coordinates carrying the projection fraction the
 * GTE discarded; the integer positions still passed to gr_draw_*_triangle
 * remain authoritative for anything that must stay faithful (dirty-rect
 * tracking, the software path's native VRAM write). enabled == 0 clears the
 * override. Backends that do not implement it ignore the call, so the integer
 * path is what they draw. The override is consumed by the next triangle. */
void gr_set_precise_triangle(int enabled,
                             int32_t x0, int32_t y0,
                             int32_t x1, int32_t y1,
                             int32_t x2, int32_t y2);
/* Perspective-correct UV weights for the NEXT triangle ([video]
 * perspective_texturing). q[i] is the normalized 1/z homogeneous weight at
 * vertex i. enabled == 0 restores the PS1's affine UV interpolation. */
void gr_set_perspective_triangle(int enabled, float q0, float q1, float q2);
/* GP0(E1h) bit 9 (dither enable). Only a backend with [video] dithering
 * implements it; the default renderers stay true colour. */
void gr_set_dither(int enabled);
/* PGXP depth for the NEXT triangle (docs/ENHANCEMENTS.md G1.14): the GTE SZ
 * of each vertex (1..65535), taken from validated dataflow shadows. Only a
 * backend with a PGXP depth buffer / perspective-correct colour uses it;
 * enabled == 0 (every 2D or unproven polygon) keeps the faithful path. */
void gr_set_depth_triangle(int enabled, float z0, float z1, float z2);

/* Primitives */
void gr_fill_rect(int x, int y, int w, int h, uint16_t color);
void gr_copy_rect(int src_x, int src_y, int dst_x, int dst_y, int w, int h);
void gr_draw_flat_triangle(int x0, int y0, int x1, int y1, int x2, int y2,
                           uint16_t color);
/* Gouraud colours (triangles and shaded lines) are the command's 24-bit
 * 0x00BBGGRR words, as for gr_draw_shaded_textured_triangle: the GPU
 * interpolates the 8-bit channels and only then dithers and truncates each
 * pixel to 5 bits. */
void gr_draw_gouraud_triangle(int x0, int y0, uint32_t c0,
                              int x1, int y1, uint32_t c1,
                              int x2, int y2, uint32_t c2);
void gr_draw_textured_triangle(int x0, int y0, int u0, int v0,
                               int x1, int y1, int u1, int v1,
                               int x2, int y2, int u2, int v2,
                               uint16_t clut_x, uint16_t clut_y,
                               uint16_t texpage);
void gr_draw_shaded_textured_triangle(int x0, int y0, int u0, int v0,
                                      uint32_t color0,
                                      int x1, int y1, int u1, int v1,
                                      uint32_t color1,
                                      int x2, int y2, int u2, int v2,
                                      uint32_t color2,
                                      uint16_t clut_x, uint16_t clut_y,
                                      uint16_t texpage, int raw_texture);
void gr_draw_flat_rect(int x, int y, int w, int h, uint16_t color);
void gr_draw_textured_rect(int x, int y, int w, int h,
                           int u, int v,
                           uint16_t clut_x, uint16_t clut_y,
                           uint16_t texpage);
void gr_draw_textured_rect_scaled(int x, int y, int w, int h,
                                  int u0, int v0, int u1, int v1,
                                  uint16_t clut_x, uint16_t clut_y,
                                  uint16_t texpage);
void gr_draw_line(int x0, int y0, int x1, int y1, uint16_t color);
void gr_draw_shaded_line(int x0, int y0, uint32_t c0,
                         int x1, int y1, uint32_t c1);

/* Display readout (present path) */
int gr_render_display(uint32_t *out_pixels, int out_pitch,
                      int disp_x, int disp_y, int disp_w, int disp_h);
int gr_render_display_hires(uint32_t *out_pixels, int out_pitch,
                            int disp_x, int disp_y, int disp_w, int disp_h);

/* VRAM transfers */
/* A0 header invalidation precedes payload writes; an interrupted transfer
 * cannot leave a prior immutable texture identity resident. */
void gr_vram_upload_begin(int x, int y, int w, int h);
/* The A0 payload is complete: hand the staged words to the renderer and end
 * the open upload. */
void gr_vram_upload_commit(int x, int y, int w, int h, const uint16_t *data);
/* gpu.c's GP0 state says whether an A0 payload is still streaming into its
 * array: GP1(01h) aborts one, a savestate load can restore one. */
void gr_vram_upload_set_open(int open);
void gr_vram_write(int x, int y, uint16_t pixel);
uint16_t gr_vram_read(int x, int y);
void gr_vram_transfer_in(int x, int y, int w, int h, const uint16_t *data);
void gr_vram_transfer_out(int x, int y, int w, int h, uint16_t *data);

/* Draw area / offset */
void gr_set_draw_area(int x1, int y1, int x2, int y2);
void gr_get_draw_area(int *x1, int *y1, int *x2, int *y2);
void gr_set_draw_offset(int x, int y);

/* Native-wide compositor. gr_wide_supported() reports whether the active
 * backend implements it; if not, the others are no-ops and the caller keeps
 * the canonical present path. */
int  gr_wide_supported(void);
void gr_wide_configure(int wide_w, int offset);
/* Presentation-only origin and padding, independent of the symmetric budget.
 * enabled also forbids reusing the canonical center: HUD and world may use
 * different origins. Backends must flush queued draws before changing this. */
void gr_wide_set_view(int enabled, int shift, int pad_left, int pad_right);
void gr_wide_set_target(int base_x);
void gr_wide_disable_target(void);
void gr_wide_clear(int base_x, int y, int h, uint16_t color);
/* sides: bit 0 = left synthetic margin, bit 1 = right. */
void gr_wide_clear_margins(int base_x, int y, int h, uint16_t color, int sides);
/* Draws a 15-bit framebuffer copy into the current wide surface only, sampling
 * the wide surface of src_base (VRAM coordinates; x may lie in a band). semi
 * is the PS1 mode 0..3 or -1 for opaque. */
void gr_wide_feedback_rect(int src_base, const WsFeedbackCopy *c, int r, int g, int b, int raw, int semi);
/* A picture stored in VRAM and shown again later (ws_kept_sides.h). gr_wide_keep
 * goes after the gr_copy_rect that took columns out of the framebuffer at base,
 * width columns wide. gr_wide_feedback_side is gr_wide_feedback_rect for one
 * margin of a sprite that may show the stored picture: edge_x is the VRAM column
 * it draws beside the margin, c continues from there (its from and to are set
 * here). Rows nothing was kept for come from src_base as before, or stay where
 * that is -1. */
void gr_wide_keep(int base, int width, int src_x, int src_y, int dst_x, int dst_y, int w, int h);
void gr_wide_feedback_side(int src_base, int right, int edge_x, const WsFeedbackCopy *c,
                           int r, int g, int b, int raw, int semi);
void gr_wide_forget_kept(void);
/* What such a margin is called where gr_wide_feedback_rect takes a framebuffer;
 * its source coordinates are then the kept image's own. */
#define GR_WIDE_KEPT(slot) (-2 - (slot))
int  gr_wide_dump_full(uint32_t *out, int cap_pixels, int *ow, int *oh, int base_x);
int  gr_render_wide_display(uint32_t *out, int pitch, int base_x,
                            int disp_y, int disp_h);

/* ---- Draw tap -----------------------------------------------------------
 * An optional observer of the draws and VRAM changes that reach the facade
 * (presentation_list.c records the draw list through it). NULL (the default)
 * costs one test per call. The tap runs before the backend, on the emulation
 * thread, sees positions with the draw offset already added, and must not call
 * a gr_* drawing entry point. vram and copy are also called after the change. */
typedef struct GrDrawState {
    int semi, semi_mode, mask_set, mask_check, dither;
    uint32_t texture_window;
    int mod_r, mod_g, mod_b, mod_raw;
    int precise;                     /* next triangle only: 16.16 positions */
    int32_t precise_xy[6];
    int perspective;                 /* next triangle only */
    float q[3];
    int depth;                       /* next triangle only: gr_set_depth_triangle */
    float z[3];
    uint32_t area_changes;           /* counts new drawing areas */
    uint32_t breaks;                 /* counts calls that end a run of queued triangles */
    int area[4];                     /* x1, y1, x2, y2 inclusive */
    int wide_width, wide_offset;     /* 0 = no native-wide surface */
    int wide_target;                 /* a wide surface is the mirror target */
    int wide_base;
    int view_enabled, view_shift, view_pad_left, view_pad_right;
    int tap_only;                    /* the native renderer does not get this draw */
} GrDrawState;
typedef struct GrDrawTap {
    /* uv is NULL for an untextured triangle; colours are 0x00BBGGRR (texture
     * modulation when textured). */
    void (*triangle)(const GrDrawState *s, const int x[3], const int y[3],
                     const int *u, const int *v, const uint32_t c[3], int gouraud,
                     uint16_t clut_x, uint16_t clut_y, uint16_t texpage, int raw);
    /* uv is {u0, v0, u1, v1}, NULL for a flat rectangle. */
    void (*rect)(const GrDrawState *s, int x, int y, int w, int h, const int *uv,
                 uint32_t c, uint16_t clut_x, uint16_t clut_y, uint16_t texpage);
    void (*line)(const GrDrawState *s, int x0, int y0, uint32_t c0,
                 int x1, int y1, uint32_t c1, int gouraud);
    void (*fill)(const GrDrawState *s, int x, int y, int w, int h, uint16_t color);
    /* sides: bit 0 left margin, bit 1 right margin, 4 = the full width. */
    void (*wide_clear)(const GrDrawState *s, int base_x, int y, int h,
                       uint16_t color, int sides);
    void (*vram)(int x, int y, int w, int h, int after);
    /* A draw the observer cannot reproduce from these calls. */
    void (*unsupported)(void);
    /* gr_wide_feedback_rect, after the rect it continues. */
    void (*wide_feedback)(const GrDrawState *s, int src_base, const WsFeedbackCopy *copy,
                          uint32_t c, int raw, int semi);
    /* The kept margin src_base = GR_WIDE_KEPT(slot) is about to change. */
    void (*wide_keep)(int src_base);
} GrDrawTap;
void gr_set_draw_tap(const GrDrawTap *tap);
/* While on, triangles, rectangles and lines and the state set for them reach
 * the tap only: the backend, VRAM and the state after it are as if they had
 * never been sent. For what lies just beside the picture. */
void gr_set_tap_only(int on);
const GrDrawState *gr_draw_state(void);

/* ---- Backend vtable -----------------------------------------------------
 * A backend supplies the same set of functions.  gpu_gl_renderer.c (Phase 2)
 * provides gl_backend_get(); until it does, requesting OpenGL falls back to
 * software.  Members mirror the gr_* / sw_* signatures 1:1. */
typedef struct GpuRenderBackend {
    const char *name;
    void (*init)(uint16_t *vram);
    void (*set_scale)(int scale);
    int  (*scale)(void);
    void (*set_texture_filter)(int bilinear);
    int  (*texture_filter)(void);
    void (*set_semi_transparency)(int enabled, int mode);
    void (*set_mask_bits)(int set_bit, int check_bit);
    void (*set_texture_window)(uint32_t raw);
    void (*set_color_modulation)(int r, int g, int b, int raw_texture);
    /* Optional (NULL = unsupported, facade no-ops): sub-pixel vertex override
     * and perspective UV weights for the next triangle. See gr_* above. */
    void (*set_precise_triangle)(int enabled,
                                 int32_t x0, int32_t y0,
                                 int32_t x1, int32_t y1,
                                 int32_t x2, int32_t y2);
    void (*set_perspective_triangle)(int enabled, float q0, float q1, float q2);
    void (*set_dither)(int enabled);   /* optional: GP0(E1h) bit 9 */
    void (*fill_rect)(int x, int y, int w, int h, uint16_t color);
    void (*copy_rect)(int src_x, int src_y, int dst_x, int dst_y, int w, int h);
    void (*draw_flat_triangle)(int x0, int y0, int x1, int y1, int x2, int y2,
                               uint16_t color);
    void (*draw_gouraud_triangle)(int x0, int y0, uint32_t c0,
                                  int x1, int y1, uint32_t c1,
                                  int x2, int y2, uint32_t c2);
    void (*draw_textured_triangle)(int x0, int y0, int u0, int v0,
                                   int x1, int y1, int u1, int v1,
                                   int x2, int y2, int u2, int v2,
                                   uint16_t clut_x, uint16_t clut_y,
                                   uint16_t texpage);
    void (*draw_shaded_textured_triangle)(int x0, int y0, int u0, int v0,
                                          uint32_t color0,
                                          int x1, int y1, int u1, int v1,
                                          uint32_t color1,
                                          int x2, int y2, int u2, int v2,
                                          uint32_t color2,
                                          uint16_t clut_x, uint16_t clut_y,
                                          uint16_t texpage, int raw_texture);
    void (*draw_flat_rect)(int x, int y, int w, int h, uint16_t color);
    void (*draw_textured_rect)(int x, int y, int w, int h, int u, int v,
                               uint16_t clut_x, uint16_t clut_y,
                               uint16_t texpage);
    void (*draw_textured_rect_scaled)(int x, int y, int w, int h,
                                      int u0, int v0, int u1, int v1,
                                      uint16_t clut_x, uint16_t clut_y,
                                      uint16_t texpage);
    void (*draw_line)(int x0, int y0, int x1, int y1, uint16_t color);
    void (*draw_shaded_line)(int x0, int y0, uint32_t c0,
                             int x1, int y1, uint32_t c1);
    int  (*render_display)(uint32_t *out, int pitch,
                           int dx, int dy, int dw, int dh);
    int  (*render_display_hires)(uint32_t *out, int pitch,
                                 int dx, int dy, int dw, int dh);
    void (*vram_write)(int x, int y, uint16_t pixel);
    uint16_t (*vram_read)(int x, int y);
    void (*vram_transfer_in)(int x, int y, int w, int h, const uint16_t *data);
    void (*vram_transfer_out)(int x, int y, int w, int h, uint16_t *data);
    void (*set_draw_area)(int x1, int y1, int x2, int y2);
    void (*get_draw_area)(int *x1, int *y1, int *x2, int *y2);
    void (*set_draw_offset)(int x, int y);
    /* Native-wide compositor (optional; NULL on backends without it — the
     * facade then reports gr_wide_supported() == 0 and the caller keeps the
     * canonical present). */
    void (*wide_configure)(int wide_w, int offset);
    void (*wide_set_view)(int enabled, int shift, int pad_left, int pad_right);
    void (*wide_set_target)(int base_x);
    void (*wide_disable_target)(void);
    void (*wide_clear)(int base_x, int y, int h, uint16_t color);
    void (*wide_clear_margins)(int base_x, int y, int h, uint16_t color, int sides);
    int  (*render_wide_display)(uint32_t *out, int pitch, int base_x,
                                int disp_y, int disp_h);
    /* Dump the ENTIRE wide compositor surface for base_x (all double-buffer
     * bands + both margins), g_wide_w x VRAM_H. Debug/inspection only; returns
     * pixel count, writes width/height to ow/oh. NULL if unsupported. */
    int  (*wide_dump_full)(uint32_t *out, int cap_pixels, int *ow, int *oh,
                           int base_x);
    /* Appended: PGXP per-vertex depth (gr_set_depth_triangle). NULL = none. */
    void (*set_depth_triangle)(int enabled, float z0, float z1, float z2);
    /* HD texture-pack residency (gpu_hd_textures.h) in command order with the
     * backend's own VRAM: op GR_HD_NOTE_*; sx/sy are the copy source for
     * GR_HD_NOTE_BEGIN_COPY. NULL = apply it immediately. */
    void (*hd_texture_note)(int op, int x, int y, int w, int h, int sx, int sy);
    /* A GP0(A0) payload is (1) or is no longer (0) streaming into gpu.c's
     * array, whatever the HD state. NULL = the backend does not care. */
    void (*vram_upload_open)(int open);
    /* Appended: gr_wide_feedback_rect. NULL = the bands keep no feedback. */
    void (*wide_feedback_rect)(int src_base, const WsFeedbackCopy *c, int r, int g, int b,
                               int raw, int semi);
    /* Appended: gr_display_mode_changed. NULL = nothing to hand over. */
    void (*display_mode_changed)(void);
    /* Appended: the original words of a palette just uploaded, after its
     * GR_HD_NOTE_TRACK_UPLOAD (gpu_hd_textures_ask_palettes). NULL = apply it
     * immediately. */
    void (*hd_palette_note)(int x, int y, int count, const uint16_t *original);
    /* Appended: keep a rectangle of base_x's wide surface (its own native pixels)
     * as GR_WIDE_KEPT(slot). NULL = no picture is kept. */
    void (*wide_keep)(int slot, int base_x, int x, int y, int w, int h);
} GpuRenderBackend;

enum { GR_HD_NOTE_INVALIDATE = 0, GR_HD_NOTE_TRACK_UPLOAD = 1,
       GR_HD_NOTE_BEGIN_UPLOAD = 2 /* GP0(A0) header: invalidate; payload streams */,
       GR_HD_NOTE_BEGIN_COPY = 3, GR_HD_NOTE_END_COPY = 4 };

#ifdef __cplusplus
}
#endif

#endif /* PSX_GPU_RENDER_H */
