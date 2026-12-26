/* spu_set_voice_gain() / spu_set_cd_gain(): the player hears a voice or the CD
 * quieter, dry and in the reverb, without clicks, and the guest can not tell:
 * the reference is the same SPU, run the same way, with every gain at 4096. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/spu.c"
uint64_t s_frame_count;
static uint64_t guest_cycles;
static unsigned irqs;
static bool cleaner;
uint64_t psx_get_cycle_count(void) {return guest_cycles;}
void audio_trace_pcm(int t,const int16_t *s,int n) {(void)t;(void)s;(void)n;}
void audio_trace_event(uint16_t k,uint32_t a,uint32_t b) {(void)k;(void)a;(void)b;}
void psx_irq_raise(uint32_t b,uint32_t d) {(void)b;(void)d;irqs++;}
uint32_t crc32_update(uint32_t c,const uint8_t *p,size_t n) {(void)p;(void)n;return c;}
bool spu_shadow_enabled(void) {return cleaner;}
void spu_shadow_reset(void) {}
void spu_shadow_process(int16_t *p,int n) {(void)p;(void)n;}
#define CHECK(x) do {if(!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);exit(1);}}while(0)

enum { MUSIC = 1, EFFECT = 5, RATE = 44100, WORK = 0x70000 };
static uint32_t rng = 1;
static uint32_t rnd(uint32_t n) {
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return rng % n;
}
static void render(int16_t *out, uint32_t frames) {
    while (frames) {
        const uint32_t n = frames < 512 ? frames : 512;
        guest_cycles += (uint64_t)n * SPU_CYCLES_PER_SAMPLE;
        spu_catch_up();
        CHECK(spu_output_pop(out, n) == n && !spu_output_available());
        out += n * 2; frames -= n;
    }
}
static void sound(uint32_t addr, unsigned blocks, int noise) {
    for (unsigned b = 0; b < blocks; b++) {
        uint8_t *p = spu_ram + addr + b * 16u;
        p[0] = noise ? (uint8_t)(2 + rnd(2)) : 1;
        p[1] = (uint8_t)((b ? 0 : 4) | (b + 1 == blocks ? 3 : 0));
        for (int i = 2; i < 16; i++) p[i] = noise ? (uint8_t)rnd(256) : 0x77;   /* or a constant */
    }
}
static void key(unsigned voice) { spu_write(0x1F801D88u + (voice < 16 ? 0 : 2), 1u << (voice & 15)); }
static void start(unsigned voice, uint32_t addr) {
    const uint32_t base = 0x1F801C00u + voice * 16u;
    spu_write(base, 0x1800); spu_write(base + 2, 0x1000);
    spu_write(base + 4, 0x1000); spu_write(base + 6, addr >> 3);
    spu_write(base + 8, 0x000F); spu_write(base + 10, 0x1FC0);
    key(voice);
}
/* A hall, as a game sets one up, and voices in it. */
static void power_on(uint32_t reverb_voices) {
    static const uint16_t hall[32] = {
        0x01A5,0x0139,0x6000,0x5000,0x4C00,0xB800,0xBC00,0xC000,0x6000,0x5C00,0x15BA,0x11BB,0x14C2,0x10BD,0x11BC,0x0DC1,
        0x11C0,0x0DC3,0x0DC0,0x09C1,0x0BC4,0x07C1,0x0A00,0x06CD,0x09C2,0x05C1,0x05C0,0x041A,0x0274,0x013A,0x7000,0x7000 };
    guest_cycles = 0; irqs = 0; rng = 1; cleaner = false;
    spu_init();
    sound(0x2000, 8, 1); sound(0x3000, 5, 1); sound(0x4000, 2, 0);
    spu_write(0x1F801DA2u, WORK >> 3);
    for (int i = 0; i < 32; i++) spu_write(0x1F801DC0u + (uint32_t)i * 2u, hall[i]);
    spu_write(0x1F801D84u, 0x3000); spu_write(0x1F801D86u, 0x3000);
    spu_write(0x1F801D98u, reverb_voices & 0xFFFF); spu_write(0x1F801D9Au, reverb_voices >> 16);
    spu_write(0x1F801DAAu, 0xC081);
    spu_write(0x1F801D80u, 0x3FFF); spu_write(0x1F801D82u, 0x3FFF);
    spu_write(0x1F801DB0u, 0x4000); spu_write(0x1F801DB2u, 0x4000);
}
static int worst(const int16_t *a, const int16_t *b, uint32_t n) {
    int w = 0;
    for (uint32_t i = 0; i < n * 2; i++) { const int d = abs(a[i] - (b ? b[i] : 0)); if (d > w) w = d; }
    return w;
}
static int16_t a[RATE * 8], b[RATE * 8];

/* Everything a guest can do to the SPU at random; what it can see, digested. */
static uint64_t seen;
static void see(const void *data, size_t n) {
    for (const uint8_t *p = data; n--; p++) seen = (seen ^ *p) * 0x100000001B3ull;
}
static void guest(int gains, int16_t *out, uint32_t *samples) {
    static uint8_t wire[1 << 16];
    uint32_t host = 77;
    power_on(0x00FFF0FFu); seen = 0xCBF29CE484222325ull; *samples = 0;
    spu_write(0x1F801DA4u, (WORK + 0x3000) >> 3);
    for (int turn = 0; turn < 1500; turn++) {
        const unsigned voice = rnd(24), what = rnd(12);
        const uint32_t base = 0x1F801C00u + voice * 16u;
        int16_t cd[128];
        if (what < 4) { start(voice, 0x2000 + rnd(3) * 0x1000); spu_write(base + 4, rnd(0x3000)); }
        else if (what == 4) spu_write(0x1F801D8Cu + (voice < 16 ? 0 : 2), 1u << (voice & 15));
        else if (what == 5) spu_write(base + rnd(2) * 2, rnd(0x10000));
        else if (what == 6) spu_write(0x1F801D90u + rnd(6) * 2, rnd(0x10000));       /* PMON, NON, EON */
        else if (what == 7) { for (int i = 0; i < 128; i++) cd[i] = (int16_t)rnd(0x10000); spu_cd_audio_push(cd, 64); }
        else if (what == 8) { spu_write(0x1F801DA6u, (WORK + rnd(0xF000)) >> 3); for (int i = 0; i < 64; i++) spu_dma_write(rnd(2) ? 0 : rnd(0x7FFFFFFF)); }
        else if (what == 9) { spu_write(0x1F801DA6u, rnd(0x10000)); for (int i = 0; i < 64; i++) { const uint32_t w = spu_dma_read(); see(&w, 4); } }
        else if (what == 10) spu_write(0x1F801DAAu, 0xC001 | (rnd(8) ? 0x80 : 0) | (rnd(2) << 2) | 0x40 | rnd(16) << 8);
        else { const uint32_t w = spu_read(base + 12) ^ spu_read(0x1F801D9Cu) << 1 ^ spu_read(0x1F801DAEu) << 2; see(&w, 4); }
        for (int i = 0; gains && i < 3; i++) {          /* the host's own dice */
            host = host * 1103515245u + 12345u;
            const unsigned q12 = gains == 1 ? 4096 : host & 0x10000 ? (host >> 17) % 5000 : host & 0x20000 ? 0 : 4096;
            if ((host >> 8) % 26 == 25) spu_set_cd_gain(q12); else spu_set_voice_gain((host >> 8) % 26, q12);
        }
        const uint32_t n = 1 + rnd(190);
        render(out + *samples * 2, n); *samples += n;
        if (turn % 50 == 0) {
            CHECK(spu_snapshot_bytes() <= sizeof wire);
            spu_snapshot_write(wire);
            see(wire, spu_snapshot_bytes()); see(spu_ram, sizeof spu_ram); see(&irqs, sizeof irqs);
        }
    }
}
static void guest_can_not_tell(void) {
    static int16_t c[RATE * 8];
    uint32_t n, m;
    guest(0, a, &n); const uint64_t plain = seen;
    CHECK(irqs && n * 2 < sizeof a / sizeof *a);
    guest(1, b, &m); CHECK(seen == plain && m == n && !mix_apart && !worst(a, b, n));
    guest(2, c, &m); CHECK(seen == plain && m == n && mix_apart && worst(a, c, n) > 1000);
}

/* Music and an effect in one hall: without the music it is the effect alone. */
static void two(int music, int effect, int16_t *out, uint32_t frames) {
    power_on(1u << MUSIC | 1u << EFFECT);
    if (music >= 0) { spu_set_voice_gain(MUSIC, (unsigned)music); start(MUSIC, 0x2000); }
    if (effect >= 0) { spu_set_voice_gain(EFFECT, (unsigned)effect); start(EFFECT, 0x3000); }
    render(out, frames);
}
static void heard(void) {
    const uint32_t n = RATE * 2;
    two(0, -1, a, n);
    CHECK(!worst(a, NULL, n));                          /* no dry sound, no reverb */
    int16_t capture = 0;
    for (int i = 0; i < 0x400; i++) capture |= (int16_t)spu_ram[0x800 + i];
    CHECK(capture && rev_out_l);                        /* the console has both */
    two(0, 4096, a, n); two(-1, 4096, b, n);
    CHECK(worst(b, NULL, n) > 1000 && !worst(a, b, n));
    two(4096, -1, a, n); two(2048, -1, b, n);
    for (uint32_t i = 0; i < n * 2; i++) CHECK(abs(a[i] - 2 * b[i]) <= 24);
    two(9999, 4096, a, n); two(4096, 4096, b, n);
    CHECK(!worst(a, b, n));                             /* more than 4096 is 4096 */
    spu_set_voice_gain(24, 0); spu_set_voice_gain(~0u, 0);
    CHECK(!gain_any());
    /* The SPU does not run, so no IRQ comes early. */
    guest_cycles += 5000; const uint64_t ran = render_frames;
    spu_set_voice_gain(MUSIC, 0); spu_set_cd_gain(0);
    CHECK(render_frames == ran);
}

/* A constant sound: every jump of the output is the gain's own. */
static int jump(const int16_t *p, uint32_t n) {
    int w = 0;
    for (uint32_t i = 1; i < n; i++) if (abs(p[i * 2] - p[i * 2 - 2]) > w) w = abs(p[i * 2] - p[i * 2 - 2]);
    return w;
}
static void no_clicks(void) {
    power_on(0); start(MUSIC, 0x4000); render(a, 2000);
    const int full = a[1999 * 2];
    CHECK(abs(full) > 2000 && jump(a + 1000 * 2, 1000) == 0);
    spu_set_voice_gain(MUSIC, 0); render(a, 400);
    CHECK(abs(a[0]) > abs(full) * 9 / 10 && !worst(a + 221 * 2, NULL, 179) && jump(a, 400) <= abs(full) / 200 + 2);
    spu_set_voice_gain(MUSIC, 4096); render(a, 400);
    CHECK(abs(a[0]) < abs(full) / 10 && a[221 * 2] == full && jump(a, 400) <= abs(full) / 200 + 2);
    /* Keyed on again: the new gain from its first sample, set before or after. */
    for (int after = 0; after < 2; after++) {
        if (after) start(MUSIC, 0x4000);
        spu_set_voice_gain(MUSIC, 0);
        if (!after) start(MUSIC, 0x4000);
        render(a, 400); CHECK(!worst(a, NULL, 400));
        spu_set_voice_gain(MUSIC, 4096); render(a, 400);
    }
}

/* Back at 4096 the second reverb ends, and nobody hears it end. */
static void ends(void) {
    two(0, 4096, a, RATE);
    spu_set_voice_gain(MUSIC, 4096);
    uint32_t n = 0;
    while (mix_apart && n < RATE * 60u) { render(a, 441); n += 441; CHECK(jump(a, 441) < 32000); }
    CHECK(!mix_apart);
    printf("second reverb ended after %.1f s\n", n / 44100.0);
}

static void cd(int gain, int16_t *out, uint32_t frames) {
    int16_t pcm[1024];
    power_on(0); spu_write(0x1F801DAAu, 0xC085);
    if (gain >= 0) spu_set_cd_gain((unsigned)gain);
    for (uint32_t at = 0; at < frames; at += 512) {
        for (int i = 0; i < 1024; i++) pcm[i] = (int16_t)(rnd(20000) - 10000);
        spu_cd_audio_push(pcm, 512);
        render(out + at * 2, 512);
    }
}
static void cd_audio(void) {
    const uint32_t n = 512 * 100;
    cd(0, a, n); CHECK(!worst(a, NULL, n) && rev_out_l);
    cd(-1, a, n); CHECK(worst(a, NULL, n) > 1000);
    cd(4096, b, n); CHECK(!worst(a, b, n));
    cd(2048, b, n); for (uint32_t i = 0; i < n * 2; i++) CHECK(abs(a[i] - 2 * b[i]) <= 24);
}

/* A state load keeps the player's volumes, and a rollback of a few frames is
 * not noticed: the reverb's level stays, what was turned down does not ring. */
static uint8_t wire[1 << 16], ram[SPU_RAM_SIZE];
static uint64_t saved_at;
static void save(void) { spu_snapshot_write(wire); memcpy(ram, spu_ram, sizeof ram); saved_at = guest_cycles; }
static void load(void) {
    guest_cycles = saved_at;
    CHECK(spu_snapshot_read(wire, spu_snapshot_bytes()));
    memcpy(spu_ram, ram, sizeof ram);
}
static double energy(const int16_t *p, const int16_t *less, uint32_t n) {
    double e = 0;
    for (uint32_t i = 0; i < n * 2; i++) { const double d = p[i] - (less ? less[i] : 0); e += d * d; }
    return e;
}
static void loads(void) {
    two(0, 4096, a, RATE); save(); render(a, RATE);
    two(0, 4096, b, RATE);
    for (int again = 0; again < 8; again++) { render(b, 1470); load(); }
    render(b, RATE);
    const double level = energy(b, NULL, 8820) / energy(a, NULL, 8820), off = energy(a, b, RATE) / energy(a, NULL, RATE);
    printf("8 rollbacks: level %.3f, difference %.3f\n", level, off);
    CHECK(level > 0.9 && level < 1.1 && off < 0.05 && gain_cut[MUSIC] == 4096);

    two(0, -1, a, RATE); render(a, 1470); load(); render(a, RATE);
    CHECK(rev_out_l && worst(a, NULL, RATE));           /* the saved effect plays on, music does not: */
    two(0, -1, a, RATE); save(); render(a, 1470); load(); render(a, RATE);
    CHECK(rev_out_l && !worst(a, NULL, RATE));
    spu_write(0x1F801DA2u, (WORK - 0x8000) >> 3);       /* a state from elsewhere */
    render(a, 1000); load(); render(a, RATE);
    CHECK(rev_out_l && !worst(a, NULL, RATE));
    spu_init();
    CHECK(!gain_any() && !mix_apart);
}

/* The other mixer works from volumes it is handed. */
static void cleaner_sound(void) {
    int full[2] = { 0, 0 };
    for (int gain = 4096; gain >= 0; gain -= 2048) {
        power_on(0); cleaner = true;
        spu_set_voice_gain(MUSIC, (unsigned)gain);
        start(MUSIC, 0x4000); start(EFFECT, 0x4000);
        render(a, 64);
        if (!spu_shadow_tap_count()) { printf("no tap in this build\n"); return; }
        const SpuShadowVoiceTapPub *t = ((const SpuShadowFrameTapPub *)spu_shadow_tap_buffer())[40].voice;
        if (gain == 4096) { full[0] = t[MUSIC].vol_l; full[1] = t[MUSIC].vol_r; }
        CHECK(full[0] > 100 && t[MUSIC].vol_l == full[0] * gain / 4096 && t[MUSIC].vol_r == full[1] * gain / 4096);
        CHECK(t[EFFECT].vol_l == full[0]);
    }
}

int main(void) {
    guest_can_not_tell(); heard(); no_clicks(); ends(); cd_audio(); loads(); cleaner_sound();
    puts("spu_voice_gain: ok");
    return 0;
}
