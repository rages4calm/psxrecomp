/* host_overlay.h -- hooks for an optional in-game menu ("overlay provider").
 *
 * Every hook is inert until something registers with it: a title with no
 * overlay provider runs exactly as before. Sections are added by the
 * docs/IN_GAME_OVERLAY.md PR stack (P1 pause, P2 draw, P3 input, ...).
 */
#ifndef PSX_HOST_OVERLAY_H
#define PSX_HOST_OVERLAY_H

#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ---- P1: host pause --------------------------------------------------------
 * A nesting pause owned by the host (not the guest): while depth > 0 the
 * runtime holds the guest at the vblank present, keeps presenting the last
 * frame and pauses audio. Push refuses (returns 0) while the refusal probe
 * says so -- the runtime installs psx_netplay_active() there, because pausing
 * one peer would stall the session. Main thread only. */
typedef int (*PsxHostPauseRefuseFn)(void);
int  psx_host_pause_push(const char *reason);
void psx_host_pause_pop(void);
int  psx_host_pause_depth(void);
const char *psx_host_pause_reason(void);
void psx_host_pause_set_refuse_probe(PsxHostPauseRefuseFn fn);
/* A pause a title asks for by itself, with every renderer and whether or not
 * an in-game menu is attached (say, while a panel of on-screen buttons is
 * open). Any thread; the runtime takes or drops the pause on the main thread
 * at the next frame. It is refused in netplay, and a match that starts drops
 * it; the request stays, so it counts again afterwards. A return to the
 * launcher ends the request. held is 1 while the game really stands still for
 * this request. */
#define PSX_HOST_HAS_PAUSE_REQUEST 1
void psx_host_pause_request(int on);
int  psx_host_pause_request_held(void);
void psx_host_pause_request_service(void);  /* runtime side, main thread */

/* ---- P2: overlay draw callback ---------------------------------------------
 * Called once per presented frame by the OpenGL backend after the game image
 * and the host OSD layers are composed, before present_shot capture and the
 * swap, with the drawable size in pixels. It runs on the thread that owns the
 * GL context (the render thread when it is on, else the main thread), with the
 * window framebuffer bound. The callback must leave GL state as it found it.
 * It may read video memory (gpu_vram_peek): its own GL state is kept, but the
 * first read of a frame waits for the GPU, so read outside it where you can.
 * Vulkan and the SDL renderer never call it. NULL unregisters.
 *
 * Lifetime contract: the registrant owns ctx. psx_host_overlay_set_draw_cb
 * (replace or NULL) returns only after any draw call that may still be using
 * the previous fn/ctx has finished, so the registrant may free ctx and the GL
 * objects it draws with right after it returns, and must keep them alive
 * until then. Unregister before destroying those objects or the GL context
 * (e.g. on renderer shutdown). Called from inside the callback it does not
 * wait; the current call is then the last one with the old ctx. */
typedef void (*PsxHostOverlayDrawFn)(int width, int height, void *ctx);
void psx_host_overlay_set_draw_cb(PsxHostOverlayDrawFn fn, void *ctx);
int  psx_host_overlay_has_draw(void);
void psx_host_overlay_draw(int width, int height);  /* renderer side */

/* ---- Game HUD layer ---------------------------------------------------------
 * A title's own heads-up display, drawn once per presented frame (real and
 * generated) under the in-game menu, same thread and GL rules as the overlay
 * callback above. OpenGL only; Vulkan and the SDL renderer never invoke it.
 * Replacing or NULL unregistering drains prior calls as for the overlay above;
 * the owner may then release its old context. Registration is session-scoped:
 * activation reset and GL shutdown clear it. Register again on activation. */
void psx_host_set_hud_draw_cb(PsxHostOverlayDrawFn fn, void *ctx);
void psx_host_hud_draw(int width, int height);  /* renderer side */

/* Counts the OpenGL contexts of this process; 0 before the first. A session
 * can get a new one (Android takes the old one while the app is off the
 * screen). The game HUD callback stays registered then, but every GL object it
 * made is gone: when this number changes, forget the names without deleting
 * them and make them again. Any thread. */
uint32_t psx_host_gl_context_number(void);

/* ---- Where the picture is ------------------------------------------------
 * The game's picture as shown last, with every renderer: between side bars, in
 * whole steps, in a fixed frame, a paused picture fitted to a new window. In
 * window points from the window's top left, the unit of SDL's mouse and touch
 * positions. A point (px, py) of the window lies over
 *     column + (px - x) / w * columns,  line + (py - y) / h * lines
 * of the game's own display, counted in its pixels. A wide view starts at a
 * negative column and goes on past the display's last one; a trimmed picture
 * starts below line 0. Any thread. Returns 0 and leaves *out alone while there
 * is no single picture: before the first one, on a blank screen, and for a
 * stereo pair. */
typedef struct PsxHostPicture {
    float x, y, w, h;
    float column, line, columns, lines;
} PsxHostPicture;
int  psx_host_picture(PsxHostPicture *out);
void psx_host_picture_shown(const PsxHostPicture *picture);  /* renderer side; NULL: none */

/* ---- Post-effect live uniforms ------------------------------------------
 * Sets the value of a `uniform <name> ...` line of the loaded post-effect chain
 * ([video] post_shader, postfx_chain.h) from game state, e.g. a light source
 * projected to the screen. Any thread; effective at the next present; the
 * preset default applies until the first call. Up to 32 names. */
void psx_host_set_post_uniform(const char *name, float x, float y, float z, float w);
/* The same for a value that belongs to the picture being drawn, such as a camera
 * or a light's place: it is shown with the picture whose draw list started after
 * this call, not with the one on screen now, however late that picture is shown
 * (render thread, double buffer). Smooth motion's in-between pictures get the
 * plain linear mix of their two pictures' values. A picture is what polygons,
 * lines and rectangles were drawn into; one made only by copying images into
 * VRAM keeps the values of the last one drawn there, so switch an effect off
 * with psx_host_set_post_uniform. The last call for a name decides which of the
 * two it is. u_proj always belongs to the picture. */
#define PSX_HOST_HAS_PICTURE_UNIFORM 1
void psx_host_set_picture_uniform(const char *name, float x, float y, float z, float w);
/* A live value, 1 when there is one (else the preset's default applies). Inside
 * the texture callback below: as the shaders get it for the picture being shown,
 * "u_proj" too. Elsewhere: the latest one set. Any thread. */
int  psx_host_get_post_uniform(const char *name, float out[4]);

/* ---- Post-effect textures made by the title ------------------------------
 * `input <sampler> title:<name>` in the loaded chain: the title draws a texture
 * of its own for the picture about to be shown (a shadow map, say) and returns
 * its GL name (GL_TEXTURE_2D, with its own filter and wrap modes), which the
 * passes then read. Called on the thread that presents, with the context
 * current, once per name and picture (in-between ones too) before the chain
 * runs, only for names the loaded chain reads. width and height: the game
 * picture in window pixels. 0 = none: the chain is skipped for this picture.
 * The title may bind its own framebuffer, program, buffers, textures and
 * samplers and change blending, depth, stencil, culling, polygon offset, masks,
 * viewport, scissor, clear values and pixel storage: all that is put back
 * afterwards. Anything else (polygon mode, depth range, clip distances) it
 * leaves as it was. The same on OpenGL ES. After a new context
 * (psx_host_gl_context_number) its GL objects are gone: make them again.
 * Replacing or NULL unregistering drains as for the callbacks above, and the
 * registration is session-scoped like the HUD's. OpenGL only. */
#define PSX_HOST_HAS_POST_TEXTURE 1
typedef unsigned (*PsxHostPostTextureFn)(const char *name, int width, int height, void *ctx);
void psx_host_set_post_texture_cb(PsxHostPostTextureFn fn, void *ctx);
unsigned psx_host_post_texture(const char *name, int width, int height);  /* renderer side */
int  psx_host_in_post_texture(void);  /* renderer side: this thread is in the callback */

/* ---- P3: input sink -----------------------------------------------------
 * The sink sees every host SDL event first (main thread), in the normal event
 * drain and in the host pause loop. Returning non-zero consumes the event.
 * While ui_capture is on, local game input reads as released/centred, in
 * netplay too (the peer then simply receives "nothing pressed"), so a menu
 * open over a running session never leaks presses into the game.
 * `event` is an SDL_Event*. NULL unregisters. */
typedef int (*PsxHostInputSinkFn)(const void *event, void *ctx);
void psx_host_set_input_sink(PsxHostInputSinkFn fn, void *ctx);
int  psx_host_input_sink_dispatch(const void *event);
void psx_host_set_ui_capture(int on);
int  psx_host_ui_capture_active(void);

/* ---- P4: live video settings ---------------------------------------------
 * The session's video state an in-game menu (or the debug server's video_set)
 * may change. Screen model, scanlines, smoothing, texture and FMV filtering
 * are player settings (host_enhancements.h) that take effect at the next
 * session start. The internal_resolution and supersample_milli fields here
 * are the session's effective values; a changed internal_resolution is
 * applied live when the backend can and saved as the player's
 * video.internal_resolution.
 * psx_video_apply_live() applies what can change on a running game, saves the
 * player's PC/system fields (fullscreen, renderer, threads, frame generation)
 * to settings.toml, and returns PSX_VIDEO_RESTART_* bits for the fields that
 * only take effect on the next start (compared with boot). Main thread
 * only. */
typedef struct PsxHostVideoSettings {
    int fullscreen;            /* 0 windowed, 1 borderless, 2 exclusive */
    int frame_generation;      /* 0/1 */
    int renderer;              /* restart */
    int internal_resolution;   /* session, live (psx_video_apply_live);
                                * PSX_IR_AUTO = Match display with dynamic
                                * resolution; not saved */
    int supersampling;         /* the title's legacy factor; restart */
    int render_thread;         /* restart */
    int present_thread;        /* restart */
    int supersample_milli;     /* session, live: 1000 off .. 4000; not saved */
    int vsync;                 /* config values: 1 on, 0 off, -1 adaptive, 2 VRR */
} PsxHostVideoSettings;
#define PSX_HOST_VIDEO_HAS_VSYNC 1
/* PsxHostVideoSettings no longer carries texture_filter, fmv_filter,
 * scanlines, scanline_strength_pct, present_linear or dynamic_resolution: a
 * menu provider can test this to stay source-compatible with both shapes. */
#define PSX_HOST_VIDEO_SETTINGS_MOD_OWNED_LOOK 1

#define PSX_VIDEO_RESTART_RENDERER    (1u << 0)
#define PSX_VIDEO_RESTART_RESOLUTION  (1u << 1)
#define PSX_VIDEO_RESTART_THREADS     (1u << 2)
/* Netplay is running: live changes beyond presentation (dynamic resolution,
 * frame generation, filters) were saved but not applied; they take effect in
 * the next session. */
#define PSX_VIDEO_RESTART_NETPLAY     (1u << 3)

#define PSX_VIDEO_LIVE_FULLSCREEN     (1u << 0)
#define PSX_VIDEO_LIVE_VSYNC          (1u << 8)
/* Bits 1..5 were texture filter, FMV filter, scanlines, linear present and
 * dynamic resolution (now mod options / PSX_IR_AUTO); left unused. */
#define PSX_VIDEO_LIVE_FRAME_GEN      (1u << 6)
/* Internal resolution (Auto included) or supersampling: the scale moves at
 * the next frame. */
#define PSX_VIDEO_LIVE_RESOLUTION     (1u << 7)

/* Pure helpers (unit-tested): which live fields differ, and which restart
 * fields differ from the values the session booted with. */
unsigned psx_host_video_live_changes(const PsxHostVideoSettings *prev,
                                     const PsxHostVideoSettings *next);
unsigned psx_host_video_restart_bits(const PsxHostVideoSettings *boot,
                                     const PsxHostVideoSettings *next);
/* psx_host_video_restart_bits for a backend that may not move the resolution
 * live: when res_live_ok is 0 (backend incapable, or a live change was
 * refused), an internal resolution / supersample that differs from boot keeps
 * PSX_VIDEO_RESTART_RESOLUTION. */
unsigned psx_host_video_restart_bits_backend(const PsxHostVideoSettings *boot,
                                             const PsxHostVideoSettings *next,
                                             int res_live_ok);
/* Runtime side (main.cpp). */
unsigned psx_video_apply_live(const PsxHostVideoSettings *next);
void     psx_video_current(PsxHostVideoSettings *out);

/* Replace this process with a fresh copy started with the same arguments
 * (the in-game menu's quick relaunch for restart-only settings). Returns only
 * on failure. */
void psx_relaunch_self(int argc, char** argv);
/* The same with arguments appended after the original ones (later flags win):
 * the menu relaunches with "--launcher" to return to the launcher, and with
 * "--no-launcher --disc <current disc>" to restart straight into the game. */
void psx_relaunch_self_with(int argc, char** argv, const char* const* extra, int extra_n);
/* Windows command-line quoting for one argument (CommandLineToArgvW rules);
 * returns the quoted length, writing at most cap-1 chars plus NUL to out
 * (out may be NULL to measure). Portable, for tests. */
size_t psx_win_cmdline_quote(const char* arg, char* out, size_t cap);
/* All arguments quoted and space-joined; malloc'd (free it), NULL on OOM. */
char* psx_win_cmdline_join(int argc, const char* const* argv);

#ifdef __cplusplus
}
#endif
#endif
