#ifdef NDEBUG
#undef NDEBUG
#endif

/* Executable regression for the depth24 per-row movie upload record.
 *
 * A 24-bit present reads whatever VRAM holds under the display area. When a
 * movie starts, rows it has not uploaded yet still hold an earlier scene, and
 * a present showed them as a stale border around the movie. gpu.c now keeps
 * one flag per physical VRAM row: each completed CPU-to-VRAM upload while MDEC
 * is active sets them, and gpu_depth24_present_row blacks out rows whose flag
 * is clear. A movie that begins while the display is 15-bit clears the flags,
 * and so does leaving 24-bit. With MDEC idle (a 24-bit still image) every row
 * presents as before.
 *
 * Drives the real gpu.c with synthetic VRAM (every byte 0x12, so a decoded
 * pixel is 0xFF121212) and a scripted MDEC activity flag. Checks: a still
 * image stays visible; movie rows not uploaded present black; uploaded rows
 * keep their RGB bytes; a picture stays up when the decoder rests and
 * resumes; uploads wrap at physical row 512; leaving 24-bit drops the record;
 * the first upload counts even before anything saw MDEC start, and before the
 * display is 24-bit; a complete picture needs no cutover blank and no black
 * margin, an incomplete one keeps both; a current GPU
 * snapshot preserves valid and invalid rows despite different live coverage;
 * guest VRAM is never changed. The wire data fits the private checkpoint.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/gpu.c"

/* The shared stubs report MDEC idle; this test scripts it instead. */
#define mdec_recently_active gpu_exec_stub_mdec_recently_active
#include "gpu_exec_stubs.inc"
#undef mdec_recently_active

static int test_streaming;
int mdec_recently_active(uint32_t within_frames) {
    (void)within_frames;
    return test_streaming;
}

#define GRAY  0xFF121212u
#define BLACK 0xFF000000u

static int failures;
static GpuDisplayInfo di;
static uint32_t out[4];

static void check(uint32_t y, uint32_t want, const char *what) {
    gpu_depth24_present_row(&di, y, out, 4);
    if (out[0] != want || out[3] != want) {
        printf("FAIL: %s: row %u gave %08X, want %08X\n",
               what, (unsigned)y, (unsigned)out[0], (unsigned)want);
        failures++;
    }
}

static void upload(uint32_t y, uint32_t h) {
    vram_write_x = 0; vram_write_y = y; vram_write_w = 6; vram_write_h = h;
    gp0_commit_cpu_to_vram();
}

static void strip(uint32_t x, uint32_t w, uint32_t y, uint32_t h) {
    vram_write_x = x; vram_write_y = y; vram_write_w = w; vram_write_h = h;
    gp0_commit_cpu_to_vram();
}

static void want(int got, int expected, const char *what) {
    if (got != expected) {
        printf("FAIL: %s: %d, want %d\n", what, got, expected);
        failures++;
    }
}

/* 32 pixels of three bytes: 48 halfwords. */
static uint32_t right_edge(void) {
    static uint32_t canvas[32 * 4];
    GpuDisplayInfo d = di;
    d.width = 32; d.height = 4; d.screen_height = 4;
    d.display_y = 100;
    want(gpu_depth24_stage_scanout(&d, canvas, 32, 8), 4, "rows staged");
    return canvas[32 * 2 - 1];
}

static void picture_complete(void) {
    GpuDisplayInfo d = di;
    d.width = 32; d.height = 4; d.display_y = 100;
    gp1_display_mode(0);
    test_streaming = 1;
    want(gpu_depth24_picture_complete(&d, 32), 0, "nothing copied yet");
    strip(0, 24, 101, 2);
    gp1_display_mode(0x10);
    want(gpu_depth24_picture_complete(&d, 32), 0, "half the width copied");
    want(right_edge() == BLACK, 1, "margin beside an incomplete picture");
    strip(24, 24, 101, 2);
    want(gpu_depth24_picture_complete(&d, 32), 1, "letterboxed picture, whole width");
    strip(0, 24, 103, 1);
    want(gpu_depth24_picture_complete(&d, 32), 0, "one row not complete");
    gp1_display_mode(0);
    strip(0, 48, 101, 2);
    gp1_display_mode(0x10);
    want(gpu_depth24_picture_complete(&d, 32), 1, "copied before the switch");
    want(right_edge() == GRAY, 1, "no margin on a complete picture");
}

int main(void) {
    for (unsigned i = 0; i < 1024u * 512u; ++i) vram[i] = 0x1212;
    gp1_display_mode(0x10);
    check(20, GRAY, "24-bit still with MDEC idle stays visible");

    test_streaming = 1;
    check(20, BLACK, "movie row not uploaded this session");
    upload(20, 1);
    check(20, GRAY, "uploaded movie row keeps its RGB bytes");
    check(21, BLACK, "neighbour row is still not uploaded");

    test_streaming = 0;
    check(0, GRAY, "MDEC idle again");
    test_streaming = 1;
    check(20, GRAY, "a picture stays up when the decoder resumes after a rest");
    upload(20, 1);
    check(0, BLACK, "row 0 not uploaded");
    check(20, GRAY, "steady movie keeps the new upload");

    upload(511, 2);
    check(0, GRAY, "upload wraps at physical row 512");
    check(511, GRAY, "upload covers row 511");

    gp1_display_mode(0);
    gp1_display_mode(0x10);
    check(20, BLACK, "new 24-bit depth session drops the record");

    /* The movie copies its first picture, then switches the display over. */
    test_streaming = 0;
    gp1_display_mode(0);
    test_streaming = 1;
    upload(20, 1);
    gp1_display_mode(0x10);
    check(20, GRAY, "first picture copied before the switch to 24-bit");
    check(21, BLACK, "row beside a first picture copied before the switch");

    /* A 15-bit movie's rows are no pictures for the next one, though nothing
     * was uploaded in between. */
    gp1_display_mode(0);
    upload(21, 1);
    test_streaming = 0;
    gpu_vblank_tick();
    test_streaming = 1;
    upload(20, 1);
    gp1_display_mode(0x10);
    check(20, GRAY, "first picture of the second movie");
    check(21, BLACK, "a movie begun in 15-bit drops the earlier movie's rows");

    picture_complete();

    test_streaming = 0;
    check(20, GRAY, "MDEC idle before the first upload");
    test_streaming = 1;
    upload(20, 1);
    check(20, GRAY, "first upload counts before a present saw MDEC start");

    /* Use the actual GPU wire snapshot and frontend load notification.
     * The current snapshot keeps partial coverage, not the later live rows. */
    uint8_t snapshot[sizeof s_pass_regs];
    uint32_t snapshot_size = gpu_snapshot_bytes();
    assert(snapshot_size <= sizeof snapshot);
    gpu_snapshot_write(snapshot);
    for (int prior = 0; prior < 2; prior++) {
        test_streaming = 1;
        upload(0, 512);
        test_streaming = prior;
        check(21, GRAY, "later live rows are visible before restore");
        assert(gpu_snapshot_read(snapshot, snapshot_size));
        gpu_depth24_on_savestate_loaded();
        test_streaming = 1;
        check(20, GRAY, "restore keeps an already-uploaded movie row");
        check(21, BLACK, "restore keeps an unuploaded movie row black");
        upload(21, 1);
        check(21, GRAY, "new upload after restore remains visible");
    }

    test_streaming = 0;
    check(21, GRAY, "MDEC idle shows every row");
    if (vram[20u * 1024u] != 0x1212) {
        printf("FAIL: guest VRAM changed\n");
        failures++;
    }
    if (failures) {
        printf("depth24 row policy: %d failure(s)\n", failures);
        return 1;
    }
    printf("depth24 row policy: all checks passed\n");
    return 0;
}
