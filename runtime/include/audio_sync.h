#ifndef PSX_AUDIO_SYNC_H
#define PSX_AUDIO_SYNC_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Call before audio device creation. No guest state, clocks or mixer changes. */
#define PSX_AUDIO_SYNC_MIN_MS 20
#define PSX_AUDIO_SYNC_MAX_MS 180
#define PSX_AUDIO_SYNC_DEFAULT_MS 70
/* Session configuration only; call during committed mod activation before
 * device creation. Disabling resets the request, not the user's saved option. */
void psx_audio_sync_set_enabled(int enabled);
int psx_audio_sync_set_target(int target_ms);
void psx_audio_sync_set_diagnostics(int enabled);
int psx_audio_sync_diagnostics(void);
int psx_audio_sync_enabled(void);
int psx_audio_sync_target(int configured_fallback_ms);

/* Optional, off by default (0, 0): each time the sound runs dry in ordinary
 * play the target in force grows by step_ms, at most once a second, up to
 * max_ms. It does not shrink again until the next session. Both are multiples
 * of 5; returns 0 and changes nothing for values out of range. */
#define PSX_AUDIO_SYNC_GROWTH_STEP_MAX_MS 100
#define PSX_AUDIO_SYNC_GROWTH_MAX_MS 300
int psx_audio_sync_set_growth(int step_ms, int max_ms);
int psx_audio_sync_growth_max(void);   /* 0 = off */

/* The runtime's side. Zero the state with each new bridge. Asked before every
 * block the game sends to the bridge; returns the new target, or 0 for none.
 * deliberate: the sound was stopped on purpose since the last block (pause,
 * menu, fast-forward, state load) or nothing keeps the game at its pace. */
typedef struct {
    uint64_t underruns, asked_ms, raised_ms;
    int asked, raised;
    int settled;   /* full since the last deliberate stop: running dry is news */
} PsxAudioGrowth;
int psx_audio_sync_grow(PsxAudioGrowth *g, double target_ms, double fill_ms,
                        uint64_t underruns, int deliberate, uint64_t now_ms);
#ifdef __cplusplus
}
#endif
#endif
