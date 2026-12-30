#include "bench/scenic_scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <queue>

namespace ss {

namespace {

inline uint16_t blk(int id, int meta = 0) {
    return static_cast<uint16_t>(((id & 0xFF) << 4) | (meta & 0xF));
}

inline uint32_t hash2i(int x, int z) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u ^ static_cast<uint32_t>(z) * 668265263u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return h ^ (h >> 16u);
}

inline float smooth_noise(float x, float z) {
    return std::sin(x * 0.055f) * std::cos(z * 0.048f) * 4.2f +
           std::sin((x + z) * 0.028f) * 3.1f +
           std::cos(x * 0.11f - z * 0.09f) * 1.4f;
}

inline uint8_t light_emission(uint16_t st) {
    const int id = st >> 4;
    switch (id) {
        case 10: case 11: case 89: case 91: case 124: case 169: return 15;
        case 50: return 14;
        case 62: return 13;
        case 74: return 9;
        case 76: return 7;
        default: return 0;
    }
}

inline bool is_light_opaque(uint16_t st) {
    const int id = st >> 4;
    switch (id) {
        case 0: case 6: case 20: case 30: case 31: case 32: case 37: case 38:
        case 39: case 40: case 44: case 50: case 51: case 53: case 59: case 65:
        case 67: case 75: case 76: case 78: case 83: case 85: case 95: case 101:
        case 102: case 106: case 107: case 108: case 109: case 111: case 126:
        case 134: case 135: case 136: case 139: case 160: case 171: case 175:
            return false;
        default:
            return true;
    }
}

inline uint8_t light_atten(uint16_t st) {
    const int id = st >> 4;
    if (id == 8 || id == 9 || id == 79) return 2;
    if (id == 18 || id == 161) return 1;
    if (is_light_opaque(st)) return 15;
    return 0;
}

void place_oak_tree(ChunkWorld& w, int wx, int wy, int wz, int height, bool birch) {
    const uint16_t log_st = birch ? blk(17, 2) : blk(17, 0);
    const uint16_t leaf_st = birch ? blk(18, 2) : blk(18, 0);
    for (int y = 0; y < height; ++y) {
        w.set_block_state(wx, wy + y, wz, log_st);
    }
    const int top = wy + height - 1;
    for (int dy = -2; dy <= 1; ++dy) {
        const int r = (dy == 1) ? 1 : ((dy == 0) ? 2 : 2);
        for (int dx = -r; dx <= r; ++dx) {
            for (int dz = -r; dz <= r; ++dz) {
                if (std::abs(dx) == r && std::abs(dz) == r && (dy == 1 || (hash2i(wx + dx, wz + dz) & 1u) != 0u)) {
                    continue;
                }
                if (dx == 0 && dz == 0 && dy < 0) continue;
                const int ly = top + dy;
                if (w.get_block_state(wx + dx, ly, wz + dz) == 0u) {
                    w.set_block_state(wx + dx, ly, wz + dz, leaf_st);
                }
            }
        }
    }
}

void place_spruce_tree(ChunkWorld& w, int wx, int wy, int wz, int height) {
    for (int y = 0; y < height; ++y) {
        w.set_block_state(wx, wy + y, wz, blk(17, 1));
    }
    for (int dy = 2; dy <= height; ++dy) {
        const int r = (dy == height) ? 0 : ((dy % 2 == 0) ? 2 : 1);
        for (int dx = -r; dx <= r; ++dx) {
            for (int dz = -r; dz <= r; ++dz) {
                if (r == 2 && std::abs(dx) == 2 && std::abs(dz) == 2) continue;
                if (dx == 0 && dz == 0 && dy < height) continue;
                if (w.get_block_state(wx + dx, wy + dy, wz + dz) == 0u) {
                    w.set_block_state(wx + dx, wy + dy, wz + dz, blk(18, 1));
                }
            }
        }
    }
    w.set_block_state(wx, wy + height + 1, wz, blk(18, 1));
}

void build_cottage(ChunkWorld& w, int x0, int y0, int z0) {
    // 11x9 cobblestone foundation + oak plank floor
    for (int x = x0; x <= x0 + 10; ++x) {
        for (int z = z0; z <= z0 + 8; ++z) {
            for (int y = y0 - 4; y <= y0; ++y) {
                const bool edge = (x == x0 || x == x0 + 10 || z == z0 || z == z0 + 8);
                if (y == y0) {
                    const bool moss = ((hash2i(x, z) & 7u) == 0u);
                    w.set_block_state(x, y, z, edge ? (moss ? blk(48) : blk(4)) : blk(5, 0));
                } else {
                    w.set_block_state(x, y, z, blk(4));
                }
            }
            for (int y = y0 + 1; y <= y0 + 9; ++y) {
                w.set_block_state(x, y, z, 0u);
            }
        }
    }

    // Walls (height 4 above foundation)
    for (int y = y0 + 1; y <= y0 + 4; ++y) {
        for (int x = x0; x <= x0 + 10; ++x) {
            for (int z = z0; z <= z0 + 8; ++z) {
                const bool on_x = (x == x0 || x == x0 + 10);
                const bool on_z = (z == z0 || z == z0 + 8);
                if (!on_x && !on_z) continue;
                if (on_x && on_z) {
                    w.set_block_state(x, y, z, blk(17, 0));  // oak log corner pillar
                } else if (y == y0 + 1) {
                    w.set_block_state(x, y, z, ((hash2i(x, z) % 5u) == 0u) ? blk(48) : blk(4));
                } else {
                    w.set_block_state(x, y, z, blk(5, 0));  // oak planks
                }
            }
        }
    }

    // Glass windows (front/back/sides)
    for (int dy : {2, 3}) {
        w.set_block_state(x0 + 2, y0 + dy, z0, blk(20));
        w.set_block_state(x0 + 3, y0 + dy, z0, blk(20));
        w.set_block_state(x0 + 7, y0 + dy, z0, blk(20));
        w.set_block_state(x0 + 8, y0 + dy, z0, blk(20));

        w.set_block_state(x0 + 3, y0 + dy, z0 + 8, blk(20));
        w.set_block_state(x0 + 7, y0 + dy, z0 + 8, blk(20));

        w.set_block_state(x0, y0 + dy, z0 + 3, blk(20));
        w.set_block_state(x0, y0 + dy, z0 + 4, blk(20));
        w.set_block_state(x0, y0 + dy, z0 + 5, blk(20));
        w.set_block_state(x0 + 10, y0 + dy, z0 + 3, blk(20));
        w.set_block_state(x0 + 10, y0 + dy, z0 + 4, blk(20));
        w.set_block_state(x0 + 10, y0 + dy, z0 + 5, blk(20));
    }

    // Open doorway facing -Z (toward overview camera)
    w.set_block_state(x0 + 5, y0 + 1, z0, 0u);
    w.set_block_state(x0 + 5, y0 + 2, z0, 0u);
    w.set_block_state(x0 + 4, y0 + 2, z0 - 1, blk(50, 4));
    w.set_block_state(x0 + 6, y0 + 2, z0 - 1, blk(50, 4));

    // Porch deck & oak fence railings in front (-Z)
    for (int x = x0; x <= x0 + 10; ++x) {
        w.set_block_state(x, y0, z0 - 1, blk(5, 1));
        w.set_block_state(x, y0, z0 - 2, blk(5, 1));
        w.set_block_state(x, y0 - 1, z0 - 1, blk(4));
        w.set_block_state(x, y0 - 1, z0 - 2, blk(4));
        if (x != x0 + 5 && x != x0 + 4 && x != x0 + 6) {
            w.set_block_state(x, y0 + 1, z0 - 2, blk(85));
        }
    }
    w.set_block_state(x0, y0 + 2, z0 - 2, blk(85));
    w.set_block_state(x0, y0 + 3, z0 - 2, blk(50, 5));
    w.set_block_state(x0 + 10, y0 + 2, z0 - 2, blk(85));
    w.set_block_state(x0 + 10, y0 + 3, z0 - 2, blk(50, 5));
    w.set_block_state(x0 + 5, y0, z0 - 3, blk(44, 3));  // cobble step down

    // Pitched dark spruce stair roof (ridge along X axis) with cobblestone gable trim
    for (int step = 0; step <= 4; ++step) {
        const int ry = y0 + 4 + step;
        for (int x = x0 - 1; x <= x0 + 11; ++x) {
            const bool gable_trim = (x == x0 - 1 || x == x0 + 11);
            w.set_block_state(x, ry, z0 - 1 + step, gable_trim ? blk(67, 2) : blk(134, 2));  // cobble trim / dark spruce stairs +Z
            w.set_block_state(x, ry, z0 + 9 - step, gable_trim ? blk(67, 3) : blk(134, 3));  // cobble trim / dark spruce stairs -Z
        }
        // Fill gable walls
        if (step >= 1) {
            for (int z = z0 + step; z <= z0 + 8 - step; ++z) {
                w.set_block_state(x0, ry, z, blk(5, 0));
                w.set_block_state(x0 + 10, ry, z, blk(5, 0));
            }
        }
    }
    for (int x = x0 - 1; x <= x0 + 11; ++x) {
        w.set_block_state(x, y0 + 9, z0 + 4, (x == x0 - 1 || x == x0 + 11) ? blk(44, 3) : blk(126, 1));
    }

    // Window flower boxes beneath front windows
    w.set_block_state(x0 + 2, y0 + 1, z0 - 1, blk(3));
    w.set_block_state(x0 + 2, y0 + 2, z0 - 1, blk(38, 0));  // poppy
    w.set_block_state(x0 + 3, y0 + 1, z0 - 1, blk(3));
    w.set_block_state(x0 + 3, y0 + 2, z0 - 1, blk(37));     // dandelion
    w.set_block_state(x0 + 7, y0 + 1, z0 - 1, blk(3));
    w.set_block_state(x0 + 7, y0 + 2, z0 - 1, blk(38, 1));  // blue orchid
    w.set_block_state(x0 + 8, y0 + 1, z0 - 1, blk(3));
    w.set_block_state(x0 + 8, y0 + 2, z0 - 1, blk(38, 4));  // red tulip

    // Porch doorway already lit warmly by wall torches & fence-post lanterns (no bulky glowstone blocks!)

    // Brick chimney & interior glowing hearth
    for (int y = y0 + 1; y <= y0 + 11; ++y) {
        w.set_block_state(x0 + 9, y, z0 + 6, blk(45));
    }
    w.set_block_state(x0 + 8, y0 + 1, z0 + 6, blk(62));  // lit furnace
    w.set_block_state(x0 + 5, y0 + 1, z0 + 7, blk(58));  // crafting table
    w.set_block_state(x0 + 6, y0 + 1, z0 + 7, blk(47));  // bookshelf
    w.set_block_state(x0 + 7, y0 + 1, z0 + 7, blk(47));
    w.set_block_state(x0 + 5, y0 + 4, z0 + 4, blk(89));  // warm glowstone chandelier

    // Garden cobblestone path leading toward pier
    for (int i = 0; i < 16; ++i) {
        const int px = x0 + 5 + static_cast<int>(std::sin(i * 0.4f) * 2.0f);
        const int pz = z0 - 4 - i;
        w.set_block_state(px, y0, pz, (i & 3) == 0 ? blk(48) : blk(13));
        w.set_block_state(px + 1, y0, pz, (i & 2) == 0 ? blk(4) : blk(13));
    }

    // Small fenced wheat farm beside cottage (with solid foundation down to lakebed)
    for (int fx = x0 + 13; fx <= x0 + 19; ++fx) {
        for (int fz = z0 + 1; fz <= z0 + 7; ++fz) {
            const bool border = (fx == x0 + 13 || fx == x0 + 19 || fz == z0 + 1 || fz == z0 + 7);
            for (int y = y0 - 1; y >= 58; --y) {
                const uint16_t cur = w.get_block_state(fx, y, fz);
                if (cur == 0u || (cur >> 4) == 8 || (cur >> 4) == 9) {
                    w.set_block_state(fx, y, fz, border ? blk(4) : blk(3));
                }
            }
            w.set_block_state(fx, y0, fz, (fx == x0 + 16 && fz == z0 + 4) ? blk(9) : blk(60, 7));
            if (!(fx == x0 + 16 && fz == z0 + 4)) {
                w.set_block_state(fx, y0 + 1, fz, blk(59, 5 + (hash2i(fx, fz) & 2u)));
            }
            if (border) {
                w.set_block_state(fx, y0 + 1, fz, blk(85));
            }
        }
    }
    w.set_block_state(x0 + 13, y0 + 2, z0 + 1, blk(50, 5));
    w.set_block_state(x0 + 19, y0 + 2, z0 + 7, blk(50, 5));
}

void propagate_lighting(ChunkWorld& w, int min_x, int max_x, int min_z, int max_z, int min_y, int max_y) {
    struct Node { int16_t x, y, z; uint8_t l; };
    std::queue<Node> sky_q;
    std::queue<Node> blk_q;

    // 1. Initialize sky light from top down
    for (int x = min_x; x <= max_x; ++x) {
        for (int z = min_z; z <= max_z; ++z) {
            uint8_t sky = 15;
            for (int y = max_y; y >= min_y; --y) {
                const uint16_t st = w.get_block_state(x, y, z);
                const uint8_t att = light_atten(st);
                if (att >= 15) {
                    sky = 0;
                    w.set_sky_light(x, y, z, 0);
                } else {
                    sky = (sky > att) ? static_cast<uint8_t>(sky - att) : 0;
                    w.set_sky_light(x, y, z, sky);
                    if (sky > 1 && att < 15) {
                        sky_q.push({static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<int16_t>(z), sky});
                    }
                }
                const uint8_t em = light_emission(st);
                if (em > 0) {
                    w.set_block_light(x, y, z, em);
                    blk_q.push({static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<int16_t>(z), em});
                }
            }
        }
    }

    static constexpr int kDx[6] = {1, -1, 0, 0, 0, 0};
    static constexpr int kDy[6] = {0, 0, 1, -1, 0, 0};
    static constexpr int kDz[6] = {0, 0, 0, 0, 1, -1};

    // 2. Flood-fill sky light into caves/under canopies
    while (!sky_q.empty()) {
        const Node n = sky_q.front();
        sky_q.pop();
        if (n.l <= 1) continue;
        for (int d = 0; d < 6; ++d) {
            const int nx = n.x + kDx[d];
            const int ny = n.y + kDy[d];
            const int nz = n.z + kDz[d];
            if (nx < min_x || nx > max_x || nz < min_z || nz > max_z || ny < min_y || ny > max_y) continue;
            const uint8_t att = light_atten(w.get_block_state(nx, ny, nz));
            if (att >= 15) continue;
            const int drop = 1 + static_cast<int>(att);
            const int nl = static_cast<int>(n.l) - drop;
            if (nl > static_cast<int>(w.get_sky_light(nx, ny, nz))) {
                w.set_sky_light(nx, ny, nz, static_cast<uint8_t>(nl));
                sky_q.push({static_cast<int16_t>(nx), static_cast<int16_t>(ny), static_cast<int16_t>(nz), static_cast<uint8_t>(nl)});
            }
        }
    }

    // 3. Flood-fill block light from torches/lava/glowstone/furnaces/ores
    while (!blk_q.empty()) {
        const Node n = blk_q.front();
        blk_q.pop();
        if (n.l <= 1) continue;
        for (int d = 0; d < 6; ++d) {
            const int nx = n.x + kDx[d];
            const int ny = n.y + kDy[d];
            const int nz = n.z + kDz[d];
            if (nx < min_x || nx > max_x || nz < min_z || nz > max_z || ny < min_y || ny > max_y) continue;
            const uint8_t att = light_atten(w.get_block_state(nx, ny, nz));
            if (att >= 15) continue;
            const int nl = static_cast<int>(n.l) - 1 - static_cast<int>(att);
            if (nl > static_cast<int>(w.get_block_light(nx, ny, nz))) {
                w.set_block_light(nx, ny, nz, static_cast<uint8_t>(nl));
                blk_q.push({static_cast<int16_t>(nx), static_cast<int16_t>(ny), static_cast<int16_t>(nz), static_cast<uint8_t>(nl)});
            }
        }
    }
}

}  // namespace

void build_scenic_showcase_world(ChunkWorld& world) {
    world.clear();
    constexpr int kMinC = -6;
    constexpr int kMaxC = 5;  // 12x12 = 144 chunks (~192x192 blocks, gorgeous horizon + fast rebuild!)
    const int min_x = kMinC * 16;
    const int max_x = (kMaxC + 1) * 16 - 1;
    const int min_z = kMinC * 16;
    const int max_z = (kMaxC + 1) * 16 - 1;

    // Pre-allocate chunks
    for (int cx = kMinC; cx <= kMaxC; ++cx) {
        for (int cz = kMinC; cz <= kMaxC; ++cz) {
            world.ensure_chunk(cx, cz);
        }
    }

    constexpr int kWaterY = 62;

    // 1. Base terrain, cliffside, river & biomes
    for (int wx = min_x; wx <= max_x; ++wx) {
        for (int wz = min_z; wz <= max_z; ++wz) {
            const float fx = static_cast<float>(wx);
            const float fz = static_cast<float>(wz);

            // Biome assignment
            uint8_t biome = 1;  // Plains
            if (wx > 22 && wz > 12) biome = 5;        // Taiga
            else if (wx < -10 && wz < -18) biome = 27; // Birch Forest
            else if (wz > 20) biome = 4;               // Forest

            float h = 65.0f + smooth_noise(fx, fz);

            // Flatten cozy village courtyard around (-2, -4)
            const float vd = std::hypot(fx - 1.0f, fz + 2.0f);
            if (vd < 22.0f) {
                const float t = std::clamp((vd - 10.0f) / 12.0f, 0.0f, 1.0f);
                const float st = t * t * (3.0f - 2.0f * t);
                h = 64.0f * (1.0f - st) + h * st;
            }

            // Dramatic rocky cliff in (-X, +Z) quadrant for waterfall & cave!
            if (wx < -6 && wz > 4) {
                const float cx_t = std::clamp((-fx - 6.0f) / 14.0f, 0.0f, 1.0f);
                const float cz_t = std::clamp((fz - 4.0f) / 14.0f, 0.0f, 1.0f);
                const float cliff = cx_t * cz_t;
                h += cliff * cliff * (19.0f + std::sin(fx * 0.17f + fz * 0.13f) * 3.0f);
            }

            // Winding river + clear lake basin on +X/+Z side
            const float river_center_x = 18.0f + std::sin(fz * 0.065f) * 9.0f;
            const float rd = std::fabs(fx - river_center_x);
            const float lake_d = std::hypot(fx - 20.0f, fz - 14.0f);
            const float water_dist = std::min(rd, lake_d * 0.72f);
            if (water_dist < 8.5f) {
                const float wt = water_dist / 8.5f;
                const float carve = (1.0f - wt * wt) * 7.8f;
                h = std::min(h, 64.2f - carve);
                if (water_dist < 5.5f) {
                    h = std::min(h, 59.5f);  // smooth deep sandy basin (no awkward 1-block steps)
                    biome = 7;  // River
                }
            }

            const int top_y = std::clamp(static_cast<int>(std::floor(h)), 55, 92);
            world.set_biome(wx, wz, biome);

            for (int y = 48; y <= top_y; ++y) {
                uint16_t st = blk(1);  // stone
                if (y == 48) {
                    st = blk(7);       // bedrock
                } else if (y == top_y) {
                    const float bank_n = std::sin(fx * 0.22f + fz * 0.17f);
                    if (top_y <= kWaterY + 1) {
                        st = (bank_n > 0.72f) ? blk(13) : blk(12);  // coherent gravel/sand banks
                    } else if (top_y >= 84) {
                        st = blk(80);  // crisp snow-dusted mountain peaks
                    } else if (top_y >= 73) {
                        // Critic fix: coherent warped horizontal geological strata (NO polka-dot speckles!)
                        const float warp = std::sin(fx * 0.085f + fz * 0.072f) * 2.1f;
                        const int band = static_cast<int>(std::floor((static_cast<float>(y) + warp) / 3.0f)) & 3;
                        st = (band == 0 || band == 3) ? blk(1, 5) : blk(1, 0);
                    } else {
                        st = (biome == 5 && bank_n > 0.45f) ? blk(3, 2) : blk(2);  // podzol / grass
                    }
                } else if (y >= top_y - 3) {
                    if (top_y <= kWaterY + 1) st = blk(12);
                    else if (top_y >= 73) st = blk(1);
                    else if (top_y >= 67) {
                        const int band = (y + static_cast<int>(std::sin(fx * 0.14f - fz * 0.11f) * 1.4f)) & 3;
                        st = (y == top_y - 1) ? blk(3) : ((band == 0) ? blk(48) : ((band == 2) ? blk(1, 5) : blk(1)));
                    } else st = blk(3);
                } else if (y >= 50 && y <= 82 && top_y >= 72) {
                    // Coherent geological cliff strata instead of speckled granite/diorite/coal dots
                    const float warp = std::sin(fx * 0.09f - fz * 0.06f) * 2.0f;
                    const int band = static_cast<int>(std::floor((static_cast<float>(y) + warp) / 3.0f)) & 3;
                    if (band == 1) st = blk(1, 5);       // smooth andesite band
                    else if (band == 3) st = blk(1, 1);  // warm granite stratum band
                    else st = blk(1, 0);                 // solid clean stone
                }
                world.set_block_state(wx, y, wz, st);
            }

            if (top_y < kWaterY) {
                for (int y = top_y + 1; y <= kWaterY; ++y) {
                    world.set_block_state(wx, y, wz, blk(9));  // still water
                }
            }
        }
    }

    // 2. Village Cottage & Wheat Farm
    build_cottage(world, -9, 64, -7);

    // 3. Wooden Lake Dock / Pier with lantern posts
    for (int x = 10; x <= 20; ++x) {
        for (int z = 8; z <= 10; ++z) {
            world.set_block_state(x, 63, z, blk(5, 1));
            if (x % 4 == 0 && (z == 8 || z == 10)) {
                for (int y = 57; y <= 63; ++y) world.set_block_state(x, y, z, blk(17, 1));
            }
        }
    }
    world.set_block_state(20, 64, 8, blk(85));
    world.set_block_state(20, 65, 8, blk(85));
    world.set_block_state(20, 66, 8, blk(89));  // pier glowstone lamp
    world.set_block_state(20, 64, 10, blk(85));
    world.set_block_state(20, 65, 10, blk(50, 5));

    // 4. Dramatic Waterfall tucked cleanly into a solid grounded cliff backing (continuous vertical drop!)
    for (int x = -18; x <= -12; ++x) {
        for (int z = 13; z <= 17; ++z) {
            for (int y = 60; y <= 75; ++y) {
                world.set_block_state(x, y, z, blk(1));
            }
        }
    }
    for (int x = -18; x <= -12; ++x) {
        world.set_block_state(x, 76, 13, blk(1));
        world.set_block_state(x, 76, 17, blk(1));
    }
    for (int x = -17; x <= -12; ++x) {
        for (int z = 14; z <= 16; ++z) {
            world.set_block_state(x, 76, z, blk(9));
        }
    }
    for (int y = 62; y <= 76; ++y) {
        for (int z = 14; z <= 16; ++z) {
            world.set_block_state(-11, y, z, blk(8));
        }
    }
    // Clear pocket directly in front of the continuous vertical cascade so it plunges cleanly into the pool
    for (int y = 63; y <= 75; ++y) {
        for (int z = 14; z <= 16; ++z) {
            world.set_block_state(-10, y, z, 0u);
        }
    }
    // Layered mossy cobble & stone boulders framing the waterfall flanks
    world.set_block_state(-11, 63, 12, blk(48));
    world.set_block_state(-10, 63, 12, blk(4));
    world.set_block_state(-11, 64, 12, blk(1, 5));
    world.set_block_state(-11, 63, 18, blk(48));
    world.set_block_state(-10, 63, 18, blk(4));
    world.set_block_state(-11, 64, 18, blk(48));
    world.set_block_state(-12, 65, 18, blk(1, 5));
    // Organic elliptical splash plunge pool feeding smoothly into the river (zero trench or isolated dirt pillar!)
    for (int x = -11; x <= 14; ++x) {
        for (int z = 10; z <= 21; ++z) {
            const float ex = (static_cast<float>(x) - 0.5f) / 13.0f;
            const float ez = (static_cast<float>(z) - 15.5f) / 5.4f;
            const float ed = ex * ex + ez * ez;
            if (ed <= 1.0f || (x >= -9 && x <= -3 && z >= 13 && z <= 17)) {
                world.set_block_state(x, 62, z, blk(9));
                world.set_block_state(x, 61, z, blk(9));
                world.set_block_state(x, 60, z, (ed < 0.45f) ? blk(13) : blk(12));
                for (int y = 63; y <= 72; ++y) {
                    if (x >= -9) world.set_block_state(x, y, z, 0u);
                }
            }
        }
    }
    // Natural stone boulders along waterfall bank
    world.set_block_state(-10, 63, 12, blk(48));
    world.set_block_state(-9, 63, 12, blk(4));
    world.set_block_state(-10, 63, 18, blk(48));
    world.set_block_state(-10, 64, 18, blk(1, 5));

    // 5. Recessed Cliff Cave with Exposed Ores, Torches & Lava Pool!
    for (int x = -28; x <= -11; ++x) {
        for (int z = 20; z <= 32; ++z) {
            const float dx = static_cast<float>(x + 19);
            const float dz = static_cast<float>(z - 26);
            for (int y = 63; y <= 72; ++y) {
                const float dy = static_cast<float>(y - 66);
                const float ell = (dx * dx) / 81.0f + (dz * dz) / 36.0f + (dy * dy) / 22.0f;
                if (ell < 1.0f || (x >= -15 && z >= 23 && z <= 29 && y >= 64 && y <= 69)) {
                    world.set_block_state(x, y, z, 0u);
                } else if (ell < 1.35f) {
                    const uint32_t h = hash2i(x * 7 + y, z * 11 - y) % 19u;
                    uint16_t ore = blk(1);
                    if (h == 0) ore = blk(56);       // diamond ore!
                    else if (h == 1) ore = blk(14);  // gold ore
                    else if (h == 2) ore = blk(15);  // iron ore
                    else if (h == 3) ore = blk(74);  // glowing redstone ore!
                    else if (h == 4) ore = blk(21);  // lapis ore
                    else if (h == 5) ore = blk(16);  // coal ore
                    else if (h == 6) ore = blk(129); // emerald ore
                    else if (h == 7) ore = blk(4);
                    world.set_block_state(x, y, z, ore);
                }
            }
        }
    }
    // Cave lava pool & warm wall torches
    for (int x = -25; x <= -19; ++x) {
        for (int z = 24; z <= 28; ++z) {
            world.set_block_state(x, 63, z, blk(11));  // lava
            world.set_block_state(x, 62, z, blk(49));  // obsidian rim
        }
    }
    // Clear cave entrance threshold so mine rails sit visibly leading straight into the glowing lava pool
    for (int cx = -15; cx <= -10; ++cx) {
        for (int cz = 23; cz <= 28; ++cz) {
            world.set_block_state(cx, 63, cz, blk(1));
            for (int cy = 64; cy <= 69; ++cy) {
                world.set_block_state(cx, cy, cz, 0u);
            }
        }
    }
    // Mine entrance rails leading out of the cave & wooden service ladder flush against inner cavern wall
    for (int rx = -20; rx <= -10; ++rx) {
        world.set_block_state(rx, 63, 25, blk(4));
        world.set_block_state(rx, 64, 25, (rx % 4 == 0) ? blk(27, 1) : blk(66, 1));
    }
    for (int ly = 64; ly <= 69; ++ly) {
        world.set_block_state(-14, ly, 21, blk(1));
        world.set_block_state(-14, ly, 22, blk(65, 3));  // flush against z=21 wall, facing +Z into cavern
    }
    world.set_block_state(-13, 66, 22, blk(50, 5));
    world.set_block_state(-13, 66, 30, blk(50, 5));
    world.set_block_state(-18, 66, 21, blk(50, 5));
    world.set_block_state(-18, 66, 31, blk(50, 5));
    world.set_block_state(-24, 67, 26, blk(89));  // glowstone vein

    // 6. Trees, Tall Grass, Flowers, Sugar Cane, Lily Pads
    for (int wx = min_x + 4; wx <= max_x - 4; ++wx) {
        for (int wz = min_z + 4; wz <= max_z - 4; ++wz) {
            // Keep village courtyard, cottage, dock, waterfall & cave entrance clear
            if (wx >= -14 && wx <= 14 && wz >= -12 && wz <= 14) continue;
            if (wx >= -18 && wx <= 10 && wz >= 12 && wz <= 30) continue;

            int top_y = 95;
            while (top_y > 50 && world.get_block_state(wx, top_y, wz) == 0u) --top_y;
            const uint16_t surf = world.get_block_state(wx, top_y, wz);
            const uint32_t h = hash2i(wx, wz);

            if (surf == blk(9) && top_y == kWaterY && (h % 47u) == 0u) {
                world.set_block_state(wx, kWaterY + 1, wz, blk(111));  // lily pad
                continue;
            }
            if (surf == blk(12) && top_y == kWaterY + 1 && (h % 23u) == 0u) {
                for (int sc = 1; sc <= 2 + static_cast<int>(h & 1u); ++sc) {
                    world.set_block_state(wx, top_y + sc, wz, blk(83));  // sugar cane
                }
                continue;
            }
            if (surf != blk(2) && surf != blk(3, 2)) continue;

            const uint8_t bio = world.get_biome(wx, wz);
            const bool sparse_ok = ((wx & 3) == 0 && (wz & 3) == 0 && (h % 5u) == 0u);
            if (sparse_ok && top_y > kWaterY + 1 && top_y < 76) {
                if (bio == 5) {
                    place_spruce_tree(world, wx, top_y + 1, wz, 6 + static_cast<int>(h & 3u));
                } else if (bio == 27) {
                    place_oak_tree(world, wx, top_y + 1, wz, 5 + static_cast<int>(h & 1u), true);
                } else {
                    place_oak_tree(world, wx, top_y + 1, wz, 5 + static_cast<int>(h & 1u), (h & 4u) != 0u);
                }
                continue;
            }

            // Lush ground cover
            const uint32_t fh = hash2i(wx + 97, wz - 53) % 100u;
            if (fh < 32u) {
                world.set_block_state(wx, top_y + 1, wz, (bio == 5 && (fh & 1u)) ? blk(31, 2) : blk(31, 1));
            } else if (fh < 36u) {
                world.set_block_state(wx, top_y + 1, wz, blk(37));  // dandelion
            } else if (fh < 40u) {
                world.set_block_state(wx, top_y + 1, wz, blk(38, 1 + static_cast<int>(fh % 8u)));
            }
        }
    }

    // Courtyard flowers & bushes for cozy detail
    for (int i = 0; i < 40; ++i) {
        const uint32_t h = hash2i(i * 19, -i * 23);
        const int fx = -16 + static_cast<int>(h % 32u);
        const int fz = -18 + static_cast<int>((h >> 8u) % 24u);
        if (fx >= -10 && fx <= 10 && fz >= -16 && fz <= 2) continue;
        if (world.get_block_state(fx, 64, fz) == blk(2) && world.get_block_state(fx, 65, fz) == 0u) {
            world.set_block_state(fx, 65, fz, (i % 4 == 0) ? blk(38, 1 + (i % 8)) : ((i % 4 == 1) ? blk(37) : blk(31, 1)));
        }
    }

    // Phase 4 Non-Full Block & Animation Showcase Gallery (sunlit courtyard apron z=-11..-9)
    for (int gx = -9; gx <= 4; ++gx) {
        for (int gz = -15; gz <= -9; ++gz) {
            world.set_block_state(gx, 64, gz, blk(2));
            for (int gy = 65; gy <= 69; ++gy) world.set_block_state(gx, gy, gz, 0u);
        }
    }
    // Front row (z=-11): animated fire, chests, anvil, cauldron, brewing stand, beacon, enchanting table, pot, sign
    world.set_block_state(-8, 64, -11, blk(87));    world.set_block_state(-8, 65, -11, blk(51, 0));   // netherrack + fire
    world.set_block_state(-6, 65, -11, blk(54, 2));                                                      // chest facing -Z
    world.set_block_state(-5, 65, -11, blk(130, 2));                                                     // ender chest
    world.set_block_state(-4, 65, -11, blk(146, 2));                                                     // trapped chest
    world.set_block_state(-3, 65, -11, blk(145, 0));                                                     // anvil
    world.set_block_state(-2, 65, -11, blk(118, 3));                                                     // cauldron (full water)
    world.set_block_state(-1, 65, -11, blk(117, 7));                                                     // brewing stand
    world.set_block_state(0,  64, -11, blk(57));    world.set_block_state(0,  65, -11, blk(138, 0));  // beacon on diamond
    world.set_block_state(1,  65, -11, blk(116, 0));                                                     // enchanting table
    world.set_block_state(2,  65, -11, blk(140, 1));                                                     // flower pot
    world.set_block_state(3,  65, -11, blk(63, 8));                                                      // standing sign facing -Z
    // Back row (z=-9): end portal frame+eye, skull, piston head, spawner, soul sand, dragon egg, jungle log+cocoa, farmland+wheat, slab, stair
    world.set_block_state(-8, 65, -9, blk(120, 4));                                                      // end portal frame w/ eye
    world.set_block_state(-7, 65, -9, blk(144, 1));                                                      // floor skeleton skull
    world.set_block_state(-6, 65, -9, blk(34, 2));                                                       // piston head
    world.set_block_state(-5, 65, -9, blk(52, 0));                                                       // mob spawner
    world.set_block_state(-4, 65, -9, blk(88, 0));                                                       // soul sand
    world.set_block_state(-3, 65, -9, blk(122, 0));                                                      // dragon egg
    world.set_block_state(-2, 65, -9, blk(17, 3));  world.set_block_state(-2, 66, -9, blk(17, 3));
    world.set_block_state(-2, 65, -10, blk(127, 8));                                                     // cocoa pod (stage 2)
    world.set_block_state(-1, 64, -9, blk(60, 7));  world.set_block_state(-1, 65, -9, blk(59, 7));    // wet farmland + wheat
    world.set_block_state(0,  65, -9, blk(44, 0));                                                       // stone slab
    world.set_block_state(1,  65, -9, blk(53, 2));                                                       // oak stair
    world.set_block_state(2,  65, -9, blk(31, 1));                                                       // tall grass (wind bleed check!)
    world.set_block_state(3,  65, -9, blk(50, 5));                                                       // floor torch

    // 7. Full BFS Sky Light + Block Light Propagation across the scenic core
    propagate_lighting(world, min_x, max_x, min_z, max_z, 48, 96);
}

CameraPreset get_showcase_preset(const std::string& name) {
    if (name == "gallery") {
        // Low crisp courtyard framing of all Phase 4 non-full blocks, animated fire, chests & grass wind check
        return {{-2.2f, 67.2f, -15.8f}, 0.0f, 16.0f, {-2.2f, 65.5f, -10.5f}, 6.0f, 2.5f};
    }
    if (name == "village") {
        // Close-up of cottage, porch, wheat farm, grass, flowers, roof stairs & waterfall behind
        return {{10.5f, 68.5f, -18.5f}, 42.0f, 7.0f, {-3.0f, 67.5f, -3.0f}, 18.0f, 8.0f};
    }
    if (name == "cave") {
        // Looking directly into moody ore-lined cavern mouth: glowing ores, rails, ladder, torches & lava pool
        return {{-11.5f, 66.5f, 25.5f}, 94.0f, 6.0f, {-20.5f, 65.5f, 26.0f}, 10.0f, 3.0f};
    }
    if (name == "water") {
        // Across the lake looking toward the waterfall, pier, lily pads & cottage
        return {{24.0f, 66.8f, 20.0f}, 118.0f, 8.0f, {0.0f, 67.0f, 6.0f}, 24.0f, 9.0f};
    }
    if (name == "poses") return {{0.0f, 122.6f, -12.4f}, 0.0f, 0.0f, {0.0f, 122.6f, 0.0f}, 12.4f, 0.0f};
    if (name == "combat") {
        // Closer courtyard hero shot showcasing skinned players, armor, swinging swords & 4 mob types
        return {{6.2f, 67.3f, -20.5f}, 24.0f, 5.5f, {0.2f, 66.2f, -12.5f}, 11.5f, 4.2f};
    }
    // Default "overview": sweeping golden-angle shot capturing cottage, farm, trees, river, pier, waterfall & cliff
    return {{26.5f, 77.5f, -27.5f}, 44.0f, 16.5f, {-1.0f, 67.0f, 2.0f}, 32.0f, 15.0f};
}

void populate_combat_stress_entities(EntityManager& em, float time_sec) {
    em.clear();
    static constexpr uint8_t kMobTypes[4] = {54, 51, 50, 120};  // Zombie, Skeleton, Creeper, Villager
    static constexpr int16_t kHelms[4] = {310, 306, 314, -1};  // Diamond, Iron, Gold, None (show hair/face!)
    static constexpr int16_t kChests[4] = {311, 307, 315, -1};
    static constexpr int16_t kLegs[4] = {312, 308, 316, -1};
    static constexpr int16_t kBoots[4] = {313, 309, 317, -1};

    // 24 varied animated fighters: 16 diverse Faithful players + 8 Zombie/Skeleton/Creeper/Villager mobs
    // Widely spaced two-ring courtyard arc (zero villager/player overlap!) with 2 torch-bearing knights showing dynamic lights.
    for (int i = 0; i < 24; ++i) {
        const bool is_mob = (i >= 16);
        const float ring = is_mob ? 6.9f : ((i % 2 == 0) ? 2.8f : 4.9f);
        const float base_ang = is_mob
            ? (static_cast<float>(i - 16) * (6.2831853f / 8.0f) + 0.39f)
            : (static_cast<float>(i) * (6.2831853f / 16.0f));
        const float ang = base_ang + time_sec * (is_mob ? 0.14f : 0.22f);
        const float x = 0.2f + std::cos(ang) * ring;
        const float z = -13.0f + std::sin(ang) * ring;
        const float bob = std::fabs(std::sin(time_sec * 3.8f + i * 0.9f)) * (is_mob ? 0.08f : 0.22f);
        const float y = 65.0f + bob;

        Entity e{};
        e.id = 1000 + i;
        e.kind = is_mob ? Entity::Kind::MOB : Entity::Kind::PLAYER;
        e.mob_type = is_mob ? kMobTypes[i & 3] : 0;
        e.half_width = 0.3f;
        e.height = (e.mob_type == 50) ? 1.7f : 1.8f;
        e.pos_x = e.prev_x = e.target_x = x;
        e.pos_y = e.prev_y = e.target_y = y;
        e.pos_z = e.prev_z = e.target_z = z;

        // Orient hero foreground fighters at dynamic 3/4 angles so billowing 3D capes & armor silhouettes shine!
        const float look_dx = 6.2f - x;
        const float look_dz = -20.5f - z;
        const float face_cam_yaw = std::atan2(look_dx, look_dz) * 57.29578f;
        const float fight_yaw = (-ang * 57.29578f) + 90.0f;
        float yaw = (i < 8) ? face_cam_yaw : (is_mob ? face_cam_yaw : fight_yaw);
        if (!is_mob && (i == 0 || i == 3 || i == 6)) yaw = face_cam_yaw + ((i == 3) ? -125.0f : 122.0f);
        e.yaw = e.prev_yaw = yaw;
        e.head_yaw = e.prev_head_yaw = (!is_mob && (i == 0 || i == 3 || i == 6)) ? (yaw + 30.0f) : face_cam_yaw;
        e.pitch = std::sin(time_sec * 1.4f + i) * 6.0f;
        e.limb_swing = time_sec * (is_mob ? 4.2f : 6.4f) + static_cast<float>(i) * 1.15f;
        e.limb_swing_amount = is_mob ? 0.52f : 0.78f;
        e.prev_limb_swing_amount = e.limb_swing_amount;
        e.swing_ticks = (!is_mob && (i % 3 == 0)) ? ((static_cast<int>(time_sec * 10.0f) + i) % 7) : 0;
        e.hurt_ticks = (i == 5 || i == 17) ? ((static_cast<int>(time_sec * 6.0f) % 8 == 0) ? 6 : 0) : 0;

        if (!is_mob) {
            const int tier = i & 3;
            // 2 torch-bearing knights (i==2 and i==10) showcase real-time dynamic handheld point lights!
            if (i == 2 || i == 10) {
                e.equipment_id[0] = 50;
            } else {
                e.equipment_id[0] = (i % 5 == 0) ? 261 : ((tier == 1) ? 267 : ((tier == 2) ? 283 : 276));
            }
            if (i % 2 == 1 || i == 2 || i == 10) {
                e.equipment_id[1] = kBoots[tier];
                e.equipment_id[2] = kLegs[tier];
                e.equipment_id[3] = kChests[tier];
                e.equipment_id[4] = (i % 4 == 1) ? -1 : kHelms[tier];
            }
        }
        em.entities[e.id] = e;
    }
}

void populate_pose_sheet(EntityManager& em) {
    em.clear();
    int next = 2000;
    auto put = [&](Entity::Kind kind, int col, int row, float yaw) -> Entity& {
        Entity& e = em.entities[next];
        e.id = next++;
        e.kind = kind;
        e.pos_x = e.prev_x = e.target_x = 9.0 - 1.8 * col;  // left to right on screen
        e.pos_y = e.prev_y = e.target_y = 126.6 - 2.5 * row;
        e.pos_z = e.prev_z = e.target_z = 0.0;
        e.yaw = e.prev_yaw = e.head_yaw = e.prev_head_yaw = yaw;
        e.body_yaw = e.prev_body_yaw = yaw;
        e.body_yaw_init = e.on_ground = true;
        e.age_ticks = 40;
        e.height = 1.8f;
        return e;
    };
    constexpr float kCycle = 6.2831853f / 0.6662f;
    // Rows 0..2: walking, sprinting and sneaking from the side, eight phases, then standing and the front view
    for (int row = 0; row < 3; ++row) {
        for (int c = 0; c < 11; ++c) {
            Entity& e = put(Entity::Kind::PLAYER, c, row, c == 10 ? 180.0f : 90.0f);
            const bool moving = c < 8 || c == 10;
            e.limb_swing = static_cast<float>(c % 8) * kCycle / 8.0f;
            e.limb_swing_amount = e.prev_limb_swing_amount = moving ? (row == 0 ? 0.86f : row == 1 ? 1.0f : 0.26f) : 0.0f;
            e.anim_sprint = e.prev_anim_sprint = (row == 1 && moving) ? 1.0f : 0.0f;
            e.anim_sneak = e.prev_anim_sneak = row == 2 ? 1.0f : 0.0f;
            if (c == 9) e.head_yaw = e.prev_head_yaw = 130.0f;
        }
    }
    // Row 3: held items and actions
    constexpr int16_t kHeld[11] = {276, 276, 276, 261, 261, 322, 278, 1, 2, 373, 346};
    for (int c = 0; c < 11; ++c) {
        Entity& e = put(Entity::Kind::PLAYER, c, 3, 145.0f);
        e.equipment_id[0] = kHeld[c];
        if (c == 1) e.swing_progress = e.prev_swing_progress = 0.35f;
        e.using_item = c == 2 || c == 4 || c == 5;
        if (c >= 6) {
            const int16_t first = static_cast<int16_t>(298 + (c - 6) * 4);
            for (int16_t s = 0; s < 4; ++s) e.equipment_id[4 - s] = static_cast<int16_t>(first + s);
        }
        if (c == 3) e.equipment_enchant_mask = 1u;
        if (c == 9) e.hurt_ticks = 9;
    }
    // Row 4: mobs and objects
    constexpr uint8_t kMobs[9] = {54, 51, 50, 120, 90, 91, 92, 95, 93};
    for (int c = 0; c < 9; ++c) {
        Entity& e = put(Entity::Kind::MOB, c, 4, 135.0f);
        e.mob_type = kMobs[c];
        if (e.mob_type == 51) e.equipment_id[0] = 261;
        e.limb_swing = 1.5f;
        e.limb_swing_amount = e.prev_limb_swing_amount = 0.5f;
    }
    Entity& stand = put(Entity::Kind::ARMOR_STAND, 9, 4, 160.0f);
    stand.height = 1.975f;
    stand.stand_arms = true;
    stand.equipment_id[0] = 267;
    stand.equipment_id[3] = 307;
    Entity& tnt = put(Entity::Kind::OTHER, 10, 4, 0.0f);
    tnt.mob_type = 50;
    tnt.height = 0.98f;
    tnt.pickable = true;
}

}  // namespace ss
