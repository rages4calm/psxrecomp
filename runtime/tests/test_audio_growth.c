/* The sound delay that grows when it runs dry: psx_audio_sync_grow alone, and
 * with a bridge whose game stops for a moment again and again. */
#define RECOMP_AUDIO_DRC_IMPL
#include "recomp_audio_drc.h"
#include "audio_sync.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static void test_settings(void) {
    psx_audio_sync_set_enabled(1);
    CHECK(psx_audio_sync_growth_max() == 0);
    static const int refused[][2] = {{0, 200}, {20, 0}, {-5, 200}, {7, 200}, {105, 200}, {20, 15}, {20, 202}, {20, 305}};
    CHECK(psx_audio_sync_set_growth(20, 240));
    for (size_t i = 0; i < sizeof refused / sizeof *refused; ++i)
        CHECK(!psx_audio_sync_set_growth(refused[i][0], refused[i][1]) && psx_audio_sync_growth_max() == 240);
    CHECK(psx_audio_sync_set_growth(0, 0) && psx_audio_sync_growth_max() == 0);
    CHECK(psx_audio_sync_set_growth(20, 240));
    psx_audio_sync_set_enabled(0);   /* the next session starts without it */
    CHECK(psx_audio_sync_growth_max() == 0);
    psx_audio_sync_set_enabled(1);
    CHECK(psx_audio_sync_growth_max() == 0);
}

static void test_when_it_grows(void) {
    PsxAudioGrowth g = {0};
    CHECK(psx_audio_sync_grow(&g, 80, 80, 0, 0, 0) == 0);
    CHECK(psx_audio_sync_grow(&g, 80, 0, 1, 0, 16) == 0);           /* off */
    CHECK(psx_audio_sync_set_growth(20, 110));
    g = (PsxAudioGrowth){0};
    CHECK(psx_audio_sync_grow(&g, 80, 30, 0, 0, 0) == 0);           /* the first fill */
    CHECK(psx_audio_sync_grow(&g, 80, 80, 0, 0, 100) == 0);
    CHECK(psx_audio_sync_grow(&g, 80, 0, 1, 0, 200) == 100);
    CHECK(psx_audio_sync_grow(&g, 100, 0, 1, 0, 300) == 0);         /* told once */
    CHECK(psx_audio_sync_grow(&g, 100, 0, 2, 0, 1199) == 0);        /* once a second */
    CHECK(psx_audio_sync_grow(&g, 100, 0, 3, 0, 1200) == 110);      /* the limit */
    CHECK(psx_audio_sync_grow(&g, 110, 0, 4, 0, 2300 - 300) == 0);
    CHECK(psx_audio_sync_grow(&g, 110, 0, 5, 0, 2300) == 0);

    /* A pause drained it, and the little that was left after it ran out. */
    g = (PsxAudioGrowth){0};
    CHECK(psx_audio_sync_grow(&g, 80, 80, 0, 0, 0) == 0);
    CHECK(psx_audio_sync_grow(&g, 80, 0, 1, 1, 9000) == 0);
    CHECK(psx_audio_sync_grow(&g, 80, 20, 1, 0, 9016) == 0);
    CHECK(psx_audio_sync_grow(&g, 80, 0, 2, 0, 9100) == 0);
    CHECK(psx_audio_sync_grow(&g, 80, 0, 3, 0, 9200) == 100);       /* full in between */
    /* The program stood still. */
    CHECK(psx_audio_sync_grow(&g, 100, 0, 4, 0, 12000) == 0);
    CHECK(psx_audio_sync_grow(&g, 100, 0, 5, 0, 12100) == 120 - 10);
}

/* 60 s of a game that stops for `stall` ms every 2 s and then makes up for it;
 * returns how often the sound ran dry in the last 30 s. */
static int play(int stall, double *target_ms) {
    enum { RATE = 44100, HOST = 48000, PULL = 512 };
    static int16_t pcm[2 * RATE], out[2 * PULL];
    rab_bridge b;
    rab_config c;
    rab_stats st = {0};
    PsxAudioGrowth g = {0};
    rab_config_defaults(&c);
    c.source_rate = RATE; c.host_rate = HOST; c.target_ms = 80;
    if (psx_audio_sync_growth_max() > c.target_ms) c.ring_ms += psx_audio_sync_growth_max() - c.target_ms;
    CHECK(rab_init(&b, &c) == 0);
    int64_t made = 0, pulled = 0;
    uint64_t halfway = 0;
    for (int ms = 0; ms < 60000; ++ms) {
        const int stopped = ms % 2000 >= 1900 && ms % 2000 < 1900 + stall;
        if (ms % 16 == 0 && !stopped) {
            rab_get_stats(&b, &st);
            const int to = psx_audio_sync_grow(&g, b.cfg.target_ms, st.last_fill_ms, st.underrun_events, 0, (uint64_t)ms);
            if (to) { CHECK(to > b.cfg.target_ms); b.cfg.target_ms = to; }
            const int64_t due = (int64_t)ms * RATE / 1000;
            rab_push(&b, pcm, (int)(due - made));
            made = due;
        }
        for (; (pulled + PULL) * 1000 <= (int64_t)ms * HOST; pulled += PULL) rab_pull(&b, out, PULL);
        if (ms == 30000) { rab_get_stats(&b, &st); halfway = st.underrun_events; }
    }
    rab_get_stats(&b, &st);
    CHECK(st.overflow_drops == 0);
    *target_ms = b.cfg.target_ms;
    rab_free(&b);
    return (int)(st.underrun_events - halfway);
}

static void test_a_slow_machine(void) {
    double target;
    CHECK(psx_audio_sync_set_growth(0, 0));
    const int before = play(95, &target);
    CHECK(before >= 10 && target == 80);
    CHECK(psx_audio_sync_set_growth(20, 240));
    const int after = play(95, &target);
    CHECK(after == 0 && target > 80 && target <= 240);
    printf("a stop of 95 ms every 2 s: dry %d times in 30 s, with growth 0 (%.0f ms)\n", before, target);
    CHECK(play(20, &target) == 0 && target == 80);   /* no need, no change */
}

int main(void) {
    test_settings();
    test_when_it_grows();
    test_a_slow_machine();
    puts("sound delay growth: PASS");
    return 0;
}
