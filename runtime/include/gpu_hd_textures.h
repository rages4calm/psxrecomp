#ifndef PSXRECOMP_GPU_HD_TEXTURES_H
#define PSXRECOMP_GPU_HD_TEXTURES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Emulation-thread configuration. Roots are external user-owned directories;
 * a successful replacement session selects native CPU VRAM authority on GL.
 * Reconfiguration retains the previous session if opening the new root fails.
 * Empty root with both options off clears the current session. */
int gpu_hd_textures_configure(const char* root, int replacements_enabled,
                             int dump_enabled, char* error, size_t capacity);
/* A second folder on top of the root of configure, hashed names only and only
 * ever read (docs/HD_TEXTURE_PACKS.md). Where both have a picture for the same
 * texels this one is shown, elsewhere the root's or the original. It works with
 * no root (configure with "" and both options off keeps it), with replacements
 * off and beside dumping, and stays set across configure and shutdown. NULL or
 * "" turns it off; the same folder again turns it on. Neither reads the names
 * of the root again. 0 with a message when it cannot be read or the root is a
 * Beetle-format pack: then nothing changed. Emulation thread. */
#define PSX_HD_TEXTURES_HAS_EXTRA_ROOT 1
int gpu_hd_textures_set_extra_root(const char* root, char* error, size_t capacity);
/* How much of a pack (decoded bytes) the next configure or reload decodes and
 * keeps before it returns. 0: nothing, every picture is decoded when a draw
 * first needs it. For a title whose pack is far larger than the limit, where
 * the part that fits is not the part the player will see. Emulation thread. */
#define PSX_HD_TEXTURES_HAS_PRELOAD_LIMIT 1
#define PSX_HD_TEXTURES_PRELOAD_DEFAULT ((size_t)512 * 1024u * 1024u)
void gpu_hd_textures_set_preload_limit(size_t bytes);
/* Keeps the pictures while the game fades a palette (docs/HD_TEXTURE_PACKS.md).
 * A game darkens a scene, or fades it in, by writing other words into its
 * CLUTs; the names of a hashed pack know only the original ones. Asked once for
 * each row of an upload while such a pack is shown: may VRAM words (x, y) to
 * (x + count - 1, y), just written with `live`, be the palette `original`,
 * changed? 1 with the original words filled in (it holds `live` on entry), 0
 * when this is no palette of yours. Always say 1 for one, also when it is not
 * faded. When a draw's CLUT then names no picture, its original does, and the
 * picture's colours are drawn times a factor plus an offset for each of red,
 * green and blue, worked out from the two; if no such pair explains the live
 * colours the draw stays native. Emulation thread, where guest RAM may be read.
 * NULL (the default): never asked. */
#define PSX_HD_TEXTURES_HAS_PALETTE_SOURCE 1
typedef int (*GpuHdPaletteSource)(int x, int y, int count, const uint16_t* live, uint16_t* original);
void gpu_hd_textures_set_palette_source(GpuHdPaletteSource source);
/* Installer-only scan; never changes the active renderer session or user files.
 * Checks declared target and every replacement image; not full-game coverage. */
int gpu_hd_textures_validate_install(const char* input, const char* game_id,
    char* resolved, size_t resolved_capacity, char* message, size_t capacity);
void gpu_hd_textures_shutdown(void);
int gpu_hd_textures_reload(char* error, size_t capacity);
void gpu_hd_textures_set_dump_enabled(int enabled);
/* Emulation thread: preview native textures without changing the pack or its tracking. */
void gpu_hd_textures_toggle_preview(void);
/* Whether draws currently bypass the configured replacements. */
int gpu_hd_textures_native_preview(void);
/* Whether pictures of the root or of the extra root are shown. */
int gpu_hd_textures_replacements_enabled(void);
int gpu_hd_textures_dump_enabled(void);
int gpu_hd_textures_active(void);
typedef struct GpuHdTextureDiag {
    const char* root;
    int active, replacements, dump, format;
    uint64_t draw_queries, matched_draws, ready_draws, applied_draws, dumped_textures;
    size_t replacement_count;
    const char* diagnostic;
    uint64_t pending_dump_sources;
    uint64_t composition_hits, composition_builds, composition_pixels;
    uint64_t gl_uploads, gl_evictions;
    uint64_t decoded_images, decode_evictions, decoded_bytes;
    const char* extra_root;      /* the last one set, also while it is off */
    int extra;                   /* on; replacements above is the root's own */
    size_t extra_count;
    uint64_t faded_draws;        /* matched by the original of a faded palette */
    uint64_t unlike_draws;       /* the same, but no fade explains the palette */
} GpuHdTextureDiag;
void gpu_hd_textures_get_diag(GpuHdTextureDiag* out);
void gpu_hd_textures_note_applied(void);
void gpu_hd_textures_note_gl_cache(int eviction);
/* Non-GL backends can observe native draws for dumping; replacements remain
 * an OpenGL presentation feature. */
void gpu_hd_textures_observe_draw(uint16_t texpage, uint16_t clut_x,
                                 uint16_t clut_y, const int limits[4],
                                 uint32_t texture_window, int semitransparent);

/* Native VRAM and residency hooks. A full restage resets identity rather than
 * pretending a savestate is an original texture upload. */
void gpu_hd_textures_set_vram(const uint16_t* vram);
/* Move to another copy of the same native VRAM (the GL render thread's
 * private copy and gpu.c's array match at every hand-off); keeps residency. */
void gpu_hd_textures_bind_vram(const uint16_t* vram);
/* Smooth motion's generated frames replay real frames' draws for
 * presentation only: their queries never dump (renderer thread). */
void gpu_hd_textures_suppress_dumps(int on);
/* Residency is hashed from the bound native VRAM after the write; words may
 * be NULL (a replayed upload whose payload already reached that VRAM). */
void gpu_hd_textures_track_upload(int x, int y, int width_words, int height,
                                 const uint16_t* words);
/* Emulation thread, after an upload: asks the title's palette source and hands
 * each answer to `note`, which takes it to the renderer thread in order. */
typedef void (*GpuHdPaletteNote)(int x, int y, int count, const uint16_t* original);
void gpu_hd_textures_ask_palettes(int x, int y, int width_words, int height,
                                 const uint16_t* words, GpuHdPaletteNote note);
void gpu_hd_textures_set_palette_original(int x, int y, int count, const uint16_t* original);
/* Header-before-payload invalidation and pre/post native copy observations. */
void gpu_hd_textures_begin_upload(int x, int y, int width_words, int height);
void gpu_hd_textures_begin_copy(int source_x, int source_y, int destination_x,
                                int destination_y, int width_words, int height);
void gpu_hd_textures_end_copy(void);
void gpu_hd_textures_invalidate(int x, int y, int width_words, int height);
void gpu_hd_textures_reset_tracking(void);
/* A full VRAM restage (savestate, rewind): reset residency, then re-admit the
 * replaced upload rectangles seen this session whose restored words still
 * carry a replacement's key. */
void gpu_hd_textures_restage(void);
/* Savestate sidecar, loaded after a restage, so replacements match again
 * without fabricating an upload. Beetle packs: the upload residency at save
 * time, restored only if the restored VRAM is exactly the VRAM it described
 * (a CRC of the whole native VRAM). Hashed-name packs: the rectangles of the
 * replaced uploads, each re-admitted only if its restored words still carry
 * a replacement's key. save returns 0 when there is nothing to keep;
 * free(*data). */
int gpu_hd_textures_residency_save(uint8_t** data, size_t* size);
int gpu_hd_textures_residency_load(const uint8_t* data, size_t size);

/* How a draw changes the picture's colours: c * (1 + gain) + lift, clamped to
 * 0..1, for red, green, blue. Zeros: as painted. */
typedef struct GpuHdFade { float gain[3], lift[3]; } GpuHdFade;
typedef struct GpuHdTextureImage {
    const uint8_t* rgba;
    uint32_t width, height, stride;
    uint64_t cache_key;
    uint64_t generation;
    int32_t origin_u, origin_v;
    uint32_t source_width, source_height;
    /* 1: Beetle (native STP), 2: hashed non-ST, 3: hashed ST alpha encoding,
     * 4: composed cutout/STP/opaque classes (alpha 0/128/255). */
    int alpha_mode;
    GpuHdFade fade; /* of this draw, not of the picture: it is no part of cache_key */
    void* lease;
} GpuHdTextureImage;

/* Inclusive page-UV bounds, before native raster writes the destination.
 * Texture-window masks are applied to the queried footprint. Pending decode,
 * ambiguity and unsupported geometry return native sampling. Ready partial
 * replacements compose with native holes; pending parts never decode here. */
int gpu_hd_textures_acquire_draw(uint16_t texpage, uint16_t clut_x,
                                uint16_t clut_y, const int limits[4],
                                uint32_t texture_window, int semitransparent,
                                GpuHdTextureImage* image);
void gpu_hd_textures_release_image(GpuHdTextureImage* image);
/* Renderer-thread variant: rgba may be NULL when the GL cache already owns
 * this immutable image. CPU callers use acquire_draw above. */
int gpu_hd_textures_acquire_gl_draw(uint16_t texpage, uint16_t clut_x,
    uint16_t clut_y, const int limits[4], uint32_t texture_window,
    int semitransparent, GpuHdTextureImage* image);

#ifdef __cplusplus
}
#endif
#endif
