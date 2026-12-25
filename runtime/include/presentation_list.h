#ifndef PSX_PRESENTATION_LIST_H
#define PSX_PRESENTATION_LIST_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* In-between pictures from the draw lists of two frames ([video]
 * smooth_motion, docs/FRAME_GENERATION.md). The title names who wrote each
 * packet (psx_mod_draw_owner_range, mod_plugins.h). The newer frame's list is
 * drawn again, in its own order, with the primitives both frames have moved
 * part of the way, into the private presentation target. Reads the GP0
 * stream only: no guest memory, VRAM, register or timing changes. */
enum { PSX_SMOOTH_MOTION_OFF = 0, PSX_SMOOTH_MOTION_60 = 1, PSX_SMOOTH_MOTION_DISPLAY = 2 };
void psx_draw_list_set_mode(int mode);
int  psx_draw_list_mode(void);
/* Nonzero while draw lists are recorded: it is on and the title names its packets. */
int  psx_draw_list_active(void);

/* Emulation thread, once per host VBlank, before that VBlank's present. */
enum {
    PSX_DRAW_LIST_SUSPEND = 1,     /* fast-forward, movies, netplay: show native pictures */
    PSX_DRAW_LIST_UNSUPPORTED = 2, /* replacement textures: this path cannot reproduce them */
    PSX_DRAW_LIST_ACCURATE = 4     /* [video] accurate_blending */
};
void psx_draw_list_vblank(uint32_t flags);
/* The next frame has no earlier one: savestate load, rewind, reset. */
void psx_draw_list_reset(void);

/* Debug server. */
int psx_draw_list_stats_json(char *out, size_t capacity);
/* Draw the picture at t (0 = the older frame's places, 1 = the newer list as
 * the game sent it) of the last pair and save it at internal resolution. */
int psx_draw_list_write_png(const char *path, double t);

#ifdef __cplusplus
}
#endif
#endif
