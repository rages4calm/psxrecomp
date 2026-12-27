/* Pictures of a pack with texupload names after a save state or a rewind step.
 * The real session, tracker and decoder run; only the GL cache is a stub. */
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb_image.h"
#include "gpu_hd_textures.h"
#include "gpu_gl_renderer.h"
#include "psx_path_utf8.h"
#include "../src/png_write.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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
void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}
std::vector<uint16_t> vram(1024 * 512);
/* The 4x2 texels at (66,257) which the replacement below is named for. */
void write_texture(unsigned change = 0) {
    for (unsigned i = 0; i < 8; ++i)
        vram[(257 + i / 4) * 1024 + 66 + i % 4] = uint16_t(((i * 7919) ^ 0xa51c) + change);
}
void upload_texture(unsigned change = 0) {
    write_texture(change);
    gpu_hd_textures_track_upload(66, 257, 4, 2, nullptr);
}
/* What a load does: the whole native VRAM is written, then restaged. */
void restore(const std::vector<uint16_t>& saved) {
    vram = saved;
    gpu_hd_textures_track_upload(0, 0, 1024, 512, nullptr);
    gpu_hd_textures_restage();
}
bool replaced() {
    const int limits[4] = {4, 1, 5, 2};
    GpuHdTextureImage image{};
    const int found = gpu_hd_textures_acquire_draw(0x111, 0, 0, limits, 0, 0, &image);
    gpu_hd_textures_release_image(&image);
    return found == 1;
}
void open_pack(const fs::path& root) {
    char error[512] = "";
    check(gpu_hd_textures_configure(psx_path::utf8(root).c_str(), 1, 0, error, sizeof(error)) == 1, error);
    gpu_hd_textures_bind_vram(vram.data());
}
unsigned long long decoded() {
    GpuHdTextureDiag diag{};
    gpu_hd_textures_get_diag(&diag);
    return diag.decoded_images;
}
void write_replacement(const fs::path& root) {
    const fs::path file = root / "replacements" / "texupload-C16-000CA76CB9B329DC-4x2-2-0-2x2.png";
    fs::create_directories(file.parent_path());
    std::ofstream(root / "config.yaml") << "MaxVRAMWriteCoalesceHeight: 64\n";
    const std::vector<uint8_t> pixels(4 * 4 * 4, 255);
    FILE* out = std::fopen(file.string().c_str(), "wb");
    check(out && png_write_rgba(out, pixels.data(), 4, 4) == 1, "write the replacement");
    if (out) std::fclose(out);
}
}

int main() {
    const fs::path root = fs::temp_directory_path() / ("psx-hd-restage-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    write_replacement(root / "pack");
    fs::create_directories(root / "other" / "replacements");

    open_pack(root / "pack");
    check(!replaced(), "no upload, no replacement");
    upload_texture();
    check(replaced(), "an upload gets its replacement");
    const std::vector<uint16_t> saved = vram;
    uint8_t* sidecar = nullptr; size_t size = 0;
    check(gpu_hd_textures_residency_save(&sidecar, &size) == 1 && size, "a state keeps its uploads");

    /* The same session: the game has replaced the texture since. */
    upload_texture(1);
    check(!replaced(), "another texture at the same place has no replacement");
    uint8_t* none = nullptr; size_t none_size = 0;
    check(!gpu_hd_textures_residency_save(&none, &none_size) && !none, "nothing to keep without a replacement");
    restore(saved);
    check(replaced(), "a load in the same session brings the picture back");
    std::vector<uint16_t> changed = saved;
    changed[258 * 1024 + 69] ^= 1;
    restore(changed);
    check(!replaced(), "one changed word is not the texture");
    check(gpu_hd_textures_reload(nullptr, 0) == 1, "reload the pack");
    restore(saved);
    check(replaced(), "a reloaded pack still knows the upload");

    /* A new session knows it only from the file beside the state. */
    gpu_hd_textures_shutdown();
    open_pack(root / "pack");
    restore(saved);
    check(!replaced(), "a new session has seen no upload");
    check(gpu_hd_textures_residency_load(sidecar, size) == 1, "the state's file is accepted");
    gpu_hd_textures_track_upload(66, 259, 4, 2, nullptr);
    check(replaced(), "the picture is back and an upload below it leaves it alone");
    restore(changed);
    check(!gpu_hd_textures_residency_load(sidecar, size) && !replaced(), "other texels are refused");
    restore(saved);
    check(!gpu_hd_textures_residency_load(sidecar, size - 1), "a cut file is refused");
    std::vector<uint8_t> outside(sidecar, sidecar + size);
    outside[size - 1] = 0xff;
    check(!gpu_hd_textures_residency_load(outside.data(), size), "a rectangle outside VRAM is refused");
    gpu_hd_textures_shutdown();
    open_pack(root / "other");
    restore(saved);
    check(!gpu_hd_textures_residency_load(sidecar, size) && !replaced(), "a pack without the picture takes nothing");

    /* The preload limit: 64 bytes hold the picture, 63 do not, 0 is no preload. */
    gpu_hd_textures_shutdown();
    for (const size_t limit : {PSX_HD_TEXTURES_PRELOAD_DEFAULT, size_t{64}, size_t{63}, size_t{0}}) {
        gpu_hd_textures_set_preload_limit(limit);
        open_pack(root / "pack");
        check(decoded() == (limit >= 64 ? 1u : 0u), "the limit decides what is decoded at the start");
        upload_texture();
        bool shown = false;
        for (int i = 0; i < 2000 && !(shown = replaced()); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(shown && decoded() == 1, "a picture that was not preloaded comes when it is drawn");
        check(gpu_hd_textures_reload(nullptr, 0) == 1 &&
              decoded() == (limit >= 64 ? 1u : 0u), "a reload keeps to the limit");
        gpu_hd_textures_shutdown();
    }
    std::free(sidecar);
    fs::remove_all(root);
    if (failures) { std::fprintf(stderr, "test_hd_texture_restage: %d failure(s)\n", failures); return 1; }
    std::puts("PASS: upload replacements return after a load, a rewind step and in a new session");
    return 0;
}
