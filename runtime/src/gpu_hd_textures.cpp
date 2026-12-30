#include "psx_path_utf8.h"
#include "gpu_hd_textures.h"
#include "gpu_gl_renderer.h"
#include "hd_texture_pack.h"
#include "hashed_texture_pack.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <set>
#include <filesystem>
#include <list>
#include <memory>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
constexpr size_t kVramWords = 1024u * 512u;
constexpr size_t kCompositionBudget = 64u * 1024u * 1024u;
/* A tiled scene can use dozens of small compositions per frame, and a large
 * animated sprite a hundred others for each of its pictures. The byte budget
 * bounds memory; limits of 16 and of 256 entries thrashed below that budget. */
constexpr size_t kCompositionCount = 4096;
constexpr uint32_t kCompositionDimension = 8192;
constexpr size_t kMaxParts = 64;
/* Elective full preload of an installed pack: at most this much decoded RGBA
 * pinned across both formats, decoded by at most this many threads. Anything
 * beyond decodes on demand under the normal budget. */
size_t preload_limit = PSX_HD_TEXTURES_PRELOAD_DEFAULT;
constexpr unsigned kPreloadThreads = 4;
struct Composition {
    std::vector<uint64_t> signature;
    uint64_t hash = 0;           /* of the signature */
    std::vector<uint8_t> rgba;
    uint32_t width = 0, height = 0;
    uint64_t cache_key = 0;
    uint64_t ready_mask = 0;
};
struct Session {
    std::string root;
    HdTexturePack* beetle = nullptr;
    HashedTexturePack* hashed = nullptr;
    bool replacements = false;   /* either of the two below */
    bool base = false;           /* the root's pictures */
    bool extra = false;          /* the extra root's */
    bool native_preview = false;
    bool dump = false;
    bool dump_failed = false;
    bool copy_pending = false;
    std::list<std::shared_ptr<Composition>> compositions;     /* least recently used first */
    std::unordered_multimap<uint64_t, decltype(compositions)::iterator> composition_index;   /* by hash */
    size_t composition_bytes = 0;
    std::string dump_error, extra_error;
    std::deque<std::string> diagnostics;
    /* Rectangles of uploads that had a replacement, last seen last, kept so a
     * restage can re-verify them against the restored VRAM (bounded). */
    std::vector<std::array<uint16_t, 4>> learned;
    GpuHdTextureDiag diag{};
    ~Session() { hd_texture_pack_destroy(beetle); hashed_texture_pack_destroy(hashed); }
};
struct Lease {
    HdTexturePixels beetle{};
    HashedTexturePixels hashed{};
    std::shared_ptr<Composition> composition;
    ~Lease() { hd_texture_pixels_release(&beetle); hashed_texture_pixels_release(&hashed); }
};
std::unique_ptr<Session> session;
std::string extra_root;          /* wanted; kept across sessions */
std::string extra_last;          /* for the debug command, also when off */
const uint16_t* native_vram = nullptr;
uint64_t generation = 1;
uint64_t composition_serial = 0;

/* The original words of palettes the game changes, where they are in VRAM. */
GpuHdPaletteSource palette_source = nullptr;                 /* emulation thread */
std::set<std::array<uint16_t, 3>> palette_rows;              /* answered with 1, for a restage */
constexpr size_t kPaletteRows = 2048;
struct Originals {                                           /* renderer thread */
    std::vector<uint16_t> words = std::vector<uint16_t>(kVramWords);
    std::vector<uint8_t> known = std::vector<uint8_t>(kVramWords);
};
std::unique_ptr<Originals> originals;
void forget_originals(int x, int y, int width, int height) {
    if (!originals) return;
    for (int row = 0; row < height; ++row) {
        uint8_t* known = originals->known.data() + static_cast<size_t>((y + row) & 511) * 1024;
        const int at = x & 1023, first = std::min(width, 1024 - at);
        std::memset(known + at, 0, static_cast<size_t>(first));
        std::memset(known, 0, static_cast<size_t>(width - first));
    }
}
/* The same draw with its palette's original words; how many of them are known.
 * 0: none, or the palette is not changed. */
unsigned original_query(const HdTextureDrawQuery& query, HdTextureDrawQuery& out) {
    if (!originals || query.depth > HD_TEXTURE_DEPTH_8BPP || query.clut_x >= 1024 || query.clut_y >= 512) return 0;
    const size_t at = static_cast<size_t>(query.clut_y) * 1024 + query.clut_x;
    const unsigned full = std::min(query.depth == HD_TEXTURE_DEPTH_4BPP ? 16u : 256u, 1024u - query.clut_x);
    unsigned count = 0;
    while (count < full && originals->known[at + count]) ++count;
    if (!count || !std::memcmp(originals->words.data() + at, query.vram + at, count * 2)) return 0;
    out = query; out.clut_words = originals->words.data();
    return count;
}
/* One channel of a fade, in the PS1's 32 steps: live = original * factor +
 * offset, held at 0 and 31. The simplest that explains every colour within the
 * game's rounding: darker, lighter, shifted, then any line. */
bool fit_channel(const int* original, const int* live, unsigned count, float& gain, float& lift) {
    const auto explains = [&](double factor, double offset) {
        for (unsigned i = 0; i < count; ++i)
            if (!(std::fabs(std::clamp(original[i] * factor + offset, 0.0, 31.0) - live[i]) <= 1.5)) return false;
        gain = static_cast<float>(factor - 1); lift = static_cast<float>(offset / 31);
        return true;
    };
    if (std::equal(original, original + count, live)) return explains(1, 0);
    double bb = 0, bl = 0, ww = 0, wl = 0, shift = 0;
    unsigned inside = 0;
    for (unsigned i = 0; i < count; ++i) {
        const double b = original[i], l = live[i];
        if (l < 31) { bb += b * b; bl += b * l; }
        ww += (31 - b) * (31 - b); wl += (31 - b) * (31 - l);
        if (l > 0 && l < 31) { shift += l - b; ++inside; }
    }
    if (bb > 0 && explains(bl / bb, 0)) return true;
    if (ww > 0 && explains(wl / ww, 31 * (1 - wl / ww))) return true;
    if (inside && explains(1, shift / inside)) return true;
    for (const bool held : {false, true}) {     /* colours at 0 or 31 say less */
        double n = 0, sb = 0, sl = 0, sbb = 0, sbl = 0;
        for (unsigned i = 0; i < count; ++i) {
            const double b = original[i], l = live[i];
            if (!held && (l <= 0 || l >= 31)) continue;
            n += 1; sb += b; sl += l; sbb += b * b; sbl += b * l;
        }
        const double spread = n * sbb - sb * sb;
        if (spread <= 0) continue;
        const double factor = (n * sbl - sb * sl) / spread;
        if (explains(factor, (sl - factor * sb) / n)) return true;
    }
    return false;
}
/* The colours first to last of the CLUT, those the matched pictures were made for. */
bool fit_fade(const HdTextureDrawQuery& query, unsigned first, unsigned last, GpuHdFade& fade) {
    const size_t at = static_cast<size_t>(query.clut_y) * 1024 + query.clut_x;
    int original[3][256], live[3][256];
    unsigned count = 0;
    for (unsigned i = first; i <= last; ++i) {
        const uint16_t from = query.clut_words[at + i], to = query.vram[at + i];
        if (!from) { if (to) return false; continue; }   /* a hole stays one */
        for (int c = 0; c < 3; ++c) { original[c][count] = from >> (c * 5) & 31; live[c][count] = to >> (c * 5) & 31; }
        ++count;
    }
    fade = {};
    for (int c = 0; c < 3; ++c)
        if (count && !fit_channel(original[c], live[c], count, fade.gain[c], fade.lift[c])) return false;
    return true;
}

struct DecodedParts {
    std::array<HashedTexturePixels, kMaxParts> pixels{};
    ~DecodedParts() { for (auto& pixel : pixels) hashed_texture_pixels_release(&pixel); }
};

void fail(char* error, size_t capacity, const char* message) {
    if (error && capacity) std::snprintf(error, capacity, "%s", message);
}
bool is_beetle_root(const std::filesystem::path& root) {
    std::error_code error;
    if (std::filesystem::exists(root / "Hashes.ini", error)) return true;
    if (std::filesystem::exists(root.parent_path() / "Hashes.ini", error)) return true;
    const auto name = psx_path::utf8(root.filename());
    const std::string suffix = "-texture-replacements";
    return name.size() >= suffix.size() &&
           name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
}
int window_coord(int value, int mask, int offset) {
    return (value & ~(mask * 8)) | ((offset & mask) * 8);
}
bool make_query(uint16_t texpage, uint16_t cx, uint16_t cy, const int limits[4],
                uint32_t window, HdTextureDrawQuery& query) {
    if (!native_vram || !limits || ((texpage >> 7) & 3u) == 3u) return false;
    if (limits[0] < 0 || limits[1] < 0 || limits[2] > 255 || limits[3] > 255 ||
        limits[0] > limits[2] || limits[1] > limits[3]) return false;
    int first[2] = {255,255}, last[2] = {0,0};
    for (int axis = 0; axis < 2; ++axis) {
        int mask = (window >> (axis * 5)) & 31;
        int offset = (window >> (10 + axis * 5)) & 31;
        for (int p = limits[axis]; p <= limits[axis + 2]; ++p) {
            const int mapped = window_coord(p, mask, offset);
            first[axis] = std::min(first[axis], mapped);
            last[axis] = std::max(last[axis], mapped);
        }
    }
    query = {};
    query.page_x = (texpage & 15u) * 64u;
    query.page_y = ((texpage >> 4) & 1u) * 256u;
    query.depth = (texpage >> 7) & 3u;
    query.u_first = static_cast<uint8_t>(first[0]);
    query.u_last = static_cast<uint8_t>(last[0]);
    query.v_first = static_cast<uint8_t>(first[1]);
    query.v_last = static_cast<uint8_t>(last[1]);
    query.clut_x = cx; query.clut_y = cy;
    query.vram = native_vram; query.vram_word_count = kVramWords;
    return true;
}
uint8_t replacement_class(const uint8_t* pixel, bool semi) {
    if (!semi) return pixel[3] >= 128 ? 255 : 0;
    if (!(pixel[0] | pixel[1] | pixel[2] | pixel[3])) return 0;
    if (pixel[3] <= 242) return 128;
    return (pixel[0] | pixel[1] | pixel[2]) ? 255 : 0;
}
void replacement_pixel(const HashedTexturePixels& image, bool semi,
                       double x, double y, uint8_t* output) {
    const int nx = std::clamp(static_cast<int>(std::floor(x)), 0, static_cast<int>(image.width) - 1);
    const int ny = std::clamp(static_cast<int>(std::floor(y)), 0, static_cast<int>(image.height) - 1);
    const uint8_t* nearest = image.rgba + static_cast<size_t>(ny) * image.stride + nx * 4;
    const uint8_t alpha = replacement_class(nearest, semi);
    output[3] = alpha;
    if (!alpha) { output[0] = output[1] = output[2] = 0; return; }
    /* Scaling filters colors within the nearest PSX class. Alpha class is
     * discrete: mixing cutout/STP/opaque would alter the primitive's blend. */
    x -= 0.5; y -= 0.5;
    const int bx = static_cast<int>(std::floor(x)), by = static_cast<int>(std::floor(y));
    const double fx = x - bx, fy = y - by;
    double sum[3]{}, weight = 0;
    for (int dy = 0; dy < 2; ++dy) for (int dx = 0; dx < 2; ++dx) {
        const int px = std::clamp(bx + dx, 0, static_cast<int>(image.width) - 1);
        const int py = std::clamp(by + dy, 0, static_cast<int>(image.height) - 1);
        const uint8_t* pixel = image.rgba + static_cast<size_t>(py) * image.stride + px * 4;
        if (replacement_class(pixel, semi) != alpha) continue;
        const double w = (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy);
        for (int channel = 0; channel < 3; ++channel) sum[channel] += pixel[channel] * w;
        weight += w;
    }
    for (int channel = 0; channel < 3; ++channel)
        output[channel] = weight > 0 ? static_cast<uint8_t>(std::clamp(sum[channel] / weight + 0.5, 0.0, 255.0)) : nearest[channel];
}
void native_pixel(const HdTextureDrawQuery& query, const std::array<uint16_t,256>& palette,
                  int u, int v, uint8_t* output) {
    const unsigned per_word = 4u >> query.depth;
    uint16_t word = query.vram[(query.page_y + v) * 1024u + query.page_x + u / per_word];
    if (query.depth == HD_TEXTURE_DEPTH_4BPP) word = palette[(word >> ((u & 3) * 4)) & 15];
    else if (query.depth == HD_TEXTURE_DEPTH_8BPP) word = palette[(word >> ((u & 1) * 8)) & 255];
    output[0] = static_cast<uint8_t>(((word & 31u) * 255u + 15u) / 31u);
    output[1] = static_cast<uint8_t>((((word >> 5) & 31u) * 255u + 15u) / 31u);
    output[2] = static_cast<uint8_t>((((word >> 10) & 31u) * 255u + 15u) / 31u);
    output[3] = !word ? 0 : (word & 0x8000u) ? 128 : 255;
}
std::vector<uint64_t> composition_signature(const HdTextureDrawQuery& query,
    const std::array<HashedTextureMatch,kMaxParts>& matches, size_t count,
    std::array<uint16_t,256>& palette) {
    const unsigned per_word = 4u >> query.depth;
    const unsigned first_word = query.u_first / per_word, last_word = query.u_last / per_word;
    const uint32_t native_height = query.v_last - query.v_first + 1;
    const size_t palette_size = query.depth == HD_TEXTURE_DEPTH_4BPP ? 16 : query.depth == HD_TEXTURE_DEPTH_8BPP ? 256 : 0;
    for (size_t i = 0; i < palette_size; ++i)
        palette[i] = (query.clut_words ? query.clut_words : query.vram)[(query.clut_y & 511u) * 1024u + ((query.clut_x + i) & 1023u)];
    std::vector<uint64_t> signature{
        static_cast<uint64_t>(query.page_x) | (static_cast<uint64_t>(query.page_y) << 16) | (static_cast<uint64_t>(query.depth) << 32),
        static_cast<uint64_t>(query.u_first) | (static_cast<uint64_t>(query.v_first) << 8) |
            (static_cast<uint64_t>(query.u_last) << 16) | (static_cast<uint64_t>(query.v_last) << 24),
        hashed_texture_hash_rect(query.vram, query.vram_word_count, query.page_x + first_word,
            query.page_y + query.v_first, last_word - first_word + 1, native_height),
        hashed_texture_hash_words_le(palette.data(), palette_size)};
    signature.push_back(hashed_texture_pack_linear_filter(session->hashed) != 0);
    for (size_t i = 0; i < count; ++i) {
        const auto& match = matches[i];
        signature.insert(signature.end(), {match.entry_id, static_cast<uint32_t>(match.origin_u),
            static_cast<uint32_t>(match.origin_v), match.source_width, match.source_height,
            static_cast<uint32_t>(match.clip_u), static_cast<uint32_t>(match.clip_v),
            match.clip_width, match.clip_height, match.key.semitransparent});
    }
    return signature;
}
uint64_t signature_hash(const std::vector<uint64_t>& signature) {
    uint64_t h = signature.size();
    for (const uint64_t word : signature) { h = (h ^ word) * UINT64_C(0x9E3779B97F4A7C15); h ^= h >> 32; }
    return h;
}
std::shared_ptr<Composition> find_composition(const std::vector<uint64_t>& signature, uint64_t ready_mask) {
    auto& all = session->compositions;
    const auto range = session->composition_index.equal_range(signature_hash(signature));
    for (auto at = range.first; at != range.second; ++at)
        if (const auto& cached = *at->second; cached->ready_mask == ready_mask && cached->signature == signature) {
            ++session->diag.composition_hits;
            all.splice(all.end(), all, at->second); return cached;
        }
    return {};
}
void drop_oldest_composition() {
    auto& all = session->compositions;
    const auto range = session->composition_index.equal_range(all.front()->hash);
    for (auto at = range.first; at != range.second; ++at)
        if (at->second == all.begin()) { session->composition_index.erase(at); break; }
    session->composition_bytes -= all.front()->rgba.size(); all.pop_front();
}
std::shared_ptr<Composition> compose(const HdTextureDrawQuery& query,
    const std::array<HashedTextureMatch,kMaxParts>& matches, const DecodedParts& decoded, size_t count,
    std::vector<uint64_t> signature, const std::array<uint16_t,256>& palette) {
    const unsigned per_word = 4u >> query.depth;
    if (query.page_x + query.u_last / per_word >= 1024 || query.page_y + query.v_last >= 512) return {};
    const uint32_t native_width = query.u_last - query.u_first + 1;
    const uint32_t native_height = query.v_last - query.v_first + 1;
    const bool linear = hashed_texture_pack_linear_filter(session->hashed) != 0;
    double scale_x = 1, scale_y = 1;
    uint64_t ready_mask = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto& pixel = decoded.pixels[i];
        if (!pixel.rgba) continue;
        ready_mask |= UINT64_C(1) << i;
        scale_x = std::max(scale_x, static_cast<double>(pixel.width) / matches[i].source_width);
        scale_y = std::max(scale_y, static_cast<double>(pixel.height) / matches[i].source_height);
    }
    if (auto cached = find_composition(signature, ready_mask)) return cached;
    const double wanted_width = std::ceil(native_width * scale_x);
    const double wanted_height = std::ceil(native_height * scale_y);
    if (wanted_width > kCompositionDimension || wanted_height > kCompositionDimension) return {};
    const uint32_t width = static_cast<uint32_t>(wanted_width), height = static_cast<uint32_t>(wanted_height);
    const size_t bytes = static_cast<size_t>(width) * height * 4u;
    if (bytes > kCompositionBudget) return {};
    while (!session->compositions.empty() && (session->compositions.size() >= kCompositionCount ||
           session->composition_bytes + bytes > kCompositionBudget))
        drop_oldest_composition();
    auto result = std::make_shared<Composition>();
    ++session->diag.composition_builds;
    session->diag.composition_pixels += static_cast<uint64_t>(width) * height;
    result->hash = signature_hash(signature);
    result->signature = std::move(signature); result->width = width; result->height = height;
    result->ready_mask = ready_mask;
    result->rgba.resize(bytes);
    /* Built on the render thread: a row that samples the same line as the one
     * above is a copy of it. */
    const auto line = [&](uint32_t y) { return result->rgba.data() + static_cast<size_t>(y) * width * 4; };
    int drawn_line = -1;
    for (uint32_t y = 0; y < height; ++y) {
        const int v = query.v_first + static_cast<int>((static_cast<uint64_t>(y) * 2 + 1) * native_height / (height * 2u));
        if (v == drawn_line) { std::memcpy(line(y), line(y - 1), static_cast<size_t>(width) * 4); continue; }
        for (uint32_t x = 0; x < width; ++x)
            native_pixel(query, palette, query.u_first + static_cast<int>((static_cast<uint64_t>(x) * 2 + 1) * native_width / (width * 2u)),
                v, line(y) + x * 4);
        drawn_line = v;
    }
    std::vector<uint32_t> columns;
    for (size_t i = 0; i < count; ++i) {
        const auto& image = decoded.pixels[i]; const auto& match = matches[i];
        if (!image.rgba) continue;
        const int x0 = std::clamp(static_cast<int>(std::floor((match.clip_u - query.u_first) * static_cast<double>(width) / native_width)), 0, static_cast<int>(width));
        const int y0 = std::clamp(static_cast<int>(std::floor((match.clip_v - query.v_first) * static_cast<double>(height) / native_height)), 0, static_cast<int>(height));
        const int x1 = std::clamp(static_cast<int>(std::ceil((match.clip_u + match.clip_width - query.u_first) * static_cast<double>(width) / native_width)), 0, static_cast<int>(width));
        const int y1 = std::clamp(static_cast<int>(std::ceil((match.clip_v + match.clip_height - query.v_first) * static_cast<double>(height) / native_height)), 0, static_cast<int>(height));
        if (!linear) {
            /* The columns are the same in every row; u and v grow with x and y. */
            const auto inside = [&](double at, int32_t first, uint32_t count) { return at >= first && at < static_cast<double>(first) + count; };
            columns.clear();
            int first_x = x0;
            for (int x = x0; x < x1; ++x) {
                const double u = query.u_first + (x + 0.5) * native_width / width;
                if (!inside(u, match.clip_u, match.clip_width)) { if (columns.empty()) first_x = x + 1; continue; }
                columns.push_back(static_cast<uint32_t>(std::clamp(static_cast<int>(std::floor(
                    (u - match.origin_u) * image.width / match.source_width)), 0, static_cast<int>(image.width) - 1)) * 4u);
            }
            const bool semi = match.key.semitransparent != 0;
            int previous = -1;
            for (int y = y0; y < y1 && !columns.empty(); ++y) {
                const double v = query.v_first + (y + 0.5) * native_height / height;
                if (!inside(v, match.clip_v, match.clip_height)) continue;
                const int row = std::clamp(static_cast<int>(std::floor(
                    (v - match.origin_v) * image.height / match.source_height)), 0, static_cast<int>(image.height) - 1);
                uint8_t* out = line(static_cast<uint32_t>(y)) + static_cast<size_t>(first_x) * 4;
                if (row == previous) { std::memcpy(out, out - static_cast<size_t>(width) * 4, columns.size() * 4); continue; }
                previous = row;
                const uint8_t* source = image.rgba + static_cast<size_t>(row) * image.stride;
                for (const uint32_t column : columns) {
                    const uint8_t alpha = replacement_class(source + column, semi);
                    if (alpha) { std::memcpy(out, source + column, 3); out[3] = alpha; }
                    else std::memset(out, 0, 4);
                    out += 4;
                }
            }
            continue;
        }
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
            const double u = query.u_first + (x + 0.5) * native_width / width;
            const double v = query.v_first + (y + 0.5) * native_height / height;
            if (u < match.clip_u || u >= match.clip_u + match.clip_width ||
                v < match.clip_v || v >= match.clip_v + match.clip_height) continue;
            replacement_pixel(image, match.key.semitransparent != 0,
                (u - match.origin_u) * image.width / match.source_width,
                (v - match.origin_v) * image.height / match.source_height,
                result->rgba.data() + (static_cast<size_t>(y) * width + x) * 4);
        }
    }
    result->cache_key = (UINT64_C(1) << 63) | ++composition_serial;
    session->compositions.push_back(result); session->composition_bytes += bytes;
    session->composition_index.emplace(result->hash, std::prev(session->compositions.end()));
    return result;
}
bool dumps_suppressed = false;
void dump_query(const HdTextureDrawQuery& query, int semi) {
    if (!session->dump || session->dump_failed || dumps_suppressed) return;
    char error[256]{};
    const int status = hashed_texture_pack_dump_draw(session->hashed, &query, semi, error, sizeof(error));
    if (status == HD_TEXTURE_LOOKUP_FOUND) ++session->diag.dumped_textures;
    if (status < 0) {
        /* Keep the configured raster authority until a safe session boundary.
         * Tearing it down inside a pre-draw query would lose command order. */
        session->dump_failed = true;
        session->dump_error = error;
    }
}
}

extern "C" void gpu_hd_textures_set_preload_limit(size_t bytes) { preload_limit = bytes; }
extern "C" int gpu_hd_textures_configure(const char* root, int replacements,
                                          int dump, char* error, size_t capacity) {
    if (error && capacity) error[0] = 0;
    const bool rootless = !root || !root[0];
    if (rootless && !replacements && !dump && extra_root.empty()) {
        gpu_hd_textures_shutdown(); return 1;
    }
    if (rootless && (dump || extra_root.empty())) { fail(error, capacity, "Select an external texture-pack directory."); return 0; }
    try {
        auto next = std::make_unique<Session>();
        next->root = rootless ? "" : root; next->base = !rootless && replacements; next->dump = dump != 0;
        if (rootless) {
            if (!hashed_texture_pack_create_empty(&next->hashed)) { fail(error, capacity, "texture pack allocation failed"); return 0; }
        } else if (is_beetle_root(std::filesystem::u8path(root))) {
            if (!hd_texture_pack_create(root, &next->beetle, error, capacity)) return 0;
        } else {
            char ignored[256]{};
            hd_texture_pack_create(root, &next->beetle, ignored, sizeof(ignored));
        }
        if (!next->beetle && !rootless) {
            auto directory = std::filesystem::u8path(root);
            if (psx_path::utf8(directory.filename()) == "replacements") directory = directory.parent_path();
            std::filesystem::create_directories(directory / "replacements");
            std::filesystem::create_directories(directory / "dumps");
        }
        if (!rootless && !hashed_texture_pack_create(root, &next->hashed, error, capacity)) return 0;
        hashed_texture_pack_enable_base(next->hashed, next->base);
        if (!extra_root.empty()) {
            char reason[512] = "a Beetle-format pack takes no extra texture folder";
            next->extra = !next->beetle && hashed_texture_pack_set_overlay(next->hashed, extra_root.c_str(),
                                                                          reason, sizeof(reason));
            if (!next->extra) {
                if (rootless) { fail(error, capacity, reason); return 0; }
                next->extra_error = reason;
                std::fprintf(stderr, "psxrecomp: texture pack: %s\n", reason);
            }
        }
        next->replacements = next->base || next->extra;
        if (next->replacements && preload_limit) {
            /* Replacements decoded and resident before the game draws, within
             * preload_limit; the rest stays on the budgeted async path. */
            const auto t0 = std::chrono::steady_clock::now();
            HdTexturePreloadResult dr{}, br{};
            const int dstatus = hashed_texture_pack_preload(next->hashed, preload_limit,
                                                          kPreloadThreads, &dr);
            int bstatus = 1;
            if (next->beetle) {
                const size_t left = dr.bytes < preload_limit ? preload_limit - dr.bytes : 0;
                bstatus = hd_texture_pack_preload(next->beetle, left, kPreloadThreads, &br);
            }
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count();
            const int requested = dr.requested + br.requested;
            if (requested > 0 || dstatus < 0 || bstatus < 0)
                std::fprintf(stdout, "psxrecomp: texture pack: preloaded %d/%d images (%.1f MiB) in %lld ms"
                             "%s; %d over the %u MiB preload cap, %d failed (%d worker errors);"
                             " the rest decode on demand\n",
                             dr.loaded + br.loaded, requested, (dr.bytes + br.bytes) / 1048576.0,
                             static_cast<long long>(ms),
                             (dstatus < 0 || bstatus < 0) ? " (preload error)" :
                             (dstatus == 1 && bstatus == 1) ? " (complete)" : " (partial)",
                             dr.over_budget + br.over_budget, static_cast<unsigned>(preload_limit / (1024u * 1024u)),
                             dr.failed + br.failed, dr.worker_errors + br.worker_errors);
        }
        /* Quiesce renderer users (GL render thread: dump_draw appends to the
         * old session's sources) before flushing its dumps or reading its
         * residency; the cache is rebuilt from the new session. */
        if (session) gl_renderer_clear_hd_texture_cache();
        if (session) {
            char dump_error[256]{};
            if (hashed_texture_pack_flush_dumps(session->hashed, dump_error, sizeof(dump_error)) < 0) {
                session->dump_error = dump_error;
                fail(error, capacity, dump_error); return 0;
            }
        }
        if (session && (session->replacements || session->dump) &&
            (session->root == next->root || (next->extra && session->extra && (rootless || session->root.empty())))) {
            if (!hashed_texture_pack_copy_tracking(next->hashed, session->hashed)) {
                fail(error, capacity, "Could not preserve texture-upload tracking during reload."); return 0;
            }
            if (session->beetle && next->beetle) {
                uint8_t* saved = nullptr; size_t saved_size = 0;
                if (!hd_texture_pack_tracking_state_save(session->beetle, &saved, &saved_size)) {
                    fail(error, capacity, "Could not save Beetle texture-upload tracking during reload."); return 0;
                }
                const int restored = hd_texture_pack_tracking_state_load(next->beetle, saved, saved_size);
                std::free(saved);
                if (!restored) { fail(error, capacity, "Could not restore Beetle texture-upload tracking during reload."); return 0; }
            }
            /* Restage after rewind/load rehashes these bounded upload
             * rectangles against restored VRAM. A same-pack reload must
             * preserve that knowledge as well as current residency. */
            next->learned = session->learned;
        }
        /* This also flushes all queued users before old replacement textures
         * and pixel leases may be destroyed. */
        gl_renderer_set_hd_texture_mode(next->replacements || next->dump);
        gl_renderer_clear_hd_texture_cache();
        session = std::move(next); ++generation;
        HashedTexturePackInfo info{};
        hashed_texture_pack_get_info(session->hashed, &info);
        size_t replacements_found = info.replacement_count + info.overlay_count;
        size_t ambiguous = info.ambiguous_count;
        if (session->beetle) {
            HdTexturePackInfo beetle_info{};
            hd_texture_pack_get_info(session->beetle, &beetle_info);
            replacements_found = beetle_info.unique_key_count;
            ambiguous = beetle_info.ambiguous_key_count;
        }
        std::fprintf(stdout, "psxrecomp: texture pack '%s': %zu replacements, %zu ambiguous, %zu ignored\n",
                     session->root.empty() ? extra_root.c_str() : session->root.c_str(), replacements_found, ambiguous, info.ignored_count);
        if (info.diagnostic && info.diagnostic[0])
            std::fprintf(stderr, "psxrecomp: texture pack: %s\n", info.diagnostic);
        return 1;
    } catch (const std::exception& exception) {
        fail(error, capacity, exception.what()); return 0;
    }
}
extern "C" void gpu_hd_textures_shutdown(void) { /* extra_root stays */
    gl_renderer_set_hd_texture_mode(0);
    gl_renderer_clear_hd_texture_cache();
    session.reset(); ++generation;
    originals.reset();   /* uploads are not followed from here on */
}
extern "C" int gpu_hd_textures_reload(char* error, size_t capacity) {
    if (!session) { fail(error, capacity, "No texture-pack session is active."); return 0; }
    const std::string root = session->root;
    return gpu_hd_textures_configure(root.c_str(), session->base, session->dump, error, capacity);
}
extern "C" void gpu_hd_textures_set_dump_enabled(int enabled) {
    if (!session || session->root.empty() || session->dump == (enabled != 0)) return;
    /* The render thread may be dumping (dump_draw) or tracking residency. */
    gl_renderer_render_thread_sync("hd_set_dump");
    if (enabled && !session->replacements) gpu_hd_textures_reset_tracking();
    if (!enabled) {
        char error[256]{};
        if (hashed_texture_pack_flush_dumps(session->hashed, error, sizeof(error)) < 0) {
            session->dump_error = error; session->dump_failed = true; return;
        }
    }
    gl_renderer_set_hd_texture_mode(session->replacements || enabled);
    session->dump = enabled != 0;
    session->dump_failed = false;
}
extern "C" void gpu_hd_textures_toggle_preview(void) {
    if (!session || !session->replacements) return;
    /* Drain queued GL draws and discard held presents. Keep VRAM authority,
     * upload identities and both decoded and GPU-resident images intact. */
    gl_renderer_invalidate_present();
    session->native_preview = !session->native_preview;
}
extern "C" int gpu_hd_textures_native_preview(void) { return session && session->native_preview; }
extern "C" int gpu_hd_textures_replacements_enabled(void) { return session && session->replacements; }
extern "C" int gpu_hd_textures_dump_enabled(void) { return session && session->dump; }
extern "C" int gpu_hd_textures_active(void) { return session && (session->replacements || session->dump); }
extern "C" void gpu_hd_textures_get_diag(GpuHdTextureDiag* out) {
    if (!out) return;
    *out = {};
    out->extra_root = extra_last.c_str();
    if (!session) { out->root = ""; out->diagnostic = ""; return; }
    /* Counters and dump queues are written by the GL render thread. */
    gl_renderer_render_thread_sync("hd_diag");
    *out = session->diag;
    out->extra_root = extra_last.c_str();
    out->root = session->root.c_str(); out->active = gpu_hd_textures_active();
    out->replacements = session->base; out->extra = session->extra; out->dump = session->dump && !session->dump_failed;
    out->format = session->beetle ? 1 : 2;
    HashedTexturePackInfo info{}; hashed_texture_pack_get_info(session->hashed, &info);
    out->decoded_images = info.decoded_images;
    out->decode_evictions = info.decode_evictions;
    out->decoded_bytes = info.decoded_bytes;
    out->extra_count = info.overlay_count;
    out->dumped_textures = info.queued_dump_count; out->pending_dump_sources = info.pending_dump_sources;
    if (session->beetle) { HdTexturePackInfo beetle_info{}; hd_texture_pack_get_info(session->beetle, &beetle_info); out->replacement_count = beetle_info.unique_key_count; }
    else out->replacement_count = info.replacement_count;
    std::string diagnostic = info.diagnostic ? info.diagnostic : "";
    for (const std::string* text : {&session->dump_error, &session->extra_error}) if (!text->empty()) {
        if (!diagnostic.empty()) diagnostic += "; ";
        diagnostic += *text;
    }
    if (session->diagnostics.empty() || session->diagnostics.back() != diagnostic)
        session->diagnostics.push_back(std::move(diagnostic));
    out->diagnostic = session->diagnostics.back().c_str();
}
extern "C" int gpu_hd_textures_debug_uploads_at(int x, int y, char* out, size_t cap) {
    if (out && cap) out[0] = '\0';
    return session ? hd_texture_pack_debug_uploads_at(session->beetle, (unsigned)x, (unsigned)y, out, cap) : 0;
}
extern "C" void gpu_hd_textures_note_applied(void) { if (session) ++session->diag.applied_draws; }
extern "C" void gpu_hd_textures_note_gl_cache(int eviction) {
    if (session) {
        if (eviction) ++session->diag.gl_evictions;
        else ++session->diag.gl_uploads;
    }
}
extern "C" void gpu_hd_textures_bind_vram(const uint16_t* vram) { native_vram = vram; }
extern "C" void gpu_hd_textures_suppress_dumps(int on) { dumps_suppressed = on != 0; }
extern "C" void gpu_hd_textures_set_vram(const uint16_t* vram) { native_vram = vram; gpu_hd_textures_reset_tracking(); }
extern "C" void gpu_hd_textures_reset_tracking(void) {
    if (originals) std::fill(originals->known.begin(), originals->known.end(), uint8_t(0));
    if (!session) return;
    gl_renderer_clear_hd_texture_cache();
    session->composition_index.clear(); session->compositions.clear(); session->composition_bytes = 0;
    session->copy_pending = false;
    hd_texture_pack_reset_tracking(session->beetle);
    hashed_texture_pack_reset_tracking(session->hashed);
}
extern "C" void gpu_hd_textures_begin_upload(int x, int y, int width, int height) {
    /* The GP0 header arrives before native payload writes. Complete uploads
     * establish their fresh provenance only in track_upload(), after writing. */
    gpu_hd_textures_invalidate(x, y, width, height);
}
extern "C" void gpu_hd_textures_begin_copy(int sx, int sy, int dx, int dy, int width, int height) {
    if (!session || !native_vram) return;
    session->copy_pending = false;
    if (width < 1 || width > 1024 || height < 1 || height > 512) { gpu_hd_textures_reset_tracking(); return; }
    forget_originals(dx, dy, width, height);
    hd_texture_pack_invalidate(session->beetle, dx & 1023, dy & 511, width, height);
    session->copy_pending = hashed_texture_pack_begin_copy(session->hashed, sx & 1023, sy & 511,
        dx & 1023, dy & 511, width, height, native_vram, kVramWords) > 0;
    if (!session->copy_pending)
        hashed_texture_pack_invalidate(session->hashed, dx & 1023, dy & 511, width, height);
}
extern "C" void gpu_hd_textures_end_copy(void) {
    if (!session || !session->copy_pending) return;
    session->copy_pending = false;
    if (hashed_texture_pack_end_copy(session->hashed, native_vram, kVramWords) < 0)
        gpu_hd_textures_reset_tracking();
}
namespace {
constexpr uint32_t kResidencyMagic = 0x52444850u; /* "PHDR" */
constexpr uint32_t kResidencyVersion = 2u;   /* 2: + the pack's identity */
constexpr size_t kResidencyHeader = 16u;
constexpr uint32_t kHashedResidencyMagic = 0x55444850u; /* "PHDU" */
constexpr uint32_t kHashedResidencyVersion = 1u;
constexpr size_t kHashedResidencyHeader = 12u; /* magic, version, count */
void put32(uint8_t* at, uint32_t v) { for (int i = 0; i < 4; ++i) at[i] = uint8_t(v >> (8 * i)); }
uint32_t get32(const uint8_t* at) { uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= uint32_t(at[i]) << (8 * i); return v; }
int hashed_residency_save(uint8_t** data, size_t* size) {
    const size_t uploads = hashed_texture_pack_upload_count(session->hashed);
    uint8_t* out = static_cast<uint8_t*>(std::malloc(kHashedResidencyHeader + uploads * 8));
    if (!out) return 0;
    uint32_t kept = 0;
    for (size_t i = 0; i < uploads; ++i) {
        uint16_t rect[4];
        if (!hashed_texture_pack_replaced_upload(session->hashed, i, rect)) continue;
        uint8_t* at = out + kHashedResidencyHeader + kept++ * 8;
        put32(at, rect[0] | uint32_t(rect[1]) << 16); put32(at + 4, rect[2] | uint32_t(rect[3]) << 16);
    }
    if (!kept) { std::free(out); return 0; }
    put32(out, kHashedResidencyMagic); put32(out + 4, kHashedResidencyVersion); put32(out + 8, kept);
    *data = out; *size = kHashedResidencyHeader + size_t(kept) * 8;
    return 1;
}
int hashed_residency_load(const uint8_t* data, size_t size) {
    if (size < kHashedResidencyHeader || get32(data) != kHashedResidencyMagic ||
        get32(data + 4) != kHashedResidencyVersion ||
        size != kHashedResidencyHeader + size_t(get32(data + 8)) * 8) return 0;
    int restored = 0;
    size_t area = 0;
    for (const uint8_t* at = data + kHashedResidencyHeader; at != data + size; at += 8) {
        const uint32_t xy = get32(at), wh = get32(at + 4);
        const uint16_t w = uint16_t(wh), h = uint16_t(wh >> 16);
        /* Resident uploads never overlap. */
        area += size_t(w) * h;
        if (area > kVramWords) break;
        restored |= hashed_texture_pack_readmit_upload(session->hashed, uint16_t(xy), uint16_t(xy >> 16),
                                                       w, h, native_vram, kVramWords);
    }
    return restored;
}
}
extern "C" int gpu_hd_textures_residency_save(uint8_t** data, size_t* size) {
    if (data) *data = nullptr;
    if (size) *size = 0;
    if (!data || !size || !session || !native_vram) return 0;
    if (!session->beetle) return hashed_residency_save(data, size);
    uint8_t* tracking = nullptr; size_t tracking_size = 0;
    if (!hd_texture_pack_tracking_state_save(session->beetle, &tracking, &tracking_size)) return 0;
    uint8_t* out = static_cast<uint8_t*>(std::malloc(kResidencyHeader + tracking_size));
    if (!out) { std::free(tracking); return 0; }
    put32(out, kResidencyMagic); put32(out + 4, kResidencyVersion);
    put32(out + 8, hd_texture_crc32_words_le(native_vram, kVramWords));
    put32(out + 12, hd_texture_pack_identity(session->beetle));
    if (tracking_size) std::memcpy(out + kResidencyHeader, tracking, tracking_size);
    std::free(tracking);
    *data = out; *size = kResidencyHeader + tracking_size;
    return 1;
}
extern "C" int gpu_hd_textures_residency_load(const uint8_t* data, size_t size) {
    if (!data || !session || !native_vram) return 0;
    /* The restored VRAM may still be on its way through the render thread. */
    gl_renderer_render_thread_sync("hd_residency");
    if (!session->beetle) return hashed_residency_load(data, size);
    if (size < kResidencyHeader) return 0;
    if (get32(data) != kResidencyMagic || get32(data + 4) != kResidencyVersion) return 0;
    /* Saved with another pack: its residency names other uploads. */
    if (get32(data + 12) != hd_texture_pack_identity(session->beetle)) return 0;
    if (get32(data + 8) != hd_texture_crc32_words_le(native_vram, kVramWords)) return 0;
    if (!hd_texture_pack_tracking_state_check(data + kResidencyHeader, size - kResidencyHeader)) return 0;
    return hd_texture_pack_tracking_state_load(session->beetle, data + kResidencyHeader,
                                               size - kResidencyHeader);
}
extern "C" void gpu_hd_textures_invalidate(int x, int y, int width, int height) {
    if (!session || width < 1 || height < 1) return;
    if (width > 1024 || height > 512) { gpu_hd_textures_reset_tracking(); return; }
    forget_originals(x, y, width, height);
    hd_texture_pack_invalidate(session->beetle, x & 1023, y & 511, width, height);
    hashed_texture_pack_invalidate(session->hashed, x & 1023, y & 511, width, height);
}
/* Remember a replaced upload for a restage. */
static void learn(const std::array<uint16_t, 4>& rect) {
    const auto seen = std::find(session->learned.begin(), session->learned.end(), rect);
    if (seen != session->learned.end()) {
        std::rotate(seen, seen + 1, session->learned.end());
    } else {
        /* Bounded by count and by area: a restage re-hashes at most one
         * VRAM's worth of words (~1 MiB of CRC), however large or many
         * the learned uploads (longest unseen dropped first). */
        session->learned.push_back(rect);
        size_t area = 0;
        for (const auto& r : session->learned) area += size_t(r[2]) * r[3];
        while (session->learned.size() > 1 &&
               (session->learned.size() > 256 || area > kVramWords)) {
            const auto& r = session->learned.front();
            area -= size_t(r[2]) * r[3];
            session->learned.erase(session->learned.begin());
        }
    }
}
extern "C" void gpu_hd_textures_track_upload(int x, int y, int width, int height,
                                             const uint16_t* words) {
    (void)words;
    if (!session || !native_vram || width < 1 || width > 1024 || height < 1 || height > 512) return;
    if (width == 1024 && height == 512) { gpu_hd_textures_reset_tracking(); return; }
    forget_originals(x, y, width, height);
    /* gpu.c's A0 staging already contains post-mask words. Read the canonical
     * mirror here also for host-initiated transfers which use raw input. */
    const size_t count = static_cast<size_t>(width) * height;
    std::unique_ptr<uint16_t[]> applied(new (std::nothrow) uint16_t[count]);
    if (!applied) { gpu_hd_textures_reset_tracking(); return; }
    for (int row = 0; row < height; ++row)
        for (int col = 0; col < width; ++col)
            applied[static_cast<size_t>(row) * width + col] =
                native_vram[((y + row) & 511) * 1024 + ((x + col) & 1023)];
    uint32_t hash = 0;
    hd_texture_pack_track_upload(session->beetle, x & 1023, y & 511, width, height,
                                 applied.get(), count, &hash);
    const int tracked = hashed_texture_pack_track_upload(session->hashed, x & 1023, y & 511, width, height,
                                                         native_vram, kVramWords);
    std::array<uint16_t, 4> rect{uint16_t(x & 1023), uint16_t(y & 511), uint16_t(width), uint16_t(height)};
    /* A hashed-name upload may have grown by coalescing: ask for its rectangle. */
    if (session->beetle ? hd_texture_pack_has_texture(session->beetle, hash)
                        : tracked && hashed_texture_pack_replaced_upload(session->hashed,
                              hashed_texture_pack_upload_count(session->hashed) - 1, rect.data())) {
        learn(rect);
    }
}
extern "C" void gpu_hd_textures_set_palette_source(GpuHdPaletteSource source) {
    palette_source = source; palette_rows.clear();
}
extern "C" void gpu_hd_textures_ask_palettes(int x, int y, int width, int height, const uint16_t* words,
                                             GpuHdPaletteNote note) {
    if (!palette_source || !session || session->beetle || !session->replacements || !words || width < 1 || height < 1) return;
    x &= 1023;
    /* All of VRAM is a restore, which asks again itself (restage). */
    if (x + width > 1024 || height > 512 || (width == 1024 && height == 512)) return;
    std::array<uint16_t, 1024> original;
    for (int row = 0; row < height; ++row) {
        const uint16_t* live = words + static_cast<size_t>(row) * width;
        const int at = (y + row) & 511;
        std::copy_n(live, width, original.data());
        if (!palette_source(x, at, width, live, original.data())) continue;
        try {
            if (palette_rows.size() < kPaletteRows) palette_rows.insert({uint16_t(x), uint16_t(at), uint16_t(width)});
        } catch (const std::exception&) {}      /* only a restage misses it */
        note(x, at, width, original.data());
    }
}
extern "C" void gpu_hd_textures_set_palette_original(int x, int y, int count, const uint16_t* original) {
    if (!session || x < 0 || y < 0 || y > 511 || count < 1 || x + count > 1024) return;
    try { if (!originals) originals = std::make_unique<Originals>(); } catch (const std::exception&) { return; }
    const size_t at = static_cast<size_t>(y) * 1024 + x;
    std::copy_n(original, count, originals->words.data() + at);
    std::memset(originals->known.data() + at, 1, static_cast<size_t>(count));
}
/* The restored palettes' originals, from the restored guest RAM. */
static void restage_palettes() {
    if (!palette_source || !session->replacements) return;
    std::array<uint16_t, 1024> original;
    for (const auto& r : palette_rows) {
        const uint16_t* live = native_vram + static_cast<size_t>(r[1]) * 1024 + r[0];
        std::copy_n(live, r[2], original.data());
        if (palette_source(r[0], r[1], r[2], live, original.data()))
            gpu_hd_textures_set_palette_original(r[0], r[1], r[2], original.data());
    }
}
extern "C" void gpu_hd_textures_restage(void) {
    gpu_hd_textures_reset_tracking();
    if (!session || !native_vram) return;
    /* Only a rectangle whose restored words still hash to a replacement key
     * becomes resident again: the same words at the same place as an upload
     * this session saw, so no identity is invented. */
    if (!session->beetle) {
        for (const auto& r : session->learned)
            hashed_texture_pack_readmit_upload(session->hashed, r[0], r[1], r[2], r[3], native_vram, kVramWords);
        restage_palettes();
        return;
    }
    std::vector<uint16_t> words;
    for (const auto& r : session->learned) {
        const size_t count = size_t(r[2]) * r[3];
        words.resize(count);
        for (unsigned row = 0; row < r[3]; ++row)
            for (unsigned col = 0; col < r[2]; ++col)
                words[size_t(row) * r[2] + col] = native_vram[((r[1] + row) & 511) * 1024 + ((r[0] + col) & 1023)];
        if (hd_texture_pack_has_texture(session->beetle, hd_texture_crc32_words_le(words.data(), count)))
            hd_texture_pack_track_upload(session->beetle, r[0], r[1], r[2], r[3], words.data(), count, nullptr);
    }
}
extern "C" int gpu_hd_textures_set_extra_root(const char* root, char* error, size_t capacity) {
    if (error && capacity) error[0] = 0;
    try {
        const std::string wanted = root ? root : "";
        if (session ? wanted == extra_root && session->extra == !wanted.empty() : wanted.empty()) {
            extra_root = wanted; return 1;
        }
        if (!session) {
            const std::string before = extra_root;
            extra_root = wanted;
            if (!gpu_hd_textures_configure("", 0, 0, error, capacity)) { extra_root = before; return 0; }
            extra_last = wanted;
            return 1;
        }
        if (session->beetle && !wanted.empty()) {
            fail(error, capacity, "A Beetle-format pack takes no extra texture folder."); return 0;
        }
        /* As the preview: draws already queued keep what they were given. */
        gl_renderer_invalidate_present();
        if (!hashed_texture_pack_set_overlay(session->hashed, wanted.c_str(), error, capacity)) return 0;
        const bool was_active = session->replacements || session->dump;
        extra_root = wanted;
        if (!wanted.empty()) extra_last = wanted;
        session->extra = !wanted.empty(); session->extra_error.clear();
        session->replacements = session->base || session->extra;
        const bool active = session->replacements || session->dump;
        if (active != was_active) {
            gl_renderer_set_hd_texture_mode(active);
            /* Nothing was tracked while it was off: only what is still in VRAM. */
            if (active && gl_renderer_hd_texture_mode()) gpu_hd_textures_restage();
            else if (active) gpu_hd_textures_reset_tracking();
        } else {
            uint16_t rect[4];
            for (size_t i = 0, n = hashed_texture_pack_upload_count(session->hashed); i < n; ++i)
                if (hashed_texture_pack_replaced_upload(session->hashed, i, rect)) learn({rect[0], rect[1], rect[2], rect[3]});
        }
        return 1;
    } catch (const std::exception& exception) { fail(error, capacity, exception.what()); return 0; }
}
static bool covers(const HashedTextureMatch& match, const HdTextureDrawQuery& query) {
    return match.clip_u <= query.u_first && match.clip_v <= query.v_first &&
        match.clip_u + match.clip_width > query.u_last && match.clip_v + match.clip_height > query.v_last;
}
static int acquire_draw(uint16_t tp, uint16_t cx, uint16_t cy,
                                            const int limits[4], uint32_t window,
                                            int semi, GpuHdTextureImage* image, bool allow_gl_cache) {
    if (!image) return 0;
    *image = {};
    if (!session) return 0;
    ++session->diag.draw_queries;
    HdTextureDrawQuery query{};
    if (!make_query(tp, cx, cy, limits, window, query)) return 0;
    dump_query(query, semi);
    if (!session->replacements || session->native_preview) return 0;
    /* The lease is made only for a draw that matched: most textured draws
     * (world geometry) miss, thousands per frame on the render thread. */
    std::unique_ptr<Lease> lease;
    if (session->beetle) {
        HdTextureMatch match{};
        if (hd_texture_pack_match(session->beetle, &query, &match) != HD_TEXTURE_LOOKUP_FOUND) return 0;
        lease.reset(new (std::nothrow) Lease);
        if (!lease) return 0;
        ++session->diag.matched_draws;
        hd_texture_pack_request_decode(session->beetle, match.entry.texture_hash, match.entry.palette_hash);
        if (hd_texture_pack_acquire_decoded(session->beetle, match.entry.texture_hash,
                                          match.entry.palette_hash, &lease->beetle) != HD_TEXTURE_LOOKUP_FOUND) return 0;
        const unsigned pixels_per_word = 4u >> query.depth;
        image->rgba = lease->beetle.rgba; image->width = lease->beetle.width;
        image->height = lease->beetle.height; image->stride = lease->beetle.stride;
        image->source_width = match.upload_width_words * pixels_per_word;
        image->source_height = match.upload_height;
        image->origin_u = query.u_first - (match.source_word_x * pixels_per_word + (query.u_first % pixels_per_word));
        image->origin_v = query.v_first - match.source_y;
        image->cache_key = (static_cast<uint64_t>(match.entry.texture_hash) << 32) | match.entry.palette_hash;
        image->alpha_mode = match.entry.palette_hash == HD_TEXTURE_PALETTE_INDEXED ? 5 : 1;
    } else {
        try {
            std::array<HashedTextureMatch,kMaxParts> matches{}; size_t count = 0;
            const int status = hashed_texture_pack_match_parts(session->hashed, &query, semi, matches.data(), matches.size(), &count);
            if (status != HD_TEXTURE_LOOKUP_FOUND || !count) {
                HdTextureDrawQuery original{};
                const unsigned known = status == HD_TEXTURE_LOOKUP_NONE ? original_query(query, original) : 0;
                if (!known || hashed_texture_pack_match_parts(session->hashed, &original, semi, matches.data(), matches.size(), &count) != HD_TEXTURE_LOOKUP_FOUND || !count) return 0;
                unsigned first = 255, last = 0;
                for (size_t i = 0; i < count; ++i) {
                    first = std::min<unsigned>(first, matches[i].key.palette_min);
                    last = std::max<unsigned>(last, matches[i].key.palette_max);
                }
                if (last >= known) return 0;
                if (!fit_fade(original, first, last, image->fade)) { ++session->diag.unlike_draws; return 0; }
                ++session->diag.faded_draws;
                query = original;       /* what the picture is made of stays the original's */
            }
            lease.reset(new (std::nothrow) Lease);
            if (!lease) return 0;
            ++session->diag.matched_draws;
            /* A picture of the extra root over the whole draw hides all below
             * it, at its own size; until it is decoded the rest is shown. */
            while (count > 1 && matches[count - 1].overlay && covers(matches[count - 1], query)) {
                const auto& top = matches[count - 1];
                uint32_t w, h;
                if ((allow_gl_cache && gl_renderer_hd_texture_cached(top.entry_id, generation, &w, &h)) ||
                    hashed_texture_pack_request_decode(session->hashed, top.entry_id) == HD_TEXTURE_LOOKUP_FOUND) {
                    matches[0] = top; count = 1;
                } else --count;
            }
            const auto& match = matches[0];
            if (count == 1 && covers(match, query)) {
                /* The GPU copy outlives the decoder's smaller CPU LRU. A draw
                 * using that copy must not queue another PNG decode. */
                if (allow_gl_cache && gl_renderer_hd_texture_cached(match.entry_id, generation,
                        &image->width, &image->height)) {
                    image->stride = image->width * 4u;
                } else {
                    hashed_texture_pack_request_decode(session->hashed, match.entry_id);
                    if (hashed_texture_pack_acquire_decoded(session->hashed, match.entry_id, &lease->hashed) != HD_TEXTURE_LOOKUP_FOUND) return 0;
                    image->rgba = lease->hashed.rgba; image->width = lease->hashed.width;
                    image->height = lease->hashed.height; image->stride = lease->hashed.stride;
                }
                image->source_width = match.source_width; image->source_height = match.source_height;
                image->origin_u = match.origin_u; image->origin_v = match.origin_v;
                image->cache_key = match.entry_id;
                image->alpha_mode = match.key.semitransparent ? 3 : 2;
            } else {
                std::array<uint16_t,256> palette{};
                auto signature = composition_signature(query, matches, count, palette);
                const uint64_t full_mask = count == 64 ? UINT64_MAX : (UINT64_C(1) << count) - 1;
                /* An immutable, complete composition already owns all source
                 * pixels. Reuse it even after those decoded PNGs are evicted.
                 * Partial compositions still check for newly ready parts. */
                lease->composition = find_composition(signature, full_mask);
                if (!lease->composition) {
                    DecodedParts decoded; size_t ready = 0;
                    for (size_t i = 0; i < count; ++i) {
                        hashed_texture_pack_request_decode(session->hashed, matches[i].entry_id);
                        if (hashed_texture_pack_acquire_decoded(session->hashed, matches[i].entry_id, &decoded.pixels[i]) == HD_TEXTURE_LOOKUP_FOUND) ++ready;
                    }
                    if (!ready) return 0;
                    lease->composition = compose(query, matches, decoded, count, std::move(signature), palette);
                }
                if (!lease->composition) return 0;
                const auto& composed = *lease->composition;
                image->rgba = composed.rgba.data(); image->width = composed.width;
                image->height = composed.height; image->stride = composed.width * 4u;
                image->source_width = query.u_last - query.u_first + 1;
                image->source_height = query.v_last - query.v_first + 1;
                image->origin_u = query.u_first; image->origin_v = query.v_first;
                image->cache_key = composed.cache_key; image->alpha_mode = 4;
            }
        } catch (const std::exception&) { return 0; }
    }
    image->generation = generation; image->lease = lease.release();
    ++session->diag.ready_draws;
    return 1;
}
extern "C" int gpu_hd_textures_acquire_draw(uint16_t tp, uint16_t cx, uint16_t cy,
    const int limits[4], uint32_t window, int semi, GpuHdTextureImage* image) {
    return acquire_draw(tp, cx, cy, limits, window, semi, image, false);
}
extern "C" int gpu_hd_textures_acquire_gl_draw(uint16_t tp, uint16_t cx, uint16_t cy,
    const int limits[4], uint32_t window, int semi, GpuHdTextureImage* image) {
    return acquire_draw(tp, cx, cy, limits, window, semi, image, true);
}
extern "C" void gpu_hd_textures_release_image(GpuHdTextureImage* image) {
    if (!image) return;
    delete static_cast<Lease*>(image->lease); *image = {};
}
extern "C" void gpu_hd_textures_observe_draw(uint16_t tp, uint16_t cx, uint16_t cy,
    const int limits[4], uint32_t window, int semi) {
    if (!session || !session->dump || session->dump_failed) return;
    HdTextureDrawQuery query{};
    if (make_query(tp, cx, cy, limits, window, query)) {
        ++session->diag.draw_queries; dump_query(query, semi);
    }
}
