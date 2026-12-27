/* Two texture folders at once: the extra root's pictures on top of the root's.
 * The real session, tracker and decoder run; only the GL cache is a stub. */
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb_image.h"
#include "gpu_hd_textures.h"
#include "gpu_gl_renderer.h"
#include "hashed_texture_pack.h"
#include "psx_path_utf8.h"
#include "../src/png_write.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

static int authority;
extern "C" {
void gl_renderer_set_hd_texture_mode(int on) { authority = on; }
int gl_renderer_hd_texture_mode(void) { return authority; }
void gl_renderer_clear_hd_texture_cache(void) {}
void gl_renderer_invalidate_present(void) {}
void gl_renderer_render_thread_sync(const char*) {}
int gl_renderer_hd_texture_cached(uint64_t, uint64_t, uint32_t*, uint32_t*) { return 0; }
}

namespace fs = std::filesystem;
namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}
/* A 4bpp upload of 32x32 words (128x32 texels) at (64,0), two CLUTs at y 300. */
std::vector<uint16_t> vram(1024 * 512);
enum { UW = 32, UH = 32, PAGE = 1 };
uint64_t upload_hash;
void write_texture() {
    for (unsigned y = 0; y < UH; ++y) for (unsigned x = 0; x < UW; ++x)
        vram[y * 1024 + 64 + x] = uint16_t((y * UW + x) * 7919 ^ 0xa51c);
    for (unsigned i = 0; i < 32; ++i) vram[300 * 1024 + i] = uint16_t(0x0400 + i * 32);  /* no red */
    upload_hash = hashed_texture_hash_rect(vram.data(), vram.size(), 64, 0, UW, UH);
}
void upload(int parts = 1) {
    write_texture();
    for (int i = 0; i < parts; ++i) gpu_hd_textures_track_upload(64, i * UH / parts, UW, UH / parts, nullptr);
}
/* One picture: red tells the folder, green has the column in its own pixels. */
void picture(const fs::path& root, unsigned x, unsigned width, unsigned scale, uint8_t red, unsigned clut = 0) {
    HashedTextureKey key{};
    key.source_hash = upload_hash; key.source_width_words = UW; key.source_height = UH;
    key.offset_x = uint16_t(x); key.width = uint16_t(width); key.height = UH;
    key.kind = HASHED_TEXTURE_UPLOAD; key.depth = HD_TEXTURE_DEPTH_4BPP; key.palette_max = 15;
    key.palette_hash = hashed_texture_hash_rect(vram.data(), vram.size(), uint16_t(clut * 16), 300, 16, 1);
    char name[256];
    check(hashed_texture_format_name(&key, name, sizeof(name)) == 1, "name");
    fs::create_directories(root / "replacements");
    const unsigned w = width * scale, h = UH * scale;
    std::vector<uint8_t> pixels(size_t(w) * h * 4);
    for (unsigned i = 0; i < w * h; ++i) {
        pixels[i * 4] = red; pixels[i * 4 + 1] = uint8_t(i % w); pixels[i * 4 + 3] = 255;
    }
    FILE* out = std::fopen((root / "replacements" / (std::string(name) + ".png")).string().c_str(), "wb");
    check(out && png_write_rgba(out, pixels.data(), w, h) == 1, "write a picture");
    if (out) std::fclose(out);
}
struct Shown { int found = 0, mode = 0; uint32_t width = 0, height = 0; std::vector<uint8_t> rgba; };
Shown draw(int first, int last, unsigned clut = 0) {
    const int limits[4] = {first, 0, last, UH - 1};
    GpuHdTextureImage image{};
    Shown s;
    s.found = gpu_hd_textures_acquire_draw(PAGE, uint16_t(clut * 16), 300, limits, 0, 0, &image);
    if (s.found) {
        s.mode = image.alpha_mode; s.width = image.width; s.height = image.height;
        s.rgba.assign(image.rgba, image.rgba + size_t(image.stride) * image.height);
    }
    gpu_hd_textures_release_image(&image);
    return s;
}
enum { HD = 200, OWN = 100 };
/* Red and green of the middle row, x in pixels of the picture. */
int red(const Shown& s, unsigned x) { return s.found ? s.rgba[(size_t(s.height / 2) * s.width + x) * 4] : -1; }
int green(const Shown& s, unsigned x) { return s.found ? s.rgba[(size_t(s.height / 2) * s.width + x) * 4 + 1] : -1; }
/* Pictures are decoded in the background: wait for the one that must come, at
 * most ten seconds on a busy machine. */
template <typename Ready> Shown wait_until(int first, int last, unsigned clut, Ready ready) {
    Shown s = draw(first, last, clut);
    for (int i = 0; i < 10000 && !ready(s); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        s = draw(first, last, clut);
    }
    return s;
}
Shown shown(int first, int last, int want, unsigned clut = 0) {
    return wait_until(first, last, clut, [&](const Shown& s) { return red(s, 0) == want; });
}
/* Nothing may come: no draw asks for a decode, so there is nothing to wait for. */
bool nothing(int first, int last) {
    const uint64_t matched = [] { GpuHdTextureDiag d{}; gpu_hd_textures_get_diag(&d); return d.matched_draws; }();
    const bool found = draw(first, last).found != 0;
    GpuHdTextureDiag d{}; gpu_hd_textures_get_diag(&d);
    return !found && d.matched_draws == matched;
}
bool all_red(const Shown& s, unsigned x0, unsigned x1, int want) {
    for (unsigned x = x0; x < x1; ++x) if (red(s, x) != want) return false;
    return s.found == 1;
}
bool both_shown() {
    const Shown s = wait_until(0, 127, 0, [](const Shown& p) {
        return p.width == 1024 && red(p, 0) == OWN && red(p, 1023) == HD; });
    return s.mode == 4 && s.width == 1024 && s.height == 256 && all_red(s, 0, 512, OWN) && all_red(s, 512, 1024, HD);
}
std::string utf8(const fs::path& p) { return psx_path::utf8(p); }
int extra(const fs::path& p) { char e[512]; return gpu_hd_textures_set_extra_root(utf8(p).c_str(), e, sizeof(e)); }
int extra_off() { return gpu_hd_textures_set_extra_root(nullptr, nullptr, 0); }
void root_is(const fs::path& p, int replacements, int dump) {
    char error[512] = "";
    check(gpu_hd_textures_configure(utf8(p).c_str(), replacements, dump, error, sizeof(error)) == 1, error);
    gpu_hd_textures_bind_vram(vram.data());
}
size_t files(const fs::path& p) {
    size_t n = 0;
    if (fs::exists(p)) for (const auto& e : fs::recursive_directory_iterator(p)) n += e.is_regular_file() || e.is_directory();
    return n;
}
GpuHdTextureDiag diag() { GpuHdTextureDiag d{}; gpu_hd_textures_get_diag(&d); return d; }
}

static void run(const fs::path& root, size_t preload) {
    const fs::path hd = root / "hd", own = root / fs::u8path("own-\xC3\xA9");
    gpu_hd_textures_set_preload_limit(preload);
    write_texture();
    picture(hd, 0, 128, 4, HD);
    picture(hd, 0, 128, 4, HD, 1);
    picture(hd, 16, 16, 4, HD);              /* smaller than ours: still below it */
    picture(hd, 0, 64, 4, HD);               /* the same name in both */
    picture(own, 0, 64, 8, OWN);
    const size_t own_files = files(own);

    root_is(hd, 1, 0);
    upload();
    check(red(shown(0, 127, HD), 0) == HD, "the root alone");
    check(extra(own) == 1, "the extra root opens while running");
    check(both_shown(), "left ours, right the root's");
    Shown s = draw(0, 127);
    check(green(s, 200) == (200 & 255) && green(s, 201) == 201 && green(s, 1000) == (500 & 255) &&
          green(s, 1001) == (500 & 255) && green(s, 1002) == (501 & 255), "each keeps its own detail");
    s = wait_until(8, 40, 0, [](const Shown& p) { return p.mode == 2 && red(p, 0) == OWN; });
    check(s.mode == 2 && s.width == 512 && s.height == 256 && red(s, 0) == OWN, "a draw inside ours takes it as it is");
    s = shown(64, 127, HD);
    check(s.mode == 2 && s.width == 512 && s.height == 128 && red(s, 511) == HD, "a draw beside ours takes the root's as it is");
    s = shown(0, 127, HD, 1);
    check(s.width == 512 && red(s, 0) == HD, "ours is for its own palette only");
    check(diag().replacement_count == 4 && diag().extra_count == 1 && diag().extra && diag().replacements, "counts");

    /* Off and on: nothing of the root is read again, nothing decoded again. */
    const uint64_t decoded = diag().decoded_images;
    picture(hd, 64, 32, 4, 50);
    check(extra_off() == 1 && !diag().extra && diag().extra_count == 0 && !std::strcmp(diag().extra_root, utf8(own).c_str()), "off");
    s = shown(0, 63, HD);
    check(all_red(s, 0, s.width, HD), "the root's picture where ours was");
    check(extra(own) == 1 && both_shown(), "on again");
    check(diag().replacement_count == 4 && diag().decoded_images == decoded, "the root was not read again");
    fs::remove_all(hd / "replacements");
    picture(hd, 0, 128, 4, HD);

    gpu_hd_textures_toggle_preview();
    check(!draw(0, 127).found, "the preview shows the original for both");
    gpu_hd_textures_toggle_preview();

    char error[512] = "";
    check(!gpu_hd_textures_set_extra_root(utf8(root / "missing").c_str(), error, sizeof(error)) && error[0], "a missing folder is refused");
    check(both_shown(), "and the one before stays");

    /* The player turns HD off: only ours, over the original, with no new upload. */
    root_is("", 0, 0);
    check(gpu_hd_textures_replacements_enabled() && authority == 1, "ours alone is active");
    s = shown(0, 127, OWN);
    check(s.found && all_red(s, 0, 512, OWN) && red(s, 700) < 50, "ours, and the original beside it");
    gpu_hd_textures_set_dump_enabled(1);
    check(!gpu_hd_textures_dump_enabled(), "no root, no dumps");
    check(extra_off() == 1 && !gpu_hd_textures_active() && authority == 0 && !draw(0, 63).found, "both off");
    check(extra(own) == 1 && authority == 1 && red(shown(0, 63, OWN), 0) == OWN, "ours is back for what is still in VRAM");
    extra_off();
    vram[64] ^= 1;
    check(extra(own) == 1 && nothing(0, 63), "not for other texels");
    upload();
    root_is(hd, 1, 0);
    check(both_shown(), "the root on again, no new upload");

    /* A load or rewind step restores an upload seen before ours was on. */
    extra_off();
    fs::remove_all(root / "bare"); fs::create_directories(root / "bare" / "replacements");
    root_is(root / "bare", 1, 0);
    upload();
    check(extra(own) == 1 && red(shown(0, 63, OWN), 0) == OWN, "an upload from before counts");
    gpu_hd_textures_restage();
    check(red(shown(0, 63, OWN), 0) == OWN, "and is known after a restage");
    check(gpu_hd_textures_reload(nullptr, 0) == 1 && red(shown(0, 63, OWN), 0) == OWN, "and after a reload");

    /* Dumping goes to the root, with its pictures off and ours shown. */
    root_is(hd, 0, 1);
    upload();
    check(!diag().replacements && diag().dump && red(shown(0, 63, OWN), 0) == OWN, "ours is shown while dumping");
    s = shown(0, 127, OWN);
    check(red(s, 700) < 50, "the root's pictures stay off");
    root_is(hd, 1, 0);
    check(files(hd / "dumps") > 0, "the dump is in the root");
    check(files(own) == own_files, "nothing was written to the extra root");

    /* It stays set across a shutdown. */
    gpu_hd_textures_shutdown();
    check(!gpu_hd_textures_active(), "shut down");
    root_is("", 0, 0);
    upload();
    check(red(shown(0, 63, OWN), 0) == OWN, "configure brings it back");
    gpu_hd_textures_shutdown();
    check(extra_off() == 1, "off without a session");
    root_is("", 0, 0);
    check(!gpu_hd_textures_active(), "nothing left");

    /* config.yaml: the root's decides how uploads are tracked, else ours. */
    std::ofstream(own / "config.yaml") << "MaxVRAMWriteCoalesceHeight: 64\n";
    check(extra(own) == 1, "ours opens by itself");
    gpu_hd_textures_bind_vram(vram.data());
    upload(2);
    check(red(shown(0, 63, OWN), 0) == OWN, "ours decides alone");
    root_is(root / "bare", 1, 0);
    upload(2);
    check(red(shown(0, 63, OWN), 0) == OWN, "and beside a root without one");
    std::ofstream(root / "bare" / "config.yaml") << "MaxVRAMWriteSplits: 0\n";
    gpu_hd_textures_shutdown();
    root_is(root / "bare", 1, 0);
    upload(2);
    check(nothing(0, 63), "the root's own file goes before ours");
    fs::remove(own / "config.yaml");

    /* A Beetle-format root takes none. */
    const fs::path beetle = root / "demo-texture-replacements";
    fs::create_directories(beetle);
    {
        FILE* out = std::fopen((beetle / "1234-0.png").string().c_str(), "wb");
        const uint8_t pixel[4] = {255, 0, 0, 255};
        check(out && png_write_rgba(out, pixel, 1, 1) == 1, "write a Beetle picture");
        if (out) std::fclose(out);
    }
    root_is(beetle, 1, 0);
    check(!diag().extra && std::strstr(diag().diagnostic, "Beetle"), "a Beetle pack opens without ours and says so");
    check(!gpu_hd_textures_set_extra_root(utf8(own).c_str(), error, sizeof(error)), "and refuses it");
    extra_off();
    gpu_hd_textures_shutdown();
    fs::remove_all(hd); fs::remove_all(own);
}

int main() {
    const fs::path root = fs::temp_directory_path() / ("psx-hd-extra-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    run(root, PSX_HD_TEXTURES_PRELOAD_DEFAULT);
    run(root, 0);
    fs::remove_all(root);
    if (failures) { std::fprintf(stderr, "test_hd_texture_extra_root: %d failure(s)\n", failures); return 1; }
    std::puts("PASS: two texture folders, one on top of the other");
    return 0;
}
