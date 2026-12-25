#include "audio_sync.h"
static int enabled, target = PSX_AUDIO_SYNC_DEFAULT_MS, diagnostics;
static int growth_step, growth_max;
void psx_audio_sync_set_enabled(int value) {
    enabled = value != 0;
    if (!enabled) {
        target = PSX_AUDIO_SYNC_DEFAULT_MS;
        diagnostics = growth_step = growth_max = 0;
    }
}
int psx_audio_sync_enabled(void) { return enabled; }
int psx_audio_sync_set_target(int value) {
    if (value < PSX_AUDIO_SYNC_MIN_MS || value > PSX_AUDIO_SYNC_MAX_MS || value % 5)
        return 0;
    target = value;
    return 1;
}
int psx_audio_sync_target(int fallback) { return enabled ? target : fallback; }
void psx_audio_sync_set_diagnostics(int value) { diagnostics = value != 0; }
int psx_audio_sync_diagnostics(void) { return enabled && diagnostics; }
int psx_audio_sync_set_growth(int step, int max) {
    if (step || max) {
        if (step < 5 || step > PSX_AUDIO_SYNC_GROWTH_STEP_MAX_MS || step % 5 ||
            max < PSX_AUDIO_SYNC_MIN_MS || max > PSX_AUDIO_SYNC_GROWTH_MAX_MS || max % 5)
            return 0;
    }
    growth_step = step;
    growth_max = max;
    return 1;
}
int psx_audio_sync_growth_max(void) { return enabled ? growth_max : 0; }
int psx_audio_sync_grow(PsxAudioGrowth *g, double target_ms, double fill_ms,
                        uint64_t underruns, int deliberate, uint64_t now_ms) {
    const int dry = underruns > g->underruns;
    /* A dragged window or a sleeping computer: no delay covers that. */
    const int stopped = g->asked && now_ms - g->asked_ms > 1000;
    const int settled = g->settled;
    g->underruns = underruns;
    g->asked_ms = now_ms;
    g->asked = 1;
    if (deliberate) { g->settled = 0; return 0; }
    /* After running dry the bridge waits until it is full. */
    if (dry || fill_ms >= target_ms) g->settled = 1;
    if (!dry || !settled || stopped || !psx_audio_sync_growth_max() ||
        target_ms >= growth_max || (g->raised && now_ms - g->raised_ms < 1000))
        return 0;
    g->raised = 1;
    g->raised_ms = now_ms;
    const double next = target_ms + growth_step;
    return next < growth_max ? (int)next : growth_max;
}
