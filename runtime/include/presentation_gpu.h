#ifndef PSX_PRESENTATION_GPU_H
#define PSX_PRESENTATION_GPU_H
#include "presentation_draw.h"
#ifdef __cplusplus
extern "C" {
#endif

enum {
    PSX_PRESENTATION_TEXTURED = 1, PSX_PRESENTATION_RAW_TEXTURE = 2,
    PSX_PRESENTATION_MASK_SET = 4, PSX_PRESENTATION_MASK_CHECK = 8,
    PSX_PRESENTATION_DITHER = 16,
    PSX_PRESENTATION_PLACED = 32, /* OpenGL: place_x, scale_x and center_x below */
    /* OpenGL: gr_wide_feedback_rect. A triangle of it is one rectangle, its first
     * two vertices the opposite corners. texture_version is a wide snapshot, uv
     * its native pixels: v as in WsFeedbackCopy, src_y and src_y + src_h, and the
     * uv of the third vertex are from and to. color[0..2] of the first vertex is
     * the modulation. Of the material, only RAW_TEXTURE, semi and clip count beside that. */
    PSX_PRESENTATION_WIDE_SOURCE = 64
};
/* Added to a material's filter, OpenGL. LOD: 3D, so [video] texture_lod applies.
 * END_U, END_V: psx_uv_tri_open_ends() of a polygon. */
enum {
    PSX_PRESENTATION_FILTER_LOD = 16, PSX_PRESENTATION_FILTER_END_U = 32,
    PSX_PRESENTATION_FILTER_END_V = 64
};
/* PGXP depth for a triangle from the game's own list, OpenGL. DEPTH: color[3]
 * of each vertex is its GTE SZ, not an alpha. DEPTH_TEST (opaque, with DEPTH):
 * the depth buffer tests it as the native renderer would, with the player's
 * seam setting. Such triangles are drawn in runs that see the depth of earlier
 * runs, not of each other; DEPTH_RUN starts a new one, DEPTH_CLEAR also clears
 * the buffer over the material's clip first. GAME_LIST, on every triangle: the
 * picture is the game's own list, so one without DEPTH is 2D. Post effects then
 * read this picture's mask and depth, else those of the last native picture. */
enum {
    PSX_PRESENTATION_DEPTH = 16, PSX_PRESENTATION_DEPTH_TEST = 32,
    PSX_PRESENTATION_DEPTH_RUN = 64, PSX_PRESENTATION_DEPTH_CLEAR = 128,
    PSX_PRESENTATION_GAME_LIST = 256
};
/* The HD replacement a native draw used, OpenGL: its place in the renderer's
 * cache and what the vertices carry. alpha_mode 0: none, the PS1's texels. */
typedef struct PsxPresentationReplacement {
    uint64_t key, generation;
    int32_t origin_u, origin_v;
    uint32_t source_width, source_height;
    int32_t alpha_mode, reserved;
    float gain[3], lift[3]; /* GpuHdFade */
} PsxPresentationReplacement;
typedef struct PsxPresentationMaterial {
    uint64_t texture_version; /* retained immutable native-word texture */
    uint32_t flags, texture_window;
    uint16_t texpage, clut_x, clut_y;
    int16_t semi; /* -1 opaque, otherwise PS1 mode 0..3 */
    int16_t clip[4]; /* inclusive native VRAM draw area */
    uint16_t uv_limits[4];
    uint8_t filter; /* 0 nearest, 1 bilinear, 2 stable, 3 xBR */
    /* PLACED: x is drawn at (x - center_x) * scale_x + center_x + place_x while
     * dithering keeps the pattern of x itself, as the native-wide surface does.
     * The clip is in placed coordinates. Unused otherwise. */
    int16_t place_x;
    float scale_x, center_x;
    PsxPresentationReplacement replacement; /* zero: none */
} PsxPresentationMaterial;

/* Emulation thread, right before a textured primitive is drawn: a number for
 * it, or 0 when no pack is in use and there is nothing to ask later. */
uint32_t psx_presentation_gpu_tag_draw(void);
/* The same for one the renderer never draws: its texture is looked up alone. */
uint32_t psx_presentation_gpu_tag_texture(uint16_t texpage, uint16_t clut_x, uint16_t clut_y,
                                          const int limits[4], int semi);
/* GL owner, once that primitive has been drawn: what it was drawn with. The
 * last 65536 are kept; 0 for one that is not. */
int psx_presentation_gpu_tagged_replacement(uint32_t tag, PsxPresentationReplacement *out);
/* GL owner: the renderer still holds this picture. It drops old ones when its
 * budget is full, and all of them when the pack changes. */
int psx_presentation_gpu_replacement_held(const PsxPresentationReplacement *replacement);

/* Source-geometry integration for OpenGL and Vulkan. Calls serialize with
 * the renderer owner. Vulkan records the copy inline in native command order.
 * Unsupported backends return failure and keep ordinary presentation.
 * Snapshot copies stay on the GPU. No guest VRAM or GTE/CPU state is written.
 * A successful snapshot owns one reference; release every acquired reference.
 * Handles cannot revive after eviction or context recreation. */
uint64_t psx_presentation_gpu_snapshot(void);
/* Transfer user to callback on success. The ordered render-thread record
 * captures resources before subsequent native drawing, then calls ready on
 * the GL owner. Bounded to four queued captures. Zero means no transfer.
 * With no render thread, executes on the current renderer owner. */
typedef void (*PsxPresentationSnapshotReady)(void *user,uint64_t version);
int psx_presentation_gpu_snapshot_async(PsxPresentationSnapshotReady ready,void *user);
/* OpenGL: the same for a rectangle of the native-wide surface of the buffer at
 * VRAM column base, in that surface's native pixels, as it is drawn: its margins
 * are not in VRAM. base may be a GR_WIDE_KEPT margin. A pool and a queue (of
 * sixteen) of its own. ready gets 0 when
 * there is no such surface. For PSX_PRESENTATION_WIDE_SOURCE only. */
int psx_presentation_gpu_snapshot_wide_async(int base,int x,int y,int w,int h,
    PsxPresentationSnapshotReady ready,void *user);
/* Full-VRAM forensic history owns a separate 64-version pool; the material
 * pool and its four queued captures keep their existing capacity. Replace
 * releases previous on the GL owner, before the ordered new capture. On zero,
 * no reference or callback has transferred. No GPU->CPU read occurs here. */
int psx_presentation_gpu_history_replace_async(uint64_t previous,
    PsxPresentationSnapshotReady ready,void *user);
/* Explicit export of one retained native-word image; never changes guest VRAM. */
int psx_presentation_gpu_snapshot_read_vram(uint64_t version,uint16_t *out);
/* Register before capture. Called after the render worker drains and before
 * context-owned history images are destroyed, so CPU history can preserve them. */
void psx_presentation_gpu_history_set_shutdown(void (*preserve)(void));
/* Lifecycle/debug mutation only: acquire before locking producer-owned data. */
void psx_presentation_gpu_acquire(void);
int psx_presentation_gpu_retain(uint64_t version);
void psx_presentation_gpu_release(uint64_t version);
/* Draw into a private VRAM-space target at the current output resolution.
 * Resolution changes reject old output until freshly rendered. Commands keep their
 * input order. Resource indices select materials; no correspondence is inferred.
 * Failed validation leaves the previous completed output intact. */
int psx_presentation_gpu_render(const PsxPresentationTriangle *triangles,
    uint32_t count, const PsxPresentationMaterial *materials, uint32_t material_count);
/* The part of VRAM space the next pictures show: the target is kept for that
 * alone. Width 0: all of it, which is what a title's own producer has. OpenGL:
 * a native-wide picture, from column 0, may be up to PSX_PRESENTATION_MAX_WIDTH
 * wide, and materials may clip there; VRAM ends at 1024. */
enum { PSX_PRESENTATION_MAX_WIDTH = 2048 };
void psx_presentation_gpu_set_area(int x,int y,int width,int height);
/* 1: the graphics card or PSX_GL_VRAM_BUDGET_MB has no room for the target. */
int psx_presentation_gpu_too_large(void);
uint64_t psx_presentation_gpu_output_version(void);
/* Nonblocking completion check for exactly that private output generation. */
int psx_presentation_gpu_output_ready(uint64_t output_version);
/* Optional title producer, invoked on the GL owner at the ordinary native
 * present boundary. repeated means the same native display region was shown
 * last time. Select an already prepared, GPU-ready private target; output_crop
 * is x,y,width,height in that target. Never execute guest code, read mutable
 * guest state, wait for a scene, or shift the native presentation deadline.
 * A zero result keeps the ordinary native display. Register before starting
 * the renderer or while holding its context. */
typedef int (*PsxPresentationProvider)(void *user,int display_x,int display_y,
    int width,int height,int repeated,int output_crop[4]);
void psx_presentation_gpu_set_provider(PsxPresentationProvider provider,void *user);
/* Any thread, without waiting for the renderer. */
int psx_presentation_gpu_has_provider(void);
PsxPresentationProvider psx_presentation_gpu_provider(void);
/* The provider's own number for the native presents from now on (emulation
 * thread). Inside the provider: the number of the present it is asked about,
 * also when the render thread is behind or has left presents out. */
void psx_presentation_gpu_tag_present(uint64_t tag);
uint64_t psx_presentation_gpu_present_tag(void);
/* Internal resolution of the private target: output pixels per native one. */
int psx_presentation_gpu_output_scale(void);
float psx_presentation_gpu_line_sample(void);  /* psx_line_quad's sample at that scale */
/* Opt in to show the provider's picture in place of a native-wide one too: its
 * crop is then {0,display_y,wide_width,height}. Default off: a wide present
 * asks the provider but shows the native picture. */
void psx_presentation_gpu_set_wide_replace(int enabled);

/* Optional companion to the ordinary midpoint provider. Runs on the GL owner
 * in available time before a native deadline, using the same immutable pair.
 * Return the private output version rendered for alpha, or zero on refusal.
 * Display-rate extras currently require OpenGL. Passing NULL disables them. */
typedef uint64_t (*PsxPresentationPrepareFn)(void *user, double alpha);
/* Prepare result: the newer frame is still being drawn; ask again shortly,
 * while the slot has time left. */
#define PSX_PRESENTATION_NOT_READY UINT64_MAX
void psx_presentation_gpu_set_display_rate(PsxPresentationPrepareFn prepare);
/* Optional-image target, never the guest's logic or native-image rate.
 * Zero follows the current display; explicit rates are 1..1000 images/sec.
 * Returns 0 for an invalid value without changing the previous selection.
 * May change on the emulation thread; old optional slots are invalidated.
 * Removing the display-rate producer resets the target to zero. */
int psx_presentation_gpu_set_target_fps(int frames_per_second);
int psx_presentation_gpu_target_fps(void);
/* Vulkan (PSX_X_VK_UNLOCKED): render the display-rate sample for alpha with the
 * registered callback (0 = refused / none registered), and whether a callback
 * is registered. Emulation thread only. */
uint64_t psx_presentation_vk_prepare(double alpha);
int psx_presentation_vk_available(void);
/* Full-rate titles (a new guest image every VBlank) never repeat a native
 * buffer, so no midpoint present ever arms the extras above. With this set,
 * the ordinary native VRAM present arms them too: the native image stays
 * exactly as drawn and only the in-between slots are prepared. The prepare
 * alpha keeps its psx_presentation_extra_slot() meaning (0.5 at this native
 * present through 1.0 at the next); a title maps it onto its own pair. The
 * output crop is the native display rectangle, so the title renders into
 * that VRAM-space region of the private target. Post effects are not armed.
 * Default off; titles clear it on deactivation. */
void psx_presentation_gpu_set_native_display_rate(int enabled);
/* Separate opt-in for a producer that redraws the complete native-wide view.
 * The provider receives the real wide width at the native boundary; its extra
 * output occupies {0,display_y,wide_width,height} in the private target. Never
 * enable this for a producer that only redraws the canonical 4:3 rectangle.
 * Default off; removal of the display-rate producer clears the selection. */
void psx_presentation_gpu_set_wide_display_rate(int enabled);
/* Main-thread scheduling query; does not inspect render-thread callbacks. */
int psx_presentation_gpu_wide_display_rate_requested(void);
/* Emulation-thread query: a title has a display-rate producer registered.
 * The host uses it to publish display-rate timing without the
 * PSX_GEOMETRY_DISPLAY_RATE development switch. */
int psx_presentation_gpu_display_rate_requested(void);
/* Debug/export only: RGBA bytes, row zero is native VRAM row y. This explicit
 * readback is never part of snapshot capture or regular intermediate rendering. */
int psx_presentation_gpu_read_rgba(uint8_t *out, size_t capacity,
    int x, int y, int width, int height);
/* Export the requested native-coordinate rectangle at the private target's
 * actual internal resolution, preserving its raster pixels without downsampling. */
int psx_presentation_gpu_write_png(const char *path,int x,int y,int width,int height);
/* Debug-only qualification: temporarily changes one native texel, proves old
 * and new retained versions by rendered pixels, then restores that texel. */
int psx_presentation_gpu_test_versions(void);
#ifdef __cplusplus
}
#endif
#endif
