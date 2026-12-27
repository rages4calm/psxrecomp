/* A game fades a palette: its pictures stay, with the fade on the draw
 * (gpu_hd_textures_set_palette_source). The real session, tracker, matcher and
 * decoder run; only the GL side is a stub. */
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb_image.h"
#include "gpu_hd_textures.h"
#include "gpu_gl_renderer.h"
#include "hashed_texture_pack.h"
#include "psx_path_utf8.h"
#include "../src/png_write.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

extern "C" {
void gl_renderer_set_hd_texture_mode(int) {}
int gl_renderer_hd_texture_mode(void) { return 1; }
void gl_renderer_clear_hd_texture_cache(void) {}
void gl_renderer_invalidate_present(void) {}
void gl_renderer_render_thread_sync(const char*) {}
int gl_renderer_hd_texture_cached(uint64_t, uint64_t, uint32_t*, uint32_t*) { return 0; }
}

namespace fs = std::filesystem;
namespace {
int failures = 0;
void check(bool ok, const char* what) { if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; } }

/* 4bpp texels, 128 wide and 32 high, at (64,0). Its palettes are rows 300 and
 * 301, 256 colours each, the original of every one is kept beside it. */
enum { UW = 32, UH = 32, ROW = 300, ROWS = 2, WIDTH = 256 };
std::vector<uint16_t> vram(1024 * 512);
uint16_t before[ROWS][WIDTH];
int asked, told = 1;                    /* the title's answer */
int original_of(int x, int y, int count, const uint16_t* live, uint16_t* original) {
    ++asked;
    check(!std::memcmp(live, original, size_t(count) * 2), "the answer starts as the live words");
    if (!told || y < ROW || y >= ROW + ROWS || x + count > WIDTH) return 0;
    std::copy_n(before[y - ROW] + x, count, original);
    return 1;
}
void write(int x, int y, int w, int h, const uint16_t* words) {
    for (int row = 0; row < h; ++row) std::copy_n(words + row * w, w, vram.data() + (y + row) * 1024 + x);
    gpu_hd_textures_track_upload(x, y, w, h, words);
    gpu_hd_textures_ask_palettes(x, y, w, h, words, gpu_hd_textures_set_palette_original);
}
template <typename Change> void palettes(Change change) {
    std::vector<uint16_t> live(ROWS * WIDTH);
    for (int i = 0; i < ROWS * WIDTH; ++i) {
        const uint16_t from = before[i / WIDTH][i % WIDTH];
        int c[3];
        for (int k = 0; k < 3; ++k) c[k] = std::clamp(int(change(from >> (k * 5) & 31, k)), 0, 31);
        live[i] = from ? uint16_t(c[0] | c[1] << 5 | c[2] << 10 | (from & 0x8000)) : 0;
    }
    write(0, ROW, WIDTH, ROWS, live.data());
}
void plain() { palettes([](int c, int) { return c; }); }

void picture(const fs::path& root, unsigned x, unsigned width, unsigned clut, const uint16_t* palette, unsigned colours, uint8_t red) {
    HashedTextureKey key{};
    key.source_hash = hashed_texture_hash_rect(vram.data(), vram.size(), 64, 0, UW, UH);
    key.source_width_words = UW; key.source_height = UH;
    key.offset_x = uint16_t(x); key.width = uint16_t(width); key.height = UH;
    key.kind = HASHED_TEXTURE_UPLOAD; key.depth = HD_TEXTURE_DEPTH_4BPP; key.palette_max = uint8_t(colours - 1);
    key.palette_hash = hashed_texture_hash_words_le(palette + clut * 16, colours);
    char name[256];
    check(hashed_texture_format_name(&key, name, sizeof(name)) == 1, "name");
    fs::create_directories(root / "replacements");
    const unsigned w = width * 2, h = UH * 2;
    std::vector<uint8_t> pixels(size_t(w) * h * 4, 255);
    for (unsigned i = 0; i < w * h; ++i) pixels[i * 4] = red;
    FILE* out = std::fopen((root / "replacements" / (std::string(name) + ".png")).string().c_str(), "wb");
    check(out && png_write_rgba(out, pixels.data(), w, h) == 1, "write a picture");
    if (out) std::fclose(out);
}
struct Shown { int found = 0, mode = 0, red = -1; uint64_t key = 0; GpuHdFade fade{}; };
Shown draw(unsigned clut, int last = 63, int row = ROW) {
    const int limits[4] = {0, 0, last, UH - 1};
    GpuHdTextureImage image{};
    Shown s;
    s.found = gpu_hd_textures_acquire_draw(1, uint16_t(clut * 16), uint16_t(row), limits, 0, 0, &image);
    if (s.found) { s.mode = image.alpha_mode; s.red = image.rgba[0]; s.key = image.cache_key; s.fade = image.fade; }
    gpu_hd_textures_release_image(&image);
    return s;
}
Shown ready(unsigned clut, int last = 63, int row = ROW) {
    Shown s = draw(clut, last, row);
    for (int i = 0; i < 10000 && !s.found; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); s = draw(clut, last, row); }
    return s;
}
bool as_painted(const Shown& s) {
    const GpuHdFade none{};
    return s.found && !std::memcmp(&s.fade, &none, sizeof(none));
}
/* The furthest any colour of the CLUT is from the live one, in 31sts. */
double off_by(const Shown& s, unsigned clut) {
    double worst = 0;
    for (unsigned i = clut * 16; i < clut * 16 + 16; ++i) {
        if (!before[0][i]) continue;
        for (int k = 0; k < 3; ++k) {
            const double from = (before[0][i] >> (k * 5) & 31) / 31.0, live = (vram[ROW * 1024 + i] >> (k * 5) & 31) / 31.0;
            worst = std::max(worst, std::fabs(std::clamp(from * (1 + s.fade.gain[k]) + s.fade.lift[k], 0.0, 1.0) - live) * 31);
        }
    }
    return worst;
}
GpuHdTextureDiag diag() { GpuHdTextureDiag d{}; gpu_hd_textures_get_diag(&d); return d; }
}

static void run(const fs::path& root) {
    for (unsigned y = 0; y < UH; ++y) for (unsigned x = 0; x < UW; ++x)
        vram[y * 1024 + 64 + x] = uint16_t((y * UW + x) * 7919 ^ 0xa51c);
    for (int i = 0; i < ROWS * WIDTH; ++i)
        before[i / WIDTH][i % WIDTH] = uint16_t(i % 16 ? (uint32_t(i) * 40503u >> 3 & 0x7FFF) | 1 | (i % 5 == 0) << 15 : 0);
    picture(root, 0, 64, 0, before[0], 16, 200);
    picture(root, 0, 64, 2, before[0], 8, 100);        /* made for the first eight colours */
    uint16_t dark[WIDTH];
    for (int i = 0; i < WIDTH; ++i) {
        const uint16_t c = before[0][i];
        dark[i] = uint16_t((c >> 1 & 0x3DEF) | (c & 0x8000));
    }
    picture(root, 0, 64, 0, dark, 16, 60);             /* the pack's own for half as bright */
    const std::vector<uint16_t> texels = [] {
        std::vector<uint16_t> t;
        for (unsigned y = 0; y < UH; ++y) t.insert(t.end(), vram.begin() + y * 1024 + 64, vram.begin() + y * 1024 + 64 + UW);
        return t; }();
    char error[512] = "";
    gpu_hd_textures_bind_vram(vram.data());
    check(gpu_hd_textures_configure(psx_path::utf8(root).c_str(), 1, 0, error, sizeof(error)) == 1, error);
    write(64, 0, UW, UH, texels.data());
    plain();
    const Shown bright = ready(0);
    check(bright.red == 200 && as_painted(bright), "the original palette");
    const auto third = [](int c, int) { return c * 5 >> 4; };

    palettes(third);
    check(!draw(0).found && !diag().faded_draws, "without a title that knows, a faded palette has no picture");
    gpu_hd_textures_set_palette_source(original_of);
    asked = told = 0;
    palettes(third);
    check(asked == ROWS && !draw(0).found, "asked once a row; 0 leaves it native");
    told = 1;
    plain();
    check(as_painted(ready(0)) && !diag().faded_draws, "the original itself is as it was");

    /* Every step of the fades games do, each within the PS1's own rounding. */
    const uint64_t decoded = diag().decoded_images;
    double worst = 0;
    int shown = 0, steps = 0;
    const auto step = [&](auto change) {
        palettes(change);
        const Shown s = draw(0);
        ++steps;
        if (s.found && s.red == 200 && s.key == bright.key && s.mode == bright.mode) { ++shown; worst = std::max(worst, off_by(s, 0)); }
    };
    for (int f = 0; f <= 16; ++f) if (f != 8) step([f](int c, int) { return c * f >> 4; });            /* from black */
    for (int f = 0; f <= 32; ++f) step([f](int c, int) { return c + ((31 - c) * f >> 5); });           /* to white */
    for (int f = 0; f <= 31; ++f) step([f](int c, int) { return c - f; });                             /* taken off */
    for (int f = 0; f <= 31; ++f) step([f](int c, int) { return c + f; });                             /* put on */
    for (int f = 0; f <= 16; ++f) step([f](int c, int k) { return (c * (16 - f) + (k ? 4 : 20) * f) >> 4; });  /* to a colour */
    for (int f = 0; f <= 8; ++f) step([f](int c, int k) { return k == 2 ? c : c * f >> 3; });          /* to blue */
    for (int f = 8; f <= 16; ++f) step([f](int c, int) { return c * f >> 3; });                        /* brighter */
    printf("%d of %d steps shown, at most %.2f steps of 32 off\n", shown, steps, worst);
    check(shown == steps, "every step of every fade keeps the picture");
    check(worst <= 1.51, "in the live colours");
    check(diag().decoded_images == decoded && !diag().composition_builds, "a fade makes no pictures");
    palettes([](int c, int) { return c * 0; });
    check(draw(0).fade.gain[0] == -1 && draw(0).fade.lift[0] == 0, "black is black");

    /* The pack has its own picture for this one. */
    palettes([](int c, int) { return c >> 1; });
    check(as_painted(ready(0)) && draw(0).red == 60, "a picture made for the live palette goes first");

    /* Not a fade: native, and counted. */
    const uint64_t unlike = diag().unlike_draws;
    palettes([](int c, int) { return c & 1 ? 31 - c : c; });
    check(!draw(0).found && diag().unlike_draws == unlike + 1, "other colours are no fade");
    {
        plain();
        std::vector<uint16_t> live(before[0], before[0] + 16);
        for (auto& c : live) c = uint16_t(c ? c >> 2 & 0x1CE7 : 0x7FFF);
        write(0, ROW, 16, 1, live.data());
        check(!draw(0).found, "a hole that is filled is no fade");
    }

    /* Only the colours a picture was made for have to fit, and to be known. */
    plain();
    check(ready(2).red == 100, "the picture for eight colours");
    {
        std::vector<uint16_t> live(16);
        for (int i = 0; i < 16; ++i) live[i] = uint16_t(i < 8 ? before[0][32 + i] >> 2 & 0x1CE7 : 0x5555 * i);
        write(32, ROW, 16, 1, live.data());
        check(draw(2).red == 100 && draw(2).fade.gain[0] < -0.5f, "the other eight do not matter");
        gpu_hd_textures_invalidate(40, ROW, 8, 1);
        check(draw(2).red == 100, "nor whether they are known");
        gpu_hd_textures_invalidate(39, ROW, 1, 1);
        check(!draw(2).found, "the last of its own does");
    }
    palettes(third);
    check(draw(0).found, "known");
    gpu_hd_textures_begin_copy(0, 400, 0, ROW, 16, 1);
    gpu_hd_textures_end_copy();
    check(!draw(0).found, "a copy over it ends that");

    /* A draw across the picture and the original: made once, of the original. */
    plain();
    const Shown across = ready(0, 127);
    const uint64_t builds = diag().composition_builds;
    check(across.mode == 4 && as_painted(across), "picture and original side by side");
    for (int f = 1; f < 8; ++f) {
        palettes([f](int c, int) { return c * f >> 4; });
        const Shown s = draw(0, 127);
        if (s.key != across.key || !(s.fade.gain[0] < 0)) check(false, "the same picture through the fade");
    }
    check(diag().composition_builds == builds, "and not made again");

    /* A load or a rewind step into a faded scene, and a reload of the pack. */
    palettes(third);
    asked = 0;
    gpu_hd_textures_restage();
    check(asked > 0 && ready(0).red == 200 && draw(0).fade.gain[0] < -0.5f, "a restage asks again");
    check(gpu_hd_textures_reload(nullptr, 0) == 1 && ready(0).red == 200 && draw(0).fade.gain[0] < -0.5f, "a reload keeps it");
    told = 0;
    gpu_hd_textures_restage();
    check(!draw(0).found, "a restage forgets what the title no longer knows");
    told = 1;
    palettes(third);
    gpu_hd_textures_shutdown();
    asked = 0;
    palettes(third);
    check(!asked, "never asked without a pack");
    check(gpu_hd_textures_configure(psx_path::utf8(root).c_str(), 1, 0, error, sizeof(error)) == 1, error);
    write(64, 0, UW, UH, texels.data());
    check(!draw(0).found, "nothing is kept from before");
    palettes(third);
    check(ready(0).red == 200, "until the next upload");
    gpu_hd_textures_set_palette_source(nullptr);
    palettes(third);
    check(!draw(0).found, "off again");
    gpu_hd_textures_shutdown();
}

int main() {
    const fs::path root = fs::temp_directory_path() / ("psx-hd-fade-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    run(root);
    std::error_code ignored;
    fs::remove_all(root, ignored);
    if (failures) std::fprintf(stderr, "%d failures\n", failures);
    return failures ? 1 : 0;
}
