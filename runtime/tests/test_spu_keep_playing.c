/* A title that loads faster than the original replaces SPU RAM while a sound
 * from it still plays. spu_keep_playing() must let that sound finish as if the
 * old contents were still there, and change nothing else. The reference is the
 * same SPU with the RAM left alone. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
static int fail_malloc;   /* counts down; the call that reaches 0 fails */
static int held;          /* blocks in use */
static void *test_malloc(size_t n) {
    void *p = fail_malloc && !--fail_malloc ? NULL : malloc(n);
    held += p != NULL;
    return p;
}
static void test_free(void *p) {held -= p != NULL; free(p);}
#define malloc test_malloc
#define free test_free
#include "../src/spu.c"
#undef malloc
#undef free
uint64_t s_frame_count;
static uint64_t guest_cycles;
static unsigned irqs;
uint64_t psx_get_cycle_count(void) {return guest_cycles;}
void audio_trace_pcm(int t,const int16_t *s,int n) {(void)t;(void)s;(void)n;}
void audio_trace_event(uint16_t k,uint32_t a,uint32_t b) {(void)k;(void)a;(void)b;}
void psx_irq_raise(uint32_t b,uint32_t d) {(void)b;(void)d;irqs++;}
uint32_t crc32_update(uint32_t c,const uint8_t *p,size_t n) {(void)p;(void)n;return c;}
bool spu_shadow_enabled(void) {return false;}
void spu_shadow_reset(void) {}
void spu_shadow_process(int16_t *p,int n) {(void)p;(void)n;}
#define CHECK(x) do {if(!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);exit(1);}}while(0)

#define MASK (SPU_RAM_SIZE - 1u)
#define BLOCKS (SPU_RAM_SIZE / 16u)
#define LOOP 3u        /* end, repeat */
#define STOP 1u        /* end */
#define LOOP_START 4u

static uint32_t rng = 1;
static uint32_t rnd(uint32_t n) {
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return rng % n;
}

/* The whole SPU, to run one start twice. */
typedef struct {
    uint8_t ram[SPU_RAM_SIZE], *regs;
    uint64_t cycles;
} Machine;
static void machine_save(Machine *m) {
    m->regs = realloc(m->regs, spu_snapshot_bytes());
    CHECK(m->regs);
    spu_snapshot_write(m->regs);
    memcpy(m->ram, spu_ram, sizeof m->ram);
    m->cycles = guest_cycles;
}
static void machine_load(const Machine *m) {
    guest_cycles = m->cycles;
    CHECK(spu_snapshot_read(m->regs, spu_snapshot_bytes()));
    memcpy(spu_ram, m->ram, sizeof m->ram);
}

static void render(int16_t *out, uint32_t frames) {
    guest_cycles += (uint64_t)frames * SPU_CYCLES_PER_SAMPLE;
    spu_catch_up();
    CHECK(spu_output_pop(out, frames) == frames && !spu_output_available());
}

/* Loud noise with random block flags, by the DMA port as a title's upload. */
static void upload(uint32_t addr, uint32_t bytes) {
    spu_write(0x1F801DA6u, addr >> 3);
    for (uint32_t i = 0; i < bytes; i += 4) {
        uint32_t word = rnd(0x7FFFFFFF) * 2u + rnd(2);
        if (!((addr + i) & 15u)) word = (word & 0xFFFF0000u) | (rnd(8) << 8) | rnd(3);
        spu_dma_write(word);
    }
}
static void sound(uint32_t addr, unsigned blocks, uint8_t first, uint8_t last) {
    for (unsigned b = 0; b < blocks; b++) {
        uint8_t *p = spu_ram + ((addr + b * 16u) & MASK);
        p[0] = (uint8_t)(rnd(5) << 4 | (3 + rnd(6)));
        p[1] = (uint8_t)((b ? 0 : first) | (b + 1 == blocks ? last : 0));
        for (int i = 2; i < 16; i++) p[i] = (uint8_t)rnd(256);
    }
}
static void start(unsigned voice, uint32_t addr, uint32_t repeat, uint16_t pitch) {
    const uint32_t base = 0x1F801C00u + voice * 16u;
    spu_write(base, 0x1800); spu_write(base + 2, 0x1000);
    spu_write(base + 4, pitch); spu_write(base + 6, addr >> 3);
    spu_write(base + 8, 0x000F); spu_write(base + 10, 0x1FC0);
    spu_write(0x1F801D88u + (voice < 16 ? 0 : 2), 1u << (voice & 15));
    spu_write(base + 14, repeat >> 3);
}
static void power_on(void) {
    guest_cycles = 0;
    spu_init();
    spu_write(0x1F801DAAu, 0xC000);
    spu_write(0x1F801D80u, 0x3FFF); spu_write(0x1F801D82u, 0x3FFF);
}

/* This build takes the section it writes. */
static void check_section(void) {
    const uint32_t n = spu_kept_snapshot_bytes();
    uint8_t *section = malloc(n + 1u);
    CHECK(section);
    spu_kept_snapshot_write(section);
    CHECK(spu_kept_snapshot_validate(section, n));
    free(section);
}

/* The blocks a voice will still fetch while it sounds, found by stepping it the
 * way the decoder does rather than by looking for runs. */
static uint32_t still_to_play(int voice, uint8_t *map) {
    uint32_t at = voices[voice].cur_addr, repeat = voices[voice].repeat_addr, n = 0;
    uint8_t flags = voices[voice].flags;
    memset(map, 0, BLOCKS);
    for (uint32_t step = 0; step < 4u * BLOCKS; step++) {
        if (flags & 1u) {
            if (!(flags & 2u)) break;
            at = repeat;
        }
        at &= MASK;
        n += !map[at / 16u];
        map[at / 16u] = 1;
        flags = spu_ram[at + 1u];
        if (flags & 4u) repeat = at;
        at += 16u;
    }
    return n;
}

/* One of each kind, with the range in the middle of what they play. */
static void test_kinds(void) {
    static Machine m;
    static int16_t want[2 * 6000], got[2 * 6000];
    const uint16_t none[8] = {0x1000, 0x1000, 0x1000, 0, 0x000F, 0x1FC0, 0, 0};
    uint8_t asset[64];
    power_on();
    sound(0, SPU_RAM_SIZE / 16u, 0, 0);
    sound(0x10000, 40, 0, STOP);                    /* 1: a one-shot */
    sound(0x20000, 30, LOOP_START, LOOP);           /* 2: loops from its start */
    sound(0x30000, 60, 0, LOOP); spu_ram[0x30201] |= LOOP_START;   /* 3: loop in the middle */
    sound(0x40000, 20, 0, LOOP); sound(0x50000, 25, 0, LOOP);      /* 4: loops elsewhere, by register */
    sound(0x60000, 20, LOOP_START, LOOP);           /* 5: not in the range */
    memcpy(asset, spu_ram + 0x20000, 64); asset[49] = LOOP;
    CHECK(spu_register_sample_bank(1, asset, sizeof asset));
    start(1, 0x10000, 0, 0x1000); start(2, 0x20000, 0, 0x0800); start(3, 0x30000, 0, 0x1200);
    start(4, 0x40000, 0x50000, 0x1000); start(5, 0x60000, 0x60000, 0x0C00);
    CHECK(spu_bind_next_voice_bank(6, 1)); start(6, 0, 0, 0x1000);
    CHECK(spu_private_voice_play(0, 1, none, 0));
    render(want, 300);
    machine_save(&m);
    render(want, 6000);

    /* The upload is heard: the comparison below can fail. */
    machine_load(&m);
    upload(0x10000, 0x50000);
    render(got, 6000);
    CHECK(memcmp(want, got, sizeof want));

    /* No voice reads the range, or it is no range. */
    machine_load(&m);
    CHECK(!spu_keep_playing(0x70000, 0x1000) && !spu_keep_playing(0x10000, 0));
    CHECK(!spu_keep_playing(SPU_RAM_SIZE, 16) && !spu_keep_playing(0, SPU_RAM_SIZE + 1u));
    CHECK(!spu_keep_playing(0x10000 + 40 * 16, 0x10000 - 40 * 16));
    CHECK(!spu_keep_playing(0x10000, 16));          /* already played */
    CHECK(!spu_kept_snapshot_bytes());

    CHECK(spu_keep_playing(0x10000, 0x50000) == 4);
    CHECK(kept[1].data && kept[2].data && kept[3].data && kept[4].data);
    CHECK(kept[2].bytes[0] + kept[2].bytes[1] == 30 * 16);
    CHECK(kept[4].start[1] == 0x50000 && kept[4].bytes[1] == 25 * 16);
    CHECK(!spu_keep_playing(0x10000, 0x50000));     /* they no longer read it */
    upload(0x10000, 0x50000);
    render(got, 6000);
    CHECK(!memcmp(want, got, sizeof want));
    CHECK(!voices[1].active && !kept[1].data);      /* over: the copy is gone */
    CHECK(kept[2].data && kept[3].data && kept[4].data);

    /* KEYOFF keeps the release; the next KEYON plays what is in SPU RAM now. */
    key_off(1u << 2);
    CHECK(kept[2].data);
    start(3, 0x30000, 0, 0x1200);
    CHECK(!kept[3].data && voices[3].active);
    CHECK(voice_block(3, 0x30000) == spu_ram + 0x30000);
    /* A loop address written later: inside the kept sound, or in SPU RAM. */
    spu_write(0x1F801C00u + 4 * 16 + 14, 0x50020 >> 3);
    CHECK(voices[4].repeat_addr == 0x50020 && voice_block(4, 0x50020) == kept[4].data + kept[4].bytes[0] + 0x20);
    CHECK(voice_block(4, 0x60000) == spu_ram + 0x60000);
    CHECK(kept[4].data);
    spu_write(0x1F801C00u + 4 * 16 + 14, 0x60000 >> 3);
    render(got, 6000);                              /* the loop goes there: from now on SPU RAM */
    CHECK(voices[4].active && !kept[4].data && voices[4].cur_addr >= 0x60000);
    spu_init();
    CHECK(!spu_kept_snapshot_bytes());
    free(m.regs);
}

/* The voice still fetches from its address: the IRQ compare and ENDX see it. */
static void test_hardware_view(void) {
    int16_t pcm[2 * 400];
    power_on();
    sound(0x10000, 10, LOOP_START, LOOP);
    start(1, 0x10000, 0, 0x1000);
    render(pcm, 30);
    CHECK(spu_keep_playing(0x10000, 160) == 1);
    memset(spu_ram + 0x10000, 0, 160);
    spu_write(0x1F801DA4u, 0x10060 >> 3); spu_write(0x1F801DAAu, 0xC040);
    irqs = 0;
    render(pcm, 28 * 4);
    CHECK(!irqs && !(spu_read(0x1F801D9Cu) & 2u));
    render(pcm, 28 * 6);
    CHECK(irqs == 1 && (spu_read(0x1F801D9Cu) & 2u));
    CHECK(spu_read(0x1F801C1Eu) == 0x10000 >> 3);   /* loop start latched from the copy */
}

/* A sound without an end runs into memory the SPU writes all the time, the
 * reverb area or the capture buffers. It is heard there as it is, not as it was
 * when the voice got its copy. */
static void test_own_memory(int reverb) {
    static Machine m;
    static int16_t want[2 * 12000], got[2 * 12000];
    const uint32_t end = reverb ? 0x7E000 : SPU_RAM_SIZE;
    power_on();
    spu_write(0x1F801DA2u, 0x7E000 >> 3);
    if (reverb) {
        spu_write(0x1F801DAAu, 0xC080);
        for (uint32_t r = 0x1F801DC0u; r < 0x1F801E00u; r += 2) spu_write(r, 0x100u + (r & 63u) * 8u);
        spu_write(0x1F801D84u, 0x3000); spu_write(0x1F801D86u, 0x3000);
        spu_write(0x1F801D98u, 0xFFFF); spu_write(0x1F801DFCu, 0x4000); spu_write(0x1F801DFEu, 0x4000);
    }
    sound(end - 0x400, 64, 0, 0);
    sound(0x20000, 70, LOOP_START, LOOP);
    start(1, 0x20000, 0, 0x1000); start(2, end - 0x400, end - 0x400, 0x1000);
    render(got, 200);
    machine_save(&m);
    render(want, 12000);
    machine_load(&m);
    CHECK(spu_keep_playing(end - 0x100, 0x80) == 1 && !kept[1].data);
    CHECK(kept[2].start[0] < end - 0x100 && kept[2].start[0] + kept[2].bytes[0] >= end);
    upload(end - 0x100, 0x80);
    render(got, 12000);
    CHECK(!memcmp(want, got, sizeof want));
}

/* Silent capture buffers have no end mark either: the voice goes on into the
 * sound behind them, which is replaced too. */
static void test_through_own_memory(void) {
    static Machine m;
    static int16_t want[2 * 14000], got[2 * 14000];
    const uint32_t at = SPU_RAM_SIZE - 0x400;
    power_on();
    sound(0x1000, 100, 0, LOOP);
    sound(at, 64, 0, 0);
    start(5, at, at, 0x1000);
    render(got, 200);
    machine_save(&m);
    render(want, 14000);
    machine_load(&m);
    CHECK(spu_keep_playing(at, 0x400) == 1);
    upload(at, 0x400);
    CHECK(spu_keep_playing(0, 0x1000) == 0);   /* no copy helps there */
    CHECK(spu_keep_playing(0x1000, 0x640) <= 1);
    upload(0x1000, 0x640);
    render(got, 14000);
    CHECK(!memcmp(want, got, sizeof want));
    free(m.regs);
}

/* The loop address moved out of the copy after the call: to a sound that is
 * replaced next, or to the one right behind the copy's first or second run. */
static void test_moved_loop(uint32_t repeat, uint32_t moved, int again) {
    static Machine m;
    static int16_t want[2 * 6000], got[2 * 6000];
    power_on();
    sound(0, SPU_RAM_SIZE / 16u, 0, 0);
    sound(0x20000, 60, 0, LOOP); sound(0x203C0, 20, 0, LOOP);
    sound(0x50000, 25, 0, LOOP); sound(0x50190, 20, 0, LOOP);
    start(2, 0x20000, repeat, 0x1000);
    render(got, 100);
    machine_save(&m);
    spu_write(0x1F801C2Eu, moved >> 3);
    render(want, 6000);
    machine_load(&m);
    CHECK(spu_keep_playing(0x20000, 960) == 1);
    upload(0x20000, 960);
    spu_write(0x1F801C2Eu, moved >> 3);
    if (again) {
        CHECK(spu_keep_playing(moved, 400) == 1);
        upload(moved, 400);
    }
    render(got, 6000);
    CHECK(!memcmp(want, got, sizeof want));
    free(m.regs); m.regs = NULL;
}

/* Which calls find a voice, and what the copies cost. */
static void test_calls(void) {
    static int16_t pcm[2 * 3000];
    static uint8_t asset[0x1040];
    const uint16_t regs[8] = {0x1000, 0x1000, 0x1000, 0, 0x000F, 0x1FC0, 0, 0};
    power_on();
    sound(0x20000, 30, 0, LOOP); sound(0x1000, 30, 0, LOOP); sound(0x60000, 4, 0, STOP);
    start(2, 0x20000, 0x20000, 0x1000);
    render(pcm, 1);
    const int before = held;
    for (uint32_t at = 0x20000; at < 0x20020; at++) CHECK(!spu_keep_playing(at, 0));
    CHECK(!spu_keep_playing(SPU_RAM_SIZE + 0x20000, 64));
    CHECK(spu_keep_playing(0, SPU_RAM_SIZE) == 1 && held == before + 1);
    start(3, 0x1000, 0x1000, 0x1000);
    render(pcm, 1);
    CHECK(spu_keep_playing(SPU_RAM_SIZE - 0x1000, 0x3000) == 1 && held == before + 2);

    /* The guest is further than the last sample made: that sound is over. */
    start(4, 0x60000, 0, 0x1000);
    render(pcm, 1);
    guest_cycles += 400ull * SPU_CYCLES_PER_SAMPLE;
    CHECK(!spu_keep_playing(0x60000, 64) && spu_output_pop(pcm, 400) == 400);

    /* A loop moved to another sound: one copy per voice, given back at the end. */
    spu_write(0x1F801C2Eu, 0x1000 >> 3);
    CHECK(spu_keep_playing(0x1000, 480) == 1 && held == before + 2);
    const uint32_t n = spu_kept_snapshot_bytes();
    uint8_t *section = malloc(n);
    CHECK(section);
    spu_kept_snapshot_write(section);
    const uint8_t *copy = kept[2].data;
    CHECK(spu_kept_snapshot_validate(section, n) && kept[2].data == copy);
    CHECK(spu_kept_snapshot_read(section, n) && kept[2].data != copy && held == before + 2);
    free(section);
    start(2, 0x20000, 0x20000, 0x1000); start(3, 0x20000, 0x20000, 0x1000);
    CHECK(held == before);
    render(pcm, 1);
    fail_malloc = 1;                                /* no memory for the first */
    CHECK(spu_keep_playing(0x20000, 480) == 1 && !kept[2].data && kept[3].data);
    spu_init();
    CHECK(held == 0);

    /* Voices that read no SPU RAM at all. */
    power_on();
    asset[49] = STOP;
    CHECK(spu_register_sample_bank(1, asset, sizeof asset));
    CHECK(spu_bind_next_voice_bank(6, 1)); start(6, 0x1000, 0, 0x1000);
    for (unsigned slot = 0; slot < SPU_PRIVATE_VOICES; slot++) CHECK(spu_private_voice_play(slot, 1, regs, 0));
    render(pcm, 1);
    CHECK(!spu_keep_playing(0x1000, 64));
    render(pcm, 400);
    CHECK(!spu_private_voice_active());
}

/* Voice addresses that only a damaged state has. */
static void test_damaged_voice(void) {
    static const uint32_t bad[][2] = {
        {0x20008, 0x20000}, {0x20000, 0x20108}, {SPU_RAM_SIZE - 8u, 0x20000}, {0x20000, SPU_RAM_SIZE - 8u},
        {SPU_RAM_SIZE + 0x20000, 0x20000}, {0x20000, SPU_RAM_SIZE + 0x50000}, {0xFFFFFFFFu, 0xFFFFFFFFu}};
    static int16_t pcm[2 * 3000];
    for (unsigned i = 0; i < 2 * sizeof bad / sizeof bad[0]; i++) {
        power_on();
        sound(0, SPU_RAM_SIZE / 16u, 0, 0);
        sound(0x20000, 30, 0, LOOP); sound(0x50000, 30, 0, LOOP);
        start(2, 0x20000, 0x20000, 0x1000);
        render(pcm, 1);
        voices[2].cur_addr = bad[i / 2][0]; voices[2].repeat_addr = bad[i / 2][1];
        voices[2].flags = i & 1 ? LOOP : 0;
        spu_keep_playing(0, SPU_RAM_SIZE - 16u);
        check_section();
        for (uint32_t at = 0; at <= SPU_RAM_SIZE - 16u; at += 8) {
            const uint8_t *p = voice_block(2, at), *copy = kept[2].data;
            CHECK(p == spu_ram + at || (copy && p >= copy && p + 16 <= copy + kept[2].bytes[0] + kept[2].bytes[1]));
        }
        render(pcm, 3000);
    }
}

/* A state made in between brings the copies back, and only its own. */
static void test_states(void) {
    static Machine m;
    static int16_t want[2 * 3000], got[2 * 3000];
    power_on();
    sound(0, SPU_RAM_SIZE / 16u, 0, 0);
    sound(0x7FF00, 16, 0, LOOP);                    /* up to the end of SPU RAM, */
    sound(0x40000, 9, 0, LOOP);                     /* then here */
    sound(0x20000, 70, LOOP_START, LOOP);
    start(3, 0x7FF00, 0x40000, 0x1000); start(17, 0x20000, 0, 0x1000);
    render(got, 100);
    CHECK(spu_keep_playing(0x7FFF8, 16) == 1);      /* the range goes over the end */
    CHECK(kept[3].bytes[1] == 9 * 16);
    CHECK(spu_keep_playing(0x20000, 0x400) == 1);
    upload(0x20000, 0x400); upload(0x7FFF0, 0x400);
    machine_save(&m);
    const uint32_t n = spu_kept_snapshot_bytes();
    uint8_t *section = malloc(n + 1u), *again = malloc(n);
    CHECK(n > 2u * SPU_KEPT_WIRE_BYTES && section && again);
    spu_kept_snapshot_write(section);
    CHECK(spu_kept_snapshot_validate(section, n));
    render(want, 3000);

    /* Another sound has a copy when the state is loaded. */
    start(3, 0x30000, 0x30000, 0x1000); start(5, 0x40000, 0x40000, 0x1000);
    CHECK(spu_keep_playing(0x30000, 0x20000) == 2);
    machine_load(&m);
    CHECK(!spu_kept_snapshot_bytes());              /* a state without the section */
    CHECK(spu_kept_snapshot_read(section, n) && spu_kept_snapshot_bytes() == n);
    spu_kept_snapshot_write(again);
    CHECK(!memcmp(section, again, n));
    render(got, 3000);
    CHECK(!memcmp(want, got, sizeof want));

    /* No memory for a copy: that voice reads SPU RAM, the state still loads. */
    machine_load(&m);
    fail_malloc = 1;
    CHECK(spu_kept_snapshot_read(section, n) && !kept[3].data && kept[17].data);
    CHECK(voice_block(3, 0x40000) == spu_ram + 0x40000);

    /* A damaged section is refused before anything is loaded. */
    CHECK(spu_kept_snapshot_validate(section, 0));
    for (uint32_t cut = 1; cut < n; cut += cut < 64 ? 1 : 61)
        CHECK(!spu_kept_snapshot_validate(section, cut) || cut == SPU_KEPT_WIRE_BYTES + kept[3].bytes[0] + kept[3].bytes[1]);
    section[n] = 0;
    CHECK(!spu_kept_snapshot_validate(section, n + 1u));
    static const struct {uint32_t at, value;} bad[] = {
        {0, 24}, {0, 17}, {4, 8}, {4, SPU_RAM_SIZE}, {8, 24}, {12, 0}, {12, 24},
        {12, SPU_RAM_SIZE + 16u}, {12, 0xFFFFFFF0u}, {16, 16}, {16, 0xFFFFFFF0u}};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        PstW w;
        memcpy(section, again, n);
        pst_w_init(&w, section + bad[i].at, 4);
        CHECK(pst_w_u32(&w, bad[i].value));
        CHECK(!spu_kept_snapshot_validate(section, n));
    }
    free(section); free(again); free(m.regs);

    /* One record alone: voice, start[2], bytes[2], then so many bytes of data,
     * which could be read as a record too. */
    static const struct {uint32_t record[10], data; int good;} one[] = {
        {{23, 0x1000, 0, 32, 0}, 32, 1}, {{24, 0x1000, 0, 32, 0}, 32, 0}, {{48, 0x1000, 0, 32, 0}, 32, 0},
        {{3, 0x1000, 0, 0, 0}, 0, 0}, {{3, 0x1000, 0x2000, 0, 16}, 16, 0}, {{3, 0x1000, 0, 24, 0}, 24, 0},
        {{3, 0x1000, 0x2000, 16, 0xFFFFFFF0u}, 0, 0}, {{3, 0x1000, 0, 48, 0, 4, 0x2000, 0, 16, 0}, 36, 0}};
    for (size_t i = 0; i < sizeof one / sizeof one[0]; i++) {
        uint8_t alone[SPU_KEPT_WIRE_BYTES + 36] = {0};
        PstW w;
        pst_w_init(&w, alone, sizeof alone);
        for (int k = 0; k < 10; k++) pst_w_u32(&w, one[i].record[k]);
        CHECK(spu_kept_snapshot_validate(alone, SPU_KEPT_WIRE_BYTES + one[i].data) == one[i].good);
    }
}

/* Any layout of flags, any voices, any moment, any range. The sounds stay clear
 * of the capture buffers, which the SPU itself keeps writing. */
static void test_random(unsigned rounds) {
    static Machine m;
    static int16_t want[2 * 1500], got[2 * 1500], lead[2 * 400];
    static uint8_t map[BLOCKS];
    unsigned kept_voices = 0, heard = 0;
    power_on();
    sound(0, SPU_RAM_SIZE / 16u, 0, 0);
    for (unsigned round = 0; round < rounds; round++) {
        const uint32_t area = 0x1000 + rnd(BLOCKS - 0x300) * 16u;
        for (unsigned b = 0; b < 96; b++) {
            const unsigned kind = rnd(24);
            spu_ram[((area + b * 16u) & MASK) + 1u] =
                (uint8_t)(kind < 3 ? LOOP : kind == 3 ? STOP : kind < 6 ? LOOP_START : kind == 6 ? 7 : 0);
        }
        for (unsigned v = 0; v < 6; v++)
            start(v * 4, (area + rnd(96) * 16u) & MASK, (area + rnd(96) * 16u) & MASK,
                  (uint16_t)(0x400 + rnd(0x3000)));
        render(lead, 1 + rnd(400));
        const uint32_t first = (area + rnd(96 * 2) * 8u) & MASK, bytes = 8u * (1 + rnd(100));
        machine_save(&m);
        render(want, 1500);
        machine_load(&m);
        uint32_t expect = 0;
        for (int v = 0; v < SPU_VOICE_COUNT; v++) {
            uint32_t n = still_to_play(v, map), touches = 0;
            for (uint32_t b = 0; b < bytes; b += 8) touches |= map[((first + b) & MASK) / 16u];
            touches = touches && voices[v].active;
            expect += touches;
            KeptSamples runs;
            const int found = voices[v].active && voice_remaining(v, first, bytes, &runs);
            CHECK(found == (int)touches);
            if (!voices[v].active) continue;
            CHECK(runs.bytes[0] + runs.bytes[1] == n * 16u);
            for (int run = 0; run < 2; run++)
                for (uint32_t at = 0; at < runs.bytes[run]; at += 16u)
                    CHECK(map[((runs.start[run] + at) & MASK) / 16u]);
        }
        CHECK(spu_keep_playing(first, bytes) == (int)expect);
        check_section();
        kept_voices += expect;
        upload(first, (bytes + 3u) & ~3u);
        /* A second upload elsewhere leaves the copies in use alone. */
        const uint32_t second = (area + rnd(96) * 16u) & MASK;
        spu_keep_playing(second, 256);
        upload(second, 256);
        render(got, 1500);
        CHECK(!memcmp(want, got, sizeof want));
        machine_load(&m);
        upload(first, (bytes + 3u) & ~3u);
        render(got, 1500);
        heard += memcmp(want, got, sizeof want) != 0;
    }
    /* Without the call most of these uploads are heard. */
    CHECK(kept_voices > rounds && heard > rounds / 2);
    free(m.regs);
}

int main(void) {
    test_kinds();
    test_hardware_view();
    test_own_memory(0);
    test_own_memory(1);
    test_through_own_memory();
    test_moved_loop(0x20000, 0x50000, 1);
    test_moved_loop(0x20000, 0x203C0, 0);
    test_moved_loop(0x50000, 0x50190, 0);
    test_calls();
    test_damaged_voice();
    test_states();
    test_random(400);
    puts("SPU keep-playing checks passed");
    return 0;
}
