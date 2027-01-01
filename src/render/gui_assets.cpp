#include "render/gui_assets.hpp"

#include "core/disk_cache.hpp"
#include "net/skin_store.hpp"
#include "world/zip_png.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace ss {

namespace {

constexpr uint32_t kFont8X = 0, kFont16X = 128, kFont24X = 384;
constexpr uint32_t kSpriteY = 384;
constexpr uint32_t kDynY = 704, kDynCols = 32, kDynMax = 640;  // a 16 px and an 8 px cell per glyph
constexpr uint32_t kLeftW = 1024;
constexpr uint32_t kFaceY = 1024, kPotionY = 1088;
constexpr uint32_t kContX = 1024, kContY = 576, kContW = 768, kContRows = 222;

// 1.8.9 icons.png / widgets.png / inventory.png rectangles in GUI pixels
enum SrcImage : uint8_t { ICONS, WIDGETS, INVENTORY };
struct SpriteSrc {
    SrcImage from;
    uint16_t x, y, w, h;
};
constexpr SpriteSrc kSrc[GuiAssets::POTION_FIRST] = {
    {WIDGETS, 0, 0, 182, 22}, {WIDGETS, 0, 22, 24, 22}, {ICONS, 0, 64, 182, 5}, {ICONS, 0, 69, 182, 5},
    {ICONS, 16, 0, 9, 9}, {ICONS, 52, 0, 9, 9}, {ICONS, 61, 0, 9, 9}, {ICONS, 160, 0, 9, 9}, {ICONS, 169, 0, 9, 9},
    {ICONS, 16, 9, 9, 9}, {ICONS, 25, 9, 9, 9}, {ICONS, 34, 9, 9, 9},
    {ICONS, 16, 27, 9, 9}, {ICONS, 61, 27, 9, 9}, {ICONS, 52, 27, 9, 9},
    {WIDGETS, 0, 46, 200, 20}, {WIDGETS, 0, 66, 200, 20}, {WIDGETS, 0, 86, 200, 20},
    {ICONS, 0, 74, 182, 5}, {ICONS, 0, 79, 182, 5}, {ICONS, 0, 84, 182, 5}, {ICONS, 0, 89, 182, 5},
    {ICONS, 0, 176, 10, 8}, {ICONS, 0, 184, 10, 8}, {ICONS, 0, 192, 10, 8}, {ICONS, 0, 200, 10, 8}, {ICONS, 0, 208, 10, 8}, {ICONS, 0, 216, 10, 8},
    {ICONS, 25, 0, 9, 9}, {ICONS, 88, 0, 9, 9}, {ICONS, 97, 0, 9, 9}, {ICONS, 124, 0, 9, 9}, {ICONS, 133, 0, 9, 9},
    {ICONS, 16, 18, 9, 9}, {ICONS, 25, 18, 9, 9}, {ICONS, 52, 9, 9, 9}, {ICONS, 88, 9, 9, 9}, {ICONS, 97, 9, 9, 9},
    {ICONS, 133, 27, 9, 9}, {ICONS, 88, 27, 9, 9}, {ICONS, 97, 27, 9, 9}, {ICONS, 0, 0, 16, 16}, {ICONS, 16, 27, 9, 9}, {ICONS, 16, 27, 9, 9},
};

// FontRenderer's character table for ascii.png outside of 0x20..0x7E
constexpr uint16_t kLow[25] = {0xC0, 0xC1, 0xC2, 0xC8, 0xCA, 0xCB, 0xCD, 0xD3, 0xD4, 0xD5, 0xDA, 0xDF, 0xE3,
                               0xF5, 0x11F, 0x130, 0x131, 0x152, 0x153, 0x15E, 0x15F, 0x174, 0x175, 0x17E, 0x207};
constexpr uint16_t kHigh[127] = {
    0xC7, 0xFC, 0xE9, 0xE2, 0xE4, 0xE0, 0xE5, 0xE7, 0xEA, 0xEB, 0xE8, 0xEF, 0xEE, 0xEC, 0xC4, 0xC5,
    0xC9, 0xE6, 0xC6, 0xF4, 0xF6, 0xF2, 0xFB, 0xF9, 0xFF, 0xD6, 0xDC, 0xF8, 0xA3, 0xD8, 0xD7, 0x192,
    0xE1, 0xED, 0xF3, 0xFA, 0xF1, 0xD1, 0xAA, 0xBA, 0xBF, 0xAE, 0xAC, 0xBD, 0xBC, 0xA1, 0xAB, 0xBB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x3B1, 0x3B2, 0x393, 0x3C0, 0x3A3, 0x3C3, 0x3BC, 0x3C4, 0x3A6, 0x398, 0x3A9, 0x3B4, 0x221E, 0x2205, 0x2208, 0x2229,
    0x2261, 0xB1, 0x2265, 0x2264, 0x2320, 0x2321, 0xF7, 0x2248, 0xB0, 0x2219, 0xB7, 0x221A, 0x207F, 0xB2, 0x25A0};

struct Image {
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

/// Area-averaged copy with premultiplied alpha; an exact copy when the sizes match.
void resample(const Image& src, float sx, float sy, float sw, float sh,
              std::vector<uint8_t>& dst, uint32_t dst_stride, uint32_t dx, uint32_t dy, uint32_t dw, uint32_t dh) {
    for (uint32_t y = 0; y < dh; ++y) {
        const float y0 = sy + sh * static_cast<float>(y) / static_cast<float>(dh);
        const float y1 = sy + sh * static_cast<float>(y + 1u) / static_cast<float>(dh);
        for (uint32_t x = 0; x < dw; ++x) {
            const float x0 = sx + sw * static_cast<float>(x) / static_cast<float>(dw);
            const float x1 = sx + sw * static_cast<float>(x + 1u) / static_cast<float>(dw);
            float acc[3]{}, alpha = 0.0f, area = 0.0f;
            for (int py = static_cast<int>(y0); static_cast<float>(py) < y1 - 1e-4f; ++py) {
                const float hy = std::min(y1, static_cast<float>(py + 1)) - std::max(y0, static_cast<float>(py));
                for (int px = static_cast<int>(x0); static_cast<float>(px) < x1 - 1e-4f; ++px) {
                    const float a = hy * (std::min(x1, static_cast<float>(px + 1)) - std::max(x0, static_cast<float>(px)));
                    if (px < 0 || py < 0 || px >= static_cast<int>(src.w) || py >= static_cast<int>(src.h)) continue;
                    const uint8_t* s = &src.rgba[(static_cast<size_t>(py) * src.w + static_cast<size_t>(px)) * 4u];
                    const float sa = a * static_cast<float>(s[3]);
                    for (int c = 0; c < 3; ++c) acc[c] += sa * static_cast<float>(s[c]);
                    alpha += sa;
                    area += a;
                }
            }
            uint8_t* d = &dst[(static_cast<size_t>(dy + y) * dst_stride + dx + x) * 4u];
            for (int c = 0; c < 3; ++c) d[c] = (alpha > 0.0f) ? static_cast<uint8_t>(acc[c] / alpha + 0.5f) : 0u;
            d[3] = (area > 0.0f) ? static_cast<uint8_t>(alpha / area + 0.5f) : 0u;
        }
    }
}

bool read_image(const std::vector<ZipArchive>& zips, const char* name, uint32_t want_w, Image& out) {
    std::vector<uint8_t> png;
    bool found = false;
    for (const ZipArchive& z : zips) {
        Image im;
        if (!z.read_file(name, png) || !decode_png_rgba(png.data(), png.size(), im.w, im.h, im.rgba)) continue;
        // Exact native size wins, otherwise keep the first archive's
        if (!found || (im.w == want_w && out.w != want_w)) out = std::move(im);
        found = true;
        if (out.w == want_w) break;
    }
    return found;
}

}  // namespace

GuiAssets::GuiAssets() : pixels(static_cast<size_t>(kW) * kH * 4u, 0u) {}

GuiAssets::~GuiAssets() {
    if (unicode_fd_ >= 0) close(unicode_fd_);
}

int GuiAssets::ascii_index(uint32_t cp) {
    if (cp >= 0x20u && cp <= 0x7Eu) return static_cast<int>(cp);
    if (cp < 0xA0u) return -1;
    for (size_t i = 0; i < std::size(kLow); ++i) {
        if (kLow[i] == cp) return static_cast<int>(i);
    }
    for (size_t i = 0; i < std::size(kHigh); ++i) {
        if (kHigh[i] == cp) return static_cast<int>(128u + i);
    }
    return -1;
}

uint32_t GuiAssets::next_code_point(std::string_view s, size_t& i) {
    const uint8_t c = static_cast<uint8_t>(s[i++]);
    if (c < 0x80u) return c;
    const int extra = (c >= 0xF0u && c < 0xF8u) ? 3 : (c >= 0xE0u && c < 0xF0u) ? 2 : (c >= 0xC2u && c < 0xE0u) ? 1 : -1;
    if (extra < 0 || i + static_cast<size_t>(extra) > s.size()) return 0xFFFDu;
    uint32_t cp = c & (0x3Fu >> extra);
    for (int k = 0; k < extra; ++k) {
        const uint8_t n = static_cast<uint8_t>(s[i + static_cast<size_t>(k)]);
        if ((n & 0xC0u) != 0x80u) return 0xFFFDu;
        cp = (cp << 6) | (n & 0x3Fu);
    }
    i += static_cast<size_t>(extra);
    return cp;
}

void GuiAssets::bake_fallback(const uint8_t (*font8x8)[8]) {
    Image im{128u, 128u, std::vector<uint8_t>(128u * 128u * 4u, 0u)};
    std::fill(std::begin(ascii_w_), std::end(ascii_w_), 0.0f);
    for (uint32_t g = 0; g < 95u; ++g) {
        const uint32_t idx = g + 32u;
        int right = -1;
        for (uint32_t y = 0; y < 8u; ++y) {
            for (uint32_t x = 0; x < 8u; ++x) {
                if (((font8x8[g][y] >> x) & 1u) == 0u) continue;
                std::memset(&im.rgba[(((idx / 16u) * 8u + y) * 128u + (idx % 16u) * 8u + x) * 4u], 0xFF, 4u);
                right = std::max(right, static_cast<int>(x));
            }
        }
        ascii_w_[idx] = static_cast<float>(right + 1);
    }
    resample(im, 0, 0, 128, 128, pixels, kW, kFont8X, 0, 128, 128);
    resample(im, 0, 0, 128, 128, pixels, kW, kFont16X, 0, 256, 256);
    resample(im, 0, 0, 128, 128, pixels, kW, kFont24X, 0, 384, 384);
}

bool GuiAssets::bake_packs(const std::vector<std::string>& archives) {
    std::vector<ZipArchive> zips;
    for (const std::string& a : archives) {
        ZipArchive z;
        if (z.open(a)) zips.push_back(std::move(z));
    }
    if (zips.empty()) return false;

    Image f8, f16;
    const char* kAscii = "assets/minecraft/textures/font/ascii.png";
    if (read_image(zips, kAscii, 128u, f8) && read_image(zips, kAscii, 256u, f16)) {
        auto full = [&](const Image& im, uint32_t x, uint32_t size) {
            resample(im, 0, 0, static_cast<float>(im.w), static_cast<float>(im.h), pixels, kW, x, 0, size, size);
        };
        full(f8, kFont8X, 128u);
        full(f16, kFont16X, 256u);
        full(f16, kFont24X, 384u);
        // FontRenderer.readFontTexture: the last column with any ink decides the width
        for (uint32_t idx = 0; idx < 256u; ++idx) {
            const uint32_t cell = f8.w / 16u;
            int right = -1;
            for (uint32_t y = 0; y < cell; ++y) {
                for (uint32_t x = 0; x < cell; ++x) {
                    const size_t o = ((static_cast<size_t>(idx / 16u) * cell + y) * f8.w + (idx % 16u) * cell + x) * 4u;
                    if (f8.rgba[o + 3u] != 0u) right = std::max(right, static_cast<int>(x));
                }
            }
            ascii_w_[idx] = std::floor(0.5f + static_cast<float>(right + 1) * 8.0f / static_cast<float>(cell));
        }
    }

    has_sprites = true;
    // The first HUD sprites share the left half with the fonts, later ones fill the right half
    struct Shelf {
        uint32_t x0, x1, x, y, row_h;
        void place(uint32_t w, uint32_t h, uint32_t& out_x, uint32_t& out_y) {
            if (x + w > x1) {
                x = x0;
                y += row_h + 1u;
                row_h = 0;
            }
            out_x = x;
            out_y = y;
            x += w + 1u;
            row_h = std::max(row_h, h);
        }
        void new_row() {
            if (x == x0) return;
            x = x0;
            y += row_h + 1u;
            row_h = 0;
        }
    };
    Shelf left{0, kLeftW, 0, kSpriteY, 0}, right{kLeftW, kW, kLeftW, 0, 0}, potions{0, kLeftW, 0, kPotionY, 0};
    for (uint32_t s = 1; s <= kMaxGuiScale; ++s) {
        Image img[3];
        const uint32_t want = (s == 1u) ? 256u : 512u;
        if (!read_image(zips, "assets/minecraft/textures/gui/icons.png", want, img[ICONS]) ||
            !read_image(zips, "assets/minecraft/textures/gui/widgets.png", want, img[WIDGETS]) ||
            !read_image(zips, "assets/minecraft/textures/gui/container/inventory.png", want, img[INVENTORY])) {
            has_sprites = false;
            break;
        }
        for (int i = 0; i < SPRITE_COUNT; ++i) {
            SpriteSrc r{INVENTORY, 0, 0, 18, 18};
            if (i < POTION_FIRST) {
                r = kSrc[i];
            } else {
                r.x = static_cast<uint16_t>(((i - POTION_FIRST) % 8) * 18);
                r.y = static_cast<uint16_t>(198 + ((i - POTION_FIRST) / 8) * 18);
            }
            Shelf& shelf = i < BUTTON_OFF ? left : i < POTION_FIRST ? right : potions;
            const Image& im = img[r.from];
            const float k = static_cast<float>(im.w) / 256.0f;
            const uint32_t w = r.w * s, h = r.h * s;
            uint32_t x = 0, y = 0;
            shelf.place(w, h, x, y);
            resample(im, r.x * k, r.y * k, r.w * k, r.h * k, pixels, kW, x, y, w, h);
            if (i == SATURATION_FULL || i == SATURATION_HALF) {
                // The outline of the empty drumstick in gold, as far as the filling reaches
                const SpriteSrc fill = kSrc[i == SATURATION_FULL ? FOOD_FULL : FOOD_HALF];
                std::vector<uint8_t> food(static_cast<size_t>(w) * h * 4u);
                resample(im, fill.x * k, fill.y * k, fill.w * k, fill.h * k, food, w, 0, 0, w, h);
                auto filled = [&](int px, int py) { return px >= 0 && py >= 0 && px < static_cast<int>(w) && py < static_cast<int>(h) && food[(static_cast<size_t>(py) * w + static_cast<size_t>(px)) * 4u + 3u] > 96u; };
                const int reach = static_cast<int>(s);
                for (int py = 0; py < static_cast<int>(h); ++py) {
                    for (int px = 0; px < static_cast<int>(w); ++px) {
                        uint8_t* d = &pixels[(static_cast<size_t>(y + static_cast<uint32_t>(py)) * kW + x + static_cast<uint32_t>(px)) * 4u];
                        bool rim = d[3] > 96u && !filled(px, py), near = false;
                        for (int oy = -reach; oy <= reach && rim && !near; ++oy) {
                            for (int ox = -reach; ox <= reach && !near; ++ox) near = filled(px + ox, py + oy);
                        }
                        const uint8_t gold[4] = {255, 204, 40, 255}, none[4] = {0, 0, 0, 0};
                        std::memcpy(d, rim && near ? gold : none, 4u);
                    }
                }
            }
            sprites_[s - 1u][i] = {static_cast<uint16_t>(x), static_cast<uint16_t>(y),
                                   static_cast<uint16_t>(w), static_cast<uint16_t>(h)};
        }
        left.new_row();
        right.new_row();
        potions.new_row();
    }
    if (right.y > kContY || potions.y > kH || left.y > kDynY) has_sprites = false;

    const char* kDefaultSkins[2] = {"assets/minecraft/textures/entity/steve.png", "assets/minecraft/textures/entity/alex.png"};
    for (uint32_t i = 0; i < 2u; ++i) {
        Image im;
        if (!read_image(zips, kDefaultSkins[i], 64u, im)) continue;
        const std::vector<uint8_t> skin = normalize_skin(im.rgba, im.w, im.h, false);
        if (!skin.empty()) set_face(i, skin.data());
    }

    for (const char* name : {"assets/minecraft/textures/blocks/fire_layer_1.png", "assets/minecraft/textures/block/fire_1.png"}) {
        Image im;
        if (!read_image(zips, name, 64u, im) || im.w == 0 || im.h < im.w * kFireFrames) continue;
        for (uint32_t f = 0; f < kFireFrames; ++f) {
            const Rect r = fire_frame(f);
            const uint32_t from = f * (im.h / im.w) / kFireFrames;
            resample(im, 0.0f, static_cast<float>(from * im.w), static_cast<float>(im.w), static_cast<float>(im.w), pixels, kW, r.x, r.y, r.w, r.h);
        }
        break;
    }

    destroy_stages.clear();
    destroy_res = 0;
    for (int i = 0; i < 10; ++i) {
        char name[80];
        Image im;
        std::vector<uint8_t> png;
        bool ok = false;
        for (const char* dir : {"block", "blocks"}) {
            std::snprintf(name, sizeof(name), "assets/minecraft/textures/%s/destroy_stage_%d.png", dir, i);
            if ((ok = read_image(zips, name, 64u, im))) break;
        }
        if (!ok || im.w != im.h || (destroy_res != 0u && im.w != destroy_res)) {
            destroy_stages.clear();
            destroy_res = 0;
            break;
        }
        destroy_res = im.w;
        destroy_stages.insert(destroy_stages.end(), im.rgba.begin(), im.rgba.end());
    }

    // Unicode pages as one bit per pixel, so a single glyph can be read later without unpacking anything
    std::vector<uint8_t> bits(65536u * 32u, 0u);
    bool any = false;
    for (uint32_t page = 0; page < 256u; ++page) {
        char name[80];
        std::snprintf(name, sizeof(name), "assets/minecraft/textures/font/unicode_page_%02x.png", page);
        Image im;
        if (!read_image(zips, name, 256u, im) || im.w != 256u || im.h != 256u) continue;
        any = true;
        for (uint32_t py = 0; py < 256u; ++py) {
            for (uint32_t px = 0; px < 256u; ++px) {
                if (im.rgba[(py * 256u + px) * 4u + 3u] < 128u) continue;
                const uint32_t cp = (page << 8) | ((py / 16u) << 4) | (px / 16u);
                bits[cp * 32u + (py % 16u) * 2u + ((px % 16u) >> 3)] |= static_cast<uint8_t>(1u << (px & 7u));
            }
        }
    }
    if (any) atomic_write_file(cache_dir_path() + "/gui_unicode_v1.bin", bits.data(), bits.size());
    return true;
}

void GuiAssets::load(const std::string& pack_dir, const std::string& jar_path, const uint8_t (*font8x8)[8]) {
    bake_fallback(font8x8);

    std::vector<std::string>& archives = archives_;
    archives.clear();
    if (!pack_dir.empty()) archives.push_back(pack_dir + "/Faithful 32x - 1.8.9.zip");
    archives.push_back("assets/packs/faithful_64.zip");
    if (!jar_path.empty()) archives.push_back(jar_path);

    struct Header {
        uint64_t key;
        uint32_t destroy_res;
        uint32_t has_sprites;
        float ascii_w[256];
        Rect sprites[kMaxGuiScale][SPRITE_COUNT];
    };
    const uint64_t key = fingerprint_files(fnv1a_str("SS_GUI_V4", 14695981039346656037ULL), archives);
    const std::string path = cache_dir_path() + "/gui_v4.bin";
    std::vector<uint8_t> blob;
    Header h{};
    bool hit = false;
    if (read_cache_file(path, blob) && blob.size() >= sizeof(Header) + pixels.size()) {
        std::memcpy(&h, blob.data(), sizeof(h));
        const size_t stages = static_cast<size_t>(h.destroy_res) * h.destroy_res * 40u;
        if (h.key == key && h.destroy_res <= 512u && blob.size() == sizeof(Header) + pixels.size() + stages) {
            std::memcpy(pixels.data(), blob.data() + sizeof(h), pixels.size());
            destroy_stages.assign(blob.begin() + static_cast<ptrdiff_t>(sizeof(h) + pixels.size()), blob.end());
            destroy_res = h.destroy_res;
            has_sprites = h.has_sprites != 0u;
            std::memcpy(ascii_w_, h.ascii_w, sizeof(ascii_w_));
            std::memcpy(sprites_, h.sprites, sizeof(sprites_));
            hit = true;
        }
    }
    if (!hit && bake_packs(archives)) {
        h.key = key;
        h.destroy_res = destroy_res;
        h.has_sprites = has_sprites ? 1u : 0u;
        std::memcpy(h.ascii_w, ascii_w_, sizeof(ascii_w_));
        std::memcpy(h.sprites, sprites_, sizeof(sprites_));
        blob.resize(sizeof(h));
        std::memcpy(blob.data(), &h, sizeof(h));
        blob.insert(blob.end(), pixels.begin(), pixels.end());
        blob.insert(blob.end(), destroy_stages.begin(), destroy_stages.end());
        atomic_write_file(path, blob.data(), blob.size());
    }
    unicode_fd_ = open((cache_dir_path() + "/gui_unicode_v1.bin").c_str(), O_RDONLY | O_CLOEXEC);
}

bool GuiAssets::potion_sprite(int id, Sprite& out) {
    // Column and row in the 8x3 grid of inventory.png, by effect id
    static constexpr int8_t kIcon[24] = {-1, 0, 1, 2, 3, 4, -1, -1, 10, 11, 7, 14, 15, 16, 8, 13, 12, 9, 5, 6, 17, 23, 18, -1};
    if (id < 1 || id > 22 || kIcon[id] < 0) return false;
    out = static_cast<Sprite>(POTION_FIRST + kIcon[id]);
    return true;
}

bool GuiAssets::load_container(const std::string& name, uint32_t gui_scale) {
    const uint32_t s = std::clamp(gui_scale, 1u, kMaxGuiScale);
    if (name == container_ && s == container_scale_) return container_ok_;
    container_ = name;
    container_scale_ = s;
    container_ok_ = false;

    const uint32_t w = 256u * s, h = kContRows * s;
    const size_t bytes = static_cast<size_t>(w) * h * 4u;
    const std::string path = cache_dir_path() + "/gui_c1_" + name + "_" + std::to_string(s) + ".bin";
    const uint64_t key = fingerprint_files(fnv1a_str("SS_GUI_C1", 14695981039346656037ULL), archives_);
    std::vector<uint8_t> blob;
    uint64_t have = 0;
    if (read_cache_file(path, blob) && blob.size() == sizeof(key) + bytes) std::memcpy(&have, blob.data(), sizeof(have));
    if (have != key) {
        std::vector<ZipArchive> zips;
        for (const std::string& a : archives_) {
            ZipArchive z;
            if (z.open(a)) zips.push_back(std::move(z));
        }
        Image im;
        if (!read_image(zips, ("assets/minecraft/textures/gui/container/" + name + ".png").c_str(), s == 1u ? 256u : 512u, im)) return false;
        const float k = static_cast<float>(im.w) / 256.0f;
        blob.assign(sizeof(key), 0u);
        std::vector<uint8_t> px(bytes);
        resample(im, 0, 0, static_cast<float>(im.w), static_cast<float>(kContRows) * k, px, w, 0, 0, w, h);
        std::memcpy(blob.data(), &key, sizeof(key));
        blob.insert(blob.end(), px.begin(), px.end());
        atomic_write_file(path, blob.data(), blob.size());
    }
    for (uint32_t y = 0; y < h; ++y) {
        std::memcpy(&pixels[(static_cast<size_t>(kContY + y) * kW + kContX) * 4u], blob.data() + sizeof(key) + static_cast<size_t>(y) * w * 4u, static_cast<size_t>(w) * 4u);
    }
    static_assert(kContX + kContW <= kW && kContY + kContRows * kMaxGuiScale <= kH);
    dirty.push_back({kContX, kContY, static_cast<uint16_t>(w), static_cast<uint16_t>(h)});
    container_ok_ = true;
    return true;
}

GuiAssets::Rect GuiAssets::container_part(uint32_t x, uint32_t y, uint32_t w, uint32_t h) const {
    const uint32_t s = container_scale_;
    return {static_cast<uint16_t>(kContX + x * s), static_cast<uint16_t>(kContY + y * s), static_cast<uint16_t>(w * s), static_cast<uint16_t>(h * s)};
}

GuiAssets::Rect GuiAssets::face(uint32_t index) const {
    const uint32_t i = index < kMaxFaces ? index : 0u;
    return {static_cast<uint16_t>((i % 128u) * 8u), static_cast<uint16_t>(kFaceY + (i / 128u) * 8u), 8, 8};
}

void GuiAssets::set_face(uint32_t index, const uint8_t* rgba) {
    if (index >= kMaxFaces || !rgba) return;
    const Rect r = face(index);
    for (uint32_t y = 0; y < 8u; ++y) {
        for (uint32_t x = 0; x < 8u; ++x) {
            const uint8_t* base = rgba + ((8u + y) * 64u + 8u + x) * 4u;
            const uint8_t* hat = rgba + ((8u + y) * 64u + 40u + x) * 4u;
            uint8_t* d = &pixels[(static_cast<size_t>(r.y + y) * kW + r.x + x) * 4u];
            std::memcpy(d, hat[3] >= 128u ? hat : base, 3u);
            d[3] = 255u;
        }
    }
    dirty.push_back(r);
}

const GuiAssets::DynGlyph& GuiAssets::dynamic_glyph(uint32_t cp) {
    static const DynGlyph kMissing{};
    auto it = std::lower_bound(dyn_.begin(), dyn_.end(), cp, [](const DynGlyph& g, uint32_t v) { return g.cp < v; });
    if (it != dyn_.end() && it->cp == cp) return *it;
    if (dyn_.size() >= kDynMax) return kMissing;

    DynGlyph g{cp, static_cast<uint16_t>(dyn_.size()), 0.0f, false};
    uint8_t bits[32];
    if (unicode_fd_ >= 0 && cp < 65536u &&
        pread(unicode_fd_, bits, sizeof(bits), static_cast<off_t>(cp) * 32) == static_cast<ssize_t>(sizeof(bits))) {
        int lo = 16, hi = -1;
        Image im{16u, 16u, std::vector<uint8_t>(16u * 16u * 4u, 0u)};
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                if (((bits[y * 2 + (x >> 3)] >> (x & 7)) & 1u) == 0u) continue;
                lo = std::min(lo, x);
                hi = std::max(hi, x);
            }
        }
        if (hi >= lo) {
            for (int y = 0; y < 16; ++y) {
                for (int x = lo; x <= hi; ++x) {
                    if ((bits[y * 2 + (x >> 3)] >> (x & 7)) & 1u) std::memset(&im.rgba[static_cast<size_t>(y * 16 + x - lo) * 4u], 0xFF, 4u);
                }
            }
            const uint32_t x = (g.slot % kDynCols) * 32u, y = kDynY + (g.slot / kDynCols) * 16u;
            resample(im, 0, 0, 16, 16, pixels, kW, x, y, 16, 16);
            resample(im, 0, 0, 16, 16, pixels, kW, x + 16u, y, 8, 8);
            g.w = static_cast<float>(hi - lo + 1) * 0.5f;
            g.present = true;
            dirty.push_back({static_cast<uint16_t>(x), static_cast<uint16_t>(y), 32, 16});
        }
    }
    return *dyn_.insert(it, g);
}

float GuiAssets::advance(uint32_t cp) {
    if (cp == ' ') return 4.0f;
    const int idx = ascii_index(cp);
    if (idx >= 0 && ascii_w_[idx] > 0.0f) return ascii_w_[idx] + 1.0f;
    return glyph(cp, 8.0f).advance;
}

GuiAssets::Glyph GuiAssets::glyph(uint32_t cp, float px) {
    Glyph out{};
    if (cp == ' ') {
        out.advance = 4.0f;
        return out;
    }
    int idx = ascii_index(cp);
    if (idx < 0 || ascii_w_[idx] <= 0.0f) {
        const DynGlyph& d = dynamic_glyph(cp);
        if (d.present) {
            const bool small = px < 12.0f;
            const uint32_t x = (d.slot % kDynCols) * 32u, y = kDynY + (d.slot / kDynCols) * 16u;
            const float w = std::ceil(d.w);
            const uint32_t cell = small ? 8u : 16u;
            out.cell = {static_cast<uint16_t>(x + (small ? 16u : 0u)), static_cast<uint16_t>(y),
                        static_cast<uint16_t>(w * static_cast<float>(cell) / 8.0f), static_cast<uint16_t>(cell)};
            out.w = w;
            out.advance = w + 1.0f;
            return out;
        }
        idx = '?';
    }
    const uint32_t base = (px < 12.0f) ? kFont8X : (px >= 20.0f && px < 28.0f) ? kFont24X : kFont16X;
    const uint32_t cell = (base == kFont8X) ? 8u : (base == kFont24X) ? 24u : 16u;
    out.w = ascii_w_[idx];
    out.advance = out.w + 1.0f;
    out.cell = {static_cast<uint16_t>(base + static_cast<uint32_t>(idx % 16) * cell), static_cast<uint16_t>(static_cast<uint32_t>(idx / 16) * cell),
                static_cast<uint16_t>(out.w * static_cast<float>(cell) / 8.0f), static_cast<uint16_t>(cell)};
    return out;
}

}  // namespace ss
