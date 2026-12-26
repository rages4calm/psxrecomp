#pragma once
/* Renderer fixtures have no guest CPU; exercise the neutral unavailable projection.
 * Atomic publication is covered independently by postfx_publication_test. */
#include "gte_postfx_projection.h"
#include "gpu.h"
static int fixture_projection_on;
void gte_postfx_projection_enable(int enabled) {fixture_projection_on = enabled;}
static GtePostfxProjection fixture_projection;         /* h 0: none */
int gte_postfx_projection_read(GtePostfxProjection *out) {*out=fixture_projection;return fixture_projection.h!=0;}
/* gpu.c's observer: a test that draws a picture tells it what gpu.c would. */
static GpuPictureTap fixture_picture_tap;
void gpu_set_picture_tap(GpuPictureTap tap) {fixture_picture_tap = tap;}
