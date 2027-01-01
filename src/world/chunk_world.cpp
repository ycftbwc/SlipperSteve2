#include "world/chunk_world.hpp"

#include "core/clock.hpp"

#include "net/byte_buf.hpp"
#include "net/protocol47.hpp"

#include <algorithm>
#include <cstring>

namespace ss {

bool ChunkColumn16::set_state(int lx, int wy, int lz, uint16_t state) {
    if (wy < 0 || wy >= 256) return false;
    const int sy = wy >> 4;
    if (!sections[sy]) {
        if (state == 0u) return false;
        sections[sy] = std::make_unique<uint16_t[]>(4096);
        non_air_count[sy] = 0u;
    }
    uint16_t& cell = sections[sy][idx(lx, wy & 15, lz)];
    const uint16_t old = cell;
    if (old == state) return false;
    cell = state;
    if (old == 0u && state != 0u) {
        ++non_air_count[sy];
    } else if (old != 0u && state == 0u && non_air_count[sy] > 0u) {
        --non_air_count[sy];
        if (non_air_count[sy] == 0u) {
            sections[sy].reset();
            const uint16_t bit = static_cast<uint16_t>(1u << sy);
            dirty_mask &= static_cast<uint16_t>(~bit);
            priority_dirty_mask &= static_cast<uint16_t>(~bit);
            return true;
        }
    }
    dirty_mask |= static_cast<uint16_t>(1u << sy);
    return false;
}

void ChunkWorld::clear() {
    chunks_.clear();
    invalidate_chunk_cache();
    unloaded_sections_.clear();
    air_sections_.clear();
    dirty_candidates_.clear();
    ++generation_;
    ++edit_version_;
}

const ChunkColumn16* ChunkWorld::find_chunk(int32_t cx, int32_t cz) const {
    const uint32_t slot = (static_cast<uint32_t>(cx) * 3u ^ static_cast<uint32_t>(cz)) & 3u;
    const ChunkCacheSlot& c = chunk_cache_[slot];
    if (c.valid && c.cx == cx && c.cz == cz) {
        return c.ptr;
    }
    auto it = chunks_.find({cx, cz});
    if (it != chunks_.end()) {
        chunk_cache_[slot] = {cx, cz, &it->second, true};
        return &it->second;
    }
    return nullptr;
}

ChunkColumn16& ChunkWorld::get_or_create(int32_t cx, int32_t cz) {
    ChunkCoord key{cx, cz};
    auto [it, inserted] = chunks_.emplace(key, ChunkColumn16{});
    if (inserted) {
        it->second.cx = cx;
        it->second.cz = cz;
        it->second.loaded_ns = now_ns();
    }
    return it->second;
}

void ChunkWorld::unload_chunk(int32_t cx, int32_t cz) {
    auto it = chunks_.find({cx, cz});
    if (it == chunks_.end()) return;
    invalidate_chunk_cache();
    for (int sy = 0; sy < 16; ++sy) {
        if (it->second.sections[sy]) {
            unloaded_sections_.push_back({cx, sy, cz});
        }
    }
    chunks_.erase(it);
    ++edit_version_;
}

void ChunkWorld::mark_all_dirty() {
    ++edit_version_;
    for (auto& [pos, col] : chunks_) {
        for (int sy = 0; sy < 16; ++sy) {
            if (col.sections[sy]) col.dirty_mask |= static_cast<uint16_t>(1u << sy);
        }
    }
}

void ChunkWorld::mark_dirty_with_neighbors(int32_t cx, int32_t sy, int32_t cz) {
    if (auto it = chunks_.find({cx, cz}); it != chunks_.end()) {
        it->second.dirty_mask |= static_cast<uint16_t>(1u << sy);
    }
    if (sy > 0) {
        if (auto it = chunks_.find({cx, cz}); it != chunks_.end() && it->second.sections[sy - 1]) {
            it->second.dirty_mask |= static_cast<uint16_t>(1u << (sy - 1));
        }
    }
    if (sy < 15) {
        if (auto it = chunks_.find({cx, cz}); it != chunks_.end() && it->second.sections[sy + 1]) {
            it->second.dirty_mask |= static_cast<uint16_t>(1u << (sy + 1));
        }
    }
    const int dx[4] = {1, -1, 0, 0};
    const int dz[4] = {0, 0, 1, -1};
    for (int d = 0; d < 4; ++d) {
        if (auto it = chunks_.find({cx + dx[d], cz + dz[d]});
            it != chunks_.end() && it->second.sections[sy]) {
            it->second.dirty_mask |= static_cast<uint16_t>(1u << sy);
        }
    }
}

void ChunkWorld::mark_block_dirty(int wx, int wy, int wz) {
    if (wy < 0 || wy >= 256) return;
    const int32_t cx = wx >> 4;
    const int32_t cz = wz >> 4;
    const int32_t sy = wy >> 4;
    const int lx = wx & 15;
    const int ly = wy & 15;
    const int lz = wz & 15;

    if (auto it = chunks_.find({cx, cz}); it != chunks_.end()) {
        it->second.dirty_mask |= static_cast<uint16_t>(1u << sy);
        if (ly == 0 && sy > 0 && it->second.sections[sy - 1]) {
            it->second.dirty_mask |= static_cast<uint16_t>(1u << (sy - 1));
        }
        if (ly == 15 && sy < 15 && it->second.sections[sy + 1]) {
            it->second.dirty_mask |= static_cast<uint16_t>(1u << (sy + 1));
        }
    }
    if (lx == 0) {
        if (auto it = chunks_.find({cx - 1, cz}); it != chunks_.end() && it->second.sections[sy]) {
            it->second.dirty_mask |= static_cast<uint16_t>(1u << sy);
        }
    } else if (lx == 15) {
        if (auto it = chunks_.find({cx + 1, cz}); it != chunks_.end() && it->second.sections[sy]) {
            it->second.dirty_mask |= static_cast<uint16_t>(1u << sy);
        }
    }
    if (lz == 0) {
        if (auto it = chunks_.find({cx, cz - 1}); it != chunks_.end() && it->second.sections[sy]) {
            it->second.dirty_mask |= static_cast<uint16_t>(1u << sy);
        }
    } else if (lz == 15) {
        if (auto it = chunks_.find({cx, cz + 1}); it != chunks_.end() && it->second.sections[sy]) {
            it->second.dirty_mask |= static_cast<uint16_t>(1u << sy);
        }
    }
}

uint16_t ChunkWorld::get_block_state(int wx, int wy, int wz) const {
    if (wy < 0 || wy >= 256) return 0u;
    const ChunkColumn16* c = find_chunk(wx >> 4, wz >> 4);
    if (!c) return 0u;
    return c->get_state(wx & 15, wy, wz & 15);
}

uint8_t ChunkWorld::get_block_light(int wx, int wy, int wz) const {
    if (wy < 0 || wy >= 256) return 0u;
    const ChunkColumn16* c = find_chunk(wx >> 4, wz >> 4);
    if (!c) return 0u;
    return c->get_block_light(wx & 15, wy, wz & 15);
}

uint8_t ChunkWorld::get_sky_light(int wx, int wy, int wz) const {
    if (wy < 0) return 0u;
    if (wy >= 256) return 15u;
    const ChunkColumn16* c = find_chunk(wx >> 4, wz >> 4);
    if (!c) return 15u;
    return c->get_sky_light(wx & 15, wy, wz & 15);
}

uint8_t ChunkWorld::get_biome(int wx, int wz) const {
    const ChunkColumn16* c = find_chunk(wx >> 4, wz >> 4);
    if (!c) return 1u;
    return c->get_biome(wx & 15, wz & 15);
}

void ChunkWorld::set_block_light(int wx, int wy, int wz, uint8_t v) {
    if (wy < 0 || wy >= 256) return;
    get_or_create(wx >> 4, wz >> 4).set_block_light(wx & 15, wy, wz & 15, v);
}

void ChunkWorld::set_sky_light(int wx, int wy, int wz, uint8_t v) {
    if (wy < 0 || wy >= 256) return;
    get_or_create(wx >> 4, wz >> 4).set_sky_light(wx & 15, wy, wz & 15, v);
}

void ChunkWorld::set_biome(int wx, int wz, uint8_t b) {
    get_or_create(wx >> 4, wz >> 4).set_biome(wx & 15, wz & 15, b);
}

void ChunkWorld::refresh_light_after_edit(int wx, int wy, int wz, uint16_t state) {
    const uint16_t bid = state >> 4;
    const ChunkColumn16* existing = find_chunk(wx >> 4, wz >> 4);
    if (!existing) return;
    ChunkColumn16& col = chunks_.find({wx >> 4, wz >> 4})->second;
    const bool is_transparent = (bid == 0 || bid == 6 || bid == 18 || bid == 20 || bid == 26 ||
                                 bid == 27 || bid == 28 || bid == 30 || bid == 31 || bid == 32 ||
                                 bid == 34 || bid == 37 || bid == 38 || bid == 39 || bid == 40 ||
                                 bid == 44 || bid == 50 || bid == 51 || bid == 52 || bid == 53 ||
                                 bid == 54 || bid == 55 || bid == 59 || bid == 60 || bid == 63 ||
                                 bid == 64 || bid == 65 || bid == 66 || bid == 67 || bid == 68 ||
                                 bid == 69 || bid == 70 || bid == 71 || bid == 72 || bid == 75 ||
                                 bid == 76 || bid == 77 || bid == 78 || bid == 79 || bid == 81 ||
                                 bid == 83 || bid == 85 || bid == 88 || bid == 92 || bid == 93 ||
                                 bid == 94 || bid == 95 || bid == 96 || bid == 101 || bid == 102 ||
                                 bid == 104 || bid == 105 || bid == 106 || bid == 107 || bid == 108 ||
                                 bid == 109 || bid == 111 || bid == 113 || bid == 114 || bid == 115 ||
                                 bid == 116 || bid == 117 || bid == 118 || bid == 119 || bid == 120 ||
                                 bid == 122 || bid == 126 || bid == 127 || bid == 128 || bid == 130 ||
                                 bid == 131 || bid == 132 || bid == 134 || bid == 135 || bid == 136 ||
                                 bid == 138 || bid == 139 || bid == 140 || bid == 141 || bid == 142 ||
                                 bid == 143 || bid == 144 || bid == 145 || bid == 146 || bid == 147 ||
                                 bid == 148 || bid == 149 || bid == 150 || bid == 151 || bid == 154 ||
                                 bid == 156 || bid == 157 || bid == 160 || bid == 161 || bid == 163 ||
                                 bid == 164 || bid == 165 || bid == 167 || bid == 171 || bid == 175 ||
                                 bid == 176 || bid == 177 || bid == 178 || bid == 180 || bid == 182 ||
                                 (bid >= 183 && bid <= 197));
    static constexpr int kD6[6][3] = {
        {0, 1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}
    };
    const int lx = wx & 15, lz = wz & 15;
    if (!is_transparent) {
        // Placing an opaque block blocks skylight directly inside and dims the column below it.
        if (col.has_skylight) {
            col.set_sky_light(lx, wy, lz, 0u);
            for (int dy = 1; dy <= 16 && wy - dy >= 0; ++dy) {
                if (get_block_state(wx, wy - dy, wz) != 0u) break;
                int max_nb = 0;
                for (int d = 1; d <= 4; ++d) {
                    max_nb = std::max(max_nb, static_cast<int>(get_sky_light(wx + kD6[d][0], wy - dy, wz + kD6[d][2])));
                }
                const uint8_t dimmed = static_cast<uint8_t>(std::max(0, max_nb - 1));
                col.set_sky_light(lx, wy - dy, lz, dimmed);
                mark_block_dirty(wx, wy - dy, wz);
            }
        }
        uint8_t emit_blk = 0u;
        if (bid == 89 || bid == 138 || bid == 169 || bid == 124) emit_blk = 15u;
        else if (bid == 91) emit_blk = 15u;
        col.set_block_light(lx, wy, lz, emit_blk);
        return;
    }

    const uint8_t above_sky = col.has_skylight ? get_sky_light(wx, wy + 1, wz) : 0u;
    int best_sky = 0;
    int best_blk = 0;
    for (const auto& d : kD6) {
        if (col.has_skylight) {
            best_sky = std::max(best_sky, static_cast<int>(get_sky_light(wx + d[0], wy + d[1], wz + d[2])));
        }
        best_blk = std::max(best_blk, static_cast<int>(get_block_light(wx + d[0], wy + d[1], wz + d[2])));
    }
    const uint8_t new_sky = col.has_skylight
        ? ((above_sky == 15u) ? 15u : static_cast<uint8_t>(std::max(0, best_sky - 1)))
        : 0u;
    uint8_t emit_blk = 0u;
    if (bid == 10 || bid == 11 || bid == 51 || bid == 89 || bid == 138 || bid == 169) emit_blk = 15u;
    else if (bid == 50) emit_blk = 14u;
    else if (bid == 76) emit_blk = 7u;
    const uint8_t new_blk = std::max(emit_blk, static_cast<uint8_t>(std::max(0, best_blk - 1)));
    if (col.has_skylight) col.set_sky_light(lx, wy, lz, new_sky);
    col.set_block_light(lx, wy, lz, new_blk);
    if (col.has_skylight && state == 0u && new_sky == 15u) {
        for (int dy = 1; dy <= 16 && wy - dy >= 0; ++dy) {
            if (get_block_state(wx, wy - dy, wz) != 0u) break;
            col.set_sky_light(lx, wy - dy, lz, 15u);
            mark_block_dirty(wx, wy - dy, wz);
        }
    }
}

bool ChunkWorld::set_block_state(int wx, int wy, int wz, uint16_t state) {
    if (wy < 0 || wy >= 256) return false;
    const int32_t cx = wx >> 4;
    const int32_t cz = wz >> 4;
    const int32_t sy = wy >> 4;
    auto it = chunks_.find({cx, cz});
    if (it == chunks_.end()) return false;
    const bool emptied = it->second.set_state(wx & 15, wy, wz & 15, state);
    if (emptied) {
        unloaded_sections_.push_back({cx, sy, cz});
        air_sections_.push_back({cx, sy, cz});
    } else if (it->second.sections[sy]) {
        it->second.priority_dirty_mask |= static_cast<uint16_t>(1u << sy);
    }
    mark_block_dirty(wx, wy, wz);
    refresh_light_after_edit(wx, wy, wz, state);
    if (emptied) {
        const uint16_t bit = static_cast<uint16_t>(1u << sy);
        it->second.dirty_mask &= static_cast<uint16_t>(~bit);
        it->second.priority_dirty_mask &= static_cast<uint16_t>(~bit);
    }
    ++edit_version_;
    return true;
}

bool ChunkWorld::parse_chunk_column_payload(
    ChunkColumn16& col, uint16_t bitmask, bool continuous, bool has_skylight,
    const uint8_t* ptr, size_t avail, size_t& consumed) {
    int sec_count = 0;
    for (int sy = 0; sy < 16; ++sy) {
        if (bitmask & (1u << sy)) ++sec_count;
    }
    const size_t block_bytes = static_cast<size_t>(sec_count) * 8192u;
    const size_t block_light_bytes = static_cast<size_t>(sec_count) * 2048u;
    const size_t sky_light_bytes = has_skylight ? (static_cast<size_t>(sec_count) * 2048u) : 0u;
    const size_t biome_bytes = continuous ? 256u : 0u;
    const size_t needed = block_bytes + block_light_bytes + sky_light_bytes + biome_bytes;
    if (needed > avail) return false;

    size_t offset = 0;
    for (int sy = 0; sy < 16; ++sy) {
        if (bitmask & (1u << sy)) {
            const uint8_t* sec_src = ptr + offset;
            offset += 8192u;
            uint16_t non_air = 0u;
            uint16_t tmp_vals[4096];
            std::memcpy(tmp_vals, sec_src, 8192u);
            for (int i = 0; i < 4096; ++i) {
                non_air = static_cast<uint16_t>(non_air + (tmp_vals[i] != 0u ? 1u : 0u));
            }
            if (non_air == 0u) {
                const uint16_t bit = static_cast<uint16_t>(1u << sy);
                if (col.sections[sy]) {
                    col.sections[sy].reset();
                    col.non_air_count[sy] = 0u;
                    unloaded_sections_.push_back({col.cx, sy, col.cz});
                }
                col.dirty_mask &= static_cast<uint16_t>(~bit);
                col.priority_dirty_mask &= static_cast<uint16_t>(~bit);
                air_sections_.push_back({col.cx, sy, col.cz});
                mark_dirty_with_neighbors(col.cx, sy, col.cz);
                col.dirty_mask &= static_cast<uint16_t>(~bit);
            } else {
                if (!col.sections[sy]) {
                    col.sections[sy] = std::make_unique<uint16_t[]>(4096);
                }
                std::memcpy(col.sections[sy].get(), tmp_vals, 8192u);
                col.non_air_count[sy] = non_air;
                mark_dirty_with_neighbors(col.cx, sy, col.cz);
            }
        } else if (continuous) {
            if (col.sections[sy]) {
                col.sections[sy].reset();
                col.block_light[sy].reset();
                col.sky_light[sy].reset();
                col.non_air_count[sy] = 0u;
                unloaded_sections_.push_back({col.cx, sy, col.cz});
            }
            const uint16_t bit = static_cast<uint16_t>(1u << sy);
            col.dirty_mask &= static_cast<uint16_t>(~bit);
            col.priority_dirty_mask &= static_cast<uint16_t>(~bit);
            air_sections_.push_back({col.cx, sy, col.cz});
        }
    }
    col.has_skylight = has_skylight;
    // Parse block light nibble arrays (2048 B per present section — preserve even for all-air sections!)
    for (int sy = 0; sy < 16; ++sy) {
        if (bitmask & (1u << sy)) {
            if (!col.block_light[sy]) col.block_light[sy] = std::make_unique<uint8_t[]>(2048);
            std::memcpy(col.block_light[sy].get(), ptr + offset, 2048u);
            offset += 2048u;
        }
    }
    // Parse sky light nibble arrays when present (2048 B per present section — preserve even for all-air sections!)
    if (has_skylight) {
        for (int sy = 0; sy < 16; ++sy) {
            if (bitmask & (1u << sy)) {
                if (!col.sky_light[sy]) col.sky_light[sy] = std::make_unique<uint8_t[]>(2048);
                std::memcpy(col.sky_light[sy].get(), ptr + offset, 2048u);
                offset += 2048u;
            }
        }
    } else {
        for (int sy = 0; sy < 16; ++sy) col.sky_light[sy].reset();
    }
    // Parse biome column bytes (256 B when ground_up_continuous)
    if (continuous) {
        std::memcpy(col.biomes, ptr + offset, 256u);
        offset += 256u;
    }
    consumed = needed;
    ++edit_version_;
    return true;
}

bool ChunkWorld::apply_map_chunk(const uint8_t* data, size_t size) {
    ByteReader r(data, size);
    int32_t cx = 0, cz = 0;
    bool ground_up = false;
    uint16_t bitmask = 0;
    int32_t data_len = 0;
    if (!r.read_i32(cx) || !r.read_i32(cz) || !r.read_bool(ground_up) ||
        !r.read_u16(bitmask) || !r.read_varint(data_len) ||
        data_len < 0 || static_cast<size_t>(data_len) > r.remaining()) {
        return false;
    }

    if (ground_up && bitmask == 0u) {
        unload_chunk(cx, cz);
        return true;
    }

    ChunkColumn16& col = get_or_create(cx, cz);
    size_t consumed = 0;
    // Note: in 1.8.9 S21, whether skylight is present depends on dimension,
    // or can be inferred cleanly from data_len == block + blocklight + skylight + biome!
    int sec_count = 0;
    for (int sy = 0; sy < 16; ++sy) {
        if (bitmask & (1u << sy)) ++sec_count;
    }
    const size_t without_sky = static_cast<size_t>(sec_count) * (8192u + 2048u) + (ground_up ? 256u : 0u);
    const size_t with_sky = without_sky + static_cast<size_t>(sec_count) * 2048u;
    const bool has_sky = (static_cast<size_t>(data_len) >= with_sky);

    if (!parse_chunk_column_payload(col, bitmask, ground_up, has_sky,
                                    r.cursor(), static_cast<size_t>(data_len), consumed)) {
        return false;
    }
    return true;
}

bool ChunkWorld::apply_map_chunk_bulk(const uint8_t* data, size_t size) {
    ByteReader r(data, size);
    bool sky_light = false;
    int32_t col_count = 0;
    if (!r.read_bool(sky_light) || !r.read_varint(col_count) ||
        col_count < 0 || col_count > 4096) {
        return false;
    }

    struct Meta {
        int32_t cx;
        int32_t cz;
        uint16_t bitmask;
    };
    std::vector<Meta> metas(static_cast<size_t>(col_count));
    for (int32_t i = 0; i < col_count; ++i) {
        if (!r.read_i32(metas[static_cast<size_t>(i)].cx) ||
            !r.read_i32(metas[static_cast<size_t>(i)].cz) ||
            !r.read_u16(metas[static_cast<size_t>(i)].bitmask)) {
            return false;
        }
    }

    const uint8_t* ptr = r.cursor();
    size_t rem = r.remaining();
    for (int32_t i = 0; i < col_count; ++i) {
        const Meta& m = metas[static_cast<size_t>(i)];
        ChunkColumn16& col = get_or_create(m.cx, m.cz);
        size_t consumed = 0;
        if (!parse_chunk_column_payload(col, m.bitmask, true, sky_light, ptr, rem, consumed)) {
            return false;
        }
        ptr += consumed;
        rem -= consumed;
    }
    return true;
}

bool ChunkWorld::apply_multi_block_change(const uint8_t* data, size_t size) {
    ByteReader r(data, size);
    int32_t cx = 0, cz = 0, count = 0;
    if (!r.read_i32(cx) || !r.read_i32(cz) || !r.read_varint(count) ||
        count < 0 || count > 65536) {
        return false;
    }
    ChunkColumn16& col = get_or_create(cx, cz);
    for (int32_t i = 0; i < count; ++i) {
        uint8_t horiz = 0, wy = 0;
        int32_t block_state = 0;
        if (!r.read_u8(horiz) || !r.read_u8(wy) || !r.read_varint(block_state)) {
            return false;
        }
        const int lx = (horiz >> 4) & 0xF;
        const int lz = horiz & 0xF;
        const int32_t sy = static_cast<int32_t>(wy) >> 4;
        const bool emptied = col.set_state(lx, static_cast<int>(wy), lz, static_cast<uint16_t>(block_state));
        if (emptied) {
            unloaded_sections_.push_back({cx, sy, cz});
            air_sections_.push_back({cx, sy, cz});
        } else if (col.sections[sy]) {
            col.priority_dirty_mask |= static_cast<uint16_t>(1u << sy);
        }
        mark_block_dirty((cx << 4) + lx, static_cast<int>(wy), (cz << 4) + lz);
        refresh_light_after_edit((cx << 4) + lx, static_cast<int>(wy), (cz << 4) + lz, static_cast<uint16_t>(block_state));
        if (emptied) {
            const uint16_t bit = static_cast<uint16_t>(1u << sy);
            col.dirty_mask &= static_cast<uint16_t>(~bit);
            col.priority_dirty_mask &= static_cast<uint16_t>(~bit);
        }
    }
    ++edit_version_;
    return true;
}

bool ChunkWorld::apply_block_change(const uint8_t* data, size_t size) {
    ByteReader r(data, size);
    int32_t wx = 0, wy = 0, wz = 0, block_state = 0;
    if (!r.read_position(wx, wy, wz) || !r.read_varint(block_state)) {
        return false;
    }
    if (wy < 0 || wy >= 256) return true;
    const int32_t cx = wx >> 4;
    const int32_t cz = wz >> 4;
    const int32_t sy = wy >> 4;
    ChunkColumn16& col = get_or_create(cx, cz);
    const bool emptied = col.set_state(wx & 15, wy, wz & 15, static_cast<uint16_t>(block_state));
    if (emptied) {
        unloaded_sections_.push_back({cx, sy, cz});
        air_sections_.push_back({cx, sy, cz});
    } else if (col.sections[sy]) {
        col.priority_dirty_mask |= static_cast<uint16_t>(1u << sy);
    }
    mark_block_dirty(wx, wy, wz);
    refresh_light_after_edit(wx, wy, wz, static_cast<uint16_t>(block_state));
    if (emptied) {
        const uint16_t bit = static_cast<uint16_t>(1u << sy);
        col.dirty_mask &= static_cast<uint16_t>(~bit);
        col.priority_dirty_mask &= static_cast<uint16_t>(~bit);
    }
    ++edit_version_;
    return true;
}

bool ChunkWorld::handle_packet(int32_t packet_id, const uint8_t* data, size_t size) {
    switch (packet_id) {
        case p47::kS_MapChunk: return apply_map_chunk(data, size);
        case p47::kS_MapChunkBulk: return apply_map_chunk_bulk(data, size);
        case p47::kS_MultiBlockChange: return apply_multi_block_change(data, size);
        case p47::kS_BlockChange: return apply_block_change(data, size);
        default: return false;
    }
}

void ChunkWorld::pop_dirty_snapshots(
    size_t max_jobs, std::vector<DirtySnapshot>& out,
    int32_t cam_cx, int32_t cam_sy, int32_t cam_cz) {
    out.clear();
    if (max_jobs == 0u || clean_version_ == edit_version_) return;

    dirty_candidates_.clear();
    const uint64_t now = now_ns();
    bool waiting = false;
    for (auto& [coord, col] : chunks_) {
        uint16_t dm = col.dirty_mask;
        if (dm == 0u) continue;
        const int64_t dx = static_cast<int64_t>(coord.cx) - cam_cx;
        const int64_t dz = static_cast<int64_t>(coord.cz) - cam_cz;
        const int64_t horiz_d2 = dx * dx + dz * dz;
        // Every neighbor that arrives changes the faces at the border. A new column waits a moment for all four
        // instead of being built up to five times.
        const int32_t cx = coord.cx, cz = coord.cz;
        const bool settled = now - col.loaded_ns > 150000000ULL ||
                             (chunks_.contains({cx + 1, cz}) && chunks_.contains({cx - 1, cz}) && chunks_.contains({cx, cz + 1}) && chunks_.contains({cx, cz - 1}));
        while (dm != 0u) {
            const int sy = __builtin_ctz(static_cast<unsigned>(dm));
            const uint16_t bit = static_cast<uint16_t>(1u << sy);
            dm &= static_cast<uint16_t>(~bit);
            if (!col.sections[sy]) {
                col.dirty_mask &= static_cast<uint16_t>(~bit);
                col.priority_dirty_mask &= static_cast<uint16_t>(~bit);
                unloaded_sections_.push_back({coord.cx, sy, coord.cz});
                continue;
            }
            const int64_t dy = static_cast<int64_t>(sy) - cam_sy;
            const uint32_t d2 = static_cast<uint32_t>(
                std::min<int64_t>(horiz_d2 + dy * dy, 0xFFFFFFFFLL));
            const bool prio = (col.priority_dirty_mask & bit) != 0u;
            if (!settled && !prio) {
                waiting = true;
                continue;
            }
            const uint64_t key = (prio ? 0ULL : (1ULL << 32)) | static_cast<uint64_t>(d2);
            dirty_candidates_.push_back({key, &col, sy});
        }
    }
    if (dirty_candidates_.size() <= max_jobs && !waiting) clean_version_ = edit_version_;
    if (dirty_candidates_.empty()) return;

    const size_t take = std::min(max_jobs, dirty_candidates_.size());
    auto cmp = [](const DirtyCandidate& a, const DirtyCandidate& b) {
        return a.priority_key < b.priority_key;
    };
    if (dirty_candidates_.size() > take) {
        std::nth_element(dirty_candidates_.begin(),
                         dirty_candidates_.begin() + static_cast<ptrdiff_t>(take),
                         dirty_candidates_.end(), cmp);
    }
    std::sort(dirty_candidates_.begin(),
              dirty_candidates_.begin() + static_cast<ptrdiff_t>(take), cmp);

    out.reserve(take);
    for (size_t i = 0; i < take; ++i) {
        ChunkColumn16& col = *dirty_candidates_[i].col;
        const int sy = dirty_candidates_[i].sy;
        const uint16_t bit = static_cast<uint16_t>(1u << sy);
        col.dirty_mask &= static_cast<uint16_t>(~bit);
        col.priority_dirty_mask &= static_cast<uint16_t>(~bit);

        DirtySnapshot snap;
        snap.key = {col.cx, sy, col.cz};
        snap.padded.clear();

        const uint16_t* cur = col.sections[sy].get();
        for (int ly = 0; ly < 16; ++ly) {
            for (int lz = 0; lz < 16; ++lz) {
                std::memcpy(
                    &snap.padded.blocks[PaddedSection::index(1, ly + 1, lz + 1)],
                    &cur[ChunkColumn16::idx(0, ly, lz)],
                    16u * sizeof(uint16_t));
            }
        }

        if (const ChunkColumn16* px = find_chunk(col.cx + 1, col.cz); px && px->sections[sy]) {
            const uint16_t* p = px->sections[sy].get();
            for (int ly = 0; ly < 16; ++ly)
                for (int lz = 0; lz < 16; ++lz)
                    snap.padded.set_padded(17, ly + 1, lz + 1, p[ChunkColumn16::idx(0, ly, lz)]);
        }
        if (const ChunkColumn16* nx = find_chunk(col.cx - 1, col.cz); nx && nx->sections[sy]) {
            const uint16_t* p = nx->sections[sy].get();
            for (int ly = 0; ly < 16; ++ly)
                for (int lz = 0; lz < 16; ++lz)
                    snap.padded.set_padded(0, ly + 1, lz + 1, p[ChunkColumn16::idx(15, ly, lz)]);
        }
        if (sy < 15 && col.sections[sy + 1]) {
            const uint16_t* p = col.sections[sy + 1].get();
            for (int lz = 0; lz < 16; ++lz)
                std::memcpy(&snap.padded.blocks[PaddedSection::index(1, 17, lz + 1)],
                            &p[ChunkColumn16::idx(0, 0, lz)], 16u * sizeof(uint16_t));
        }
        if (sy > 0 && col.sections[sy - 1]) {
            const uint16_t* p = col.sections[sy - 1].get();
            for (int lz = 0; lz < 16; ++lz)
                std::memcpy(&snap.padded.blocks[PaddedSection::index(1, 0, lz + 1)],
                            &p[ChunkColumn16::idx(0, 15, lz)], 16u * sizeof(uint16_t));
        }
        if (const ChunkColumn16* pz = find_chunk(col.cx, col.cz + 1); pz && pz->sections[sy]) {
            const uint16_t* p = pz->sections[sy].get();
            for (int ly = 0; ly < 16; ++ly)
                std::memcpy(&snap.padded.blocks[PaddedSection::index(1, ly + 1, 17)],
                            &p[ChunkColumn16::idx(0, ly, 0)], 16u * sizeof(uint16_t));
        }
        if (const ChunkColumn16* nz = find_chunk(col.cx, col.cz - 1); nz && nz->sections[sy]) {
            const uint16_t* p = nz->sections[sy].get();
            for (int ly = 0; ly < 16; ++ly)
                std::memcpy(&snap.padded.blocks[PaddedSection::index(1, ly + 1, 0)],
                            &p[ChunkColumn16::idx(0, ly, 15)], 16u * sizeof(uint16_t));
        }

        out.push_back(std::move(snap));
    }
}

void ChunkWorld::build_padded_textured_snapshot(
    int32_t cx, int32_t sy, int32_t cz, PaddedTexturedSection& out) const {
    const ChunkColumn16* center = find_chunk(cx, cz);
    out.has_skylight = center ? center->has_skylight : true;
    const uint8_t default_sky = out.has_skylight ? 15u : 0u;
    std::memset(out.blocks, 0, sizeof(out.blocks));
    std::memset(out.sky_light, default_sky, sizeof(out.sky_light));
    std::memset(out.block_light, 0, sizeof(out.block_light));
    std::memset(out.biomes, 1, sizeof(out.biomes));

    const ChunkColumn16* cols[3][3]{};
    for (int dcz = -1; dcz <= 1; ++dcz) {
        for (int dcx = -1; dcx <= 1; ++dcx) {
            cols[dcz + 1][dcx + 1] = find_chunk(cx + dcx, cz + dcz);
        }
    }

    auto read_nibble = [](const uint8_t* arr, int lx, int ly, int lz) -> uint8_t {
        const size_t i = ChunkColumn16::idx(lx, ly, lz);
        const uint8_t b = arr[i >> 1];
        return (i & 1u) ? static_cast<uint8_t>((b >> 4) & 0xFu) : static_cast<uint8_t>(b & 0xFu);
    };

    for (int py = 0; py < 18; ++py) {
        const int wy = (sy << 4) + py - 1;
        if (wy < 0) {
            std::memset(&out.sky_light[PaddedTexturedSection::index(0, py, 0)], 0, 18 * 18);
            continue;
        }
        if (wy >= 256) continue;
        const int nsy = wy >> 4;
        const int nly = wy & 15;
        for (int pz = 0; pz < 18; ++pz) {
            const int lz_rel = pz - 1;
            const int cz_off = (lz_rel < 0) ? 0 : (lz_rel >= 16 ? 2 : 1);
            const int nlz = lz_rel & 15;
            for (int px = 0; px < 18; ++px) {
                const int lx_rel = px - 1;
                const int cx_off = (lx_rel < 0) ? 0 : (lx_rel >= 16 ? 2 : 1);
                const ChunkColumn16* c = cols[cz_off][cx_off];
                if (!c) continue;
                const int nlx = lx_rel & 15;
                const size_t dst = PaddedTexturedSection::index(px, py, pz);
                if (c->sections[nsy]) {
                    out.blocks[dst] = c->sections[nsy][ChunkColumn16::idx(nlx, nly, nlz)];
                }
                if (c->block_light[nsy]) {
                    out.block_light[dst] = read_nibble(c->block_light[nsy].get(), nlx, nly, nlz);
                }
                if (!c->has_skylight) {
                    out.sky_light[dst] = 0u;
                } else if (c->sky_light[nsy]) {
                    out.sky_light[dst] = read_nibble(c->sky_light[nsy].get(), nlx, nly, nlz);
                } else {
                    out.sky_light[dst] = 15u;
                }
            }
        }
    }

    for (int bz = -2; bz <= 17; ++bz) {
        const int cz_off = (bz < 0) ? 0 : (bz >= 16 ? 2 : 1);
        const int nlz = bz & 15;
        for (int bx = -2; bx <= 17; ++bx) {
            const int cx_off = (bx < 0) ? 0 : (bx >= 16 ? 2 : 1);
            const ChunkColumn16* c = cols[cz_off][cx_off];
            out.biomes[PaddedTexturedSection::biome_index(bx, bz)] =
                c ? c->get_biome(bx & 15, nlz) : 1u;
        }
    }
}

void ChunkWorld::pop_dirty_textured_snapshots(
    size_t max_jobs, std::vector<DirtyTexturedSnapshot>& out,
    int32_t cam_cx, int32_t cam_sy, int32_t cam_cz) {
    out.clear();
    if (max_jobs == 0u || clean_version_ == edit_version_) return;

    dirty_candidates_.clear();
    for (auto& [coord, col] : chunks_) {
        uint16_t dm = col.dirty_mask;
        if (dm == 0u) continue;
        const int64_t dx = static_cast<int64_t>(coord.cx) - cam_cx;
        const int64_t dz = static_cast<int64_t>(coord.cz) - cam_cz;
        const int64_t horiz_d2 = dx * dx + dz * dz;
        while (dm != 0u) {
            const int sy = __builtin_ctz(static_cast<unsigned>(dm));
            const uint16_t bit = static_cast<uint16_t>(1u << sy);
            dm &= static_cast<uint16_t>(~bit);
            if (!col.sections[sy]) {
                col.dirty_mask &= static_cast<uint16_t>(~bit);
                col.priority_dirty_mask &= static_cast<uint16_t>(~bit);
                unloaded_sections_.push_back({coord.cx, sy, coord.cz});
                continue;
            }
            const int64_t dy = static_cast<int64_t>(sy) - cam_sy;
            const uint32_t d2 = static_cast<uint32_t>(
                std::min<int64_t>(horiz_d2 + dy * dy, 0xFFFFFFFFLL));
            const bool prio = (col.priority_dirty_mask & bit) != 0u;
            const uint64_t key = (prio ? 0ULL : (1ULL << 32)) | static_cast<uint64_t>(d2);
            dirty_candidates_.push_back({key, &col, sy});
        }
    }
    if (dirty_candidates_.size() <= max_jobs) clean_version_ = edit_version_;
    if (dirty_candidates_.empty()) return;

    const size_t take = std::min(max_jobs, dirty_candidates_.size());
    auto cmp = [](const DirtyCandidate& a, const DirtyCandidate& b) {
        return a.priority_key < b.priority_key;
    };
    if (dirty_candidates_.size() > take) {
        std::nth_element(dirty_candidates_.begin(),
                         dirty_candidates_.begin() + static_cast<ptrdiff_t>(take),
                         dirty_candidates_.end(), cmp);
    }
    std::sort(dirty_candidates_.begin(),
              dirty_candidates_.begin() + static_cast<ptrdiff_t>(take), cmp);

    out.reserve(take);
    for (size_t i = 0; i < take; ++i) {
        ChunkColumn16& col = *dirty_candidates_[i].col;
        const int sy = dirty_candidates_[i].sy;
        const uint16_t bit = static_cast<uint16_t>(1u << sy);
        col.dirty_mask &= static_cast<uint16_t>(~bit);
        col.priority_dirty_mask &= static_cast<uint16_t>(~bit);

        DirtyTexturedSnapshot snap;
        snap.key = {col.cx, sy, col.cz};
        snap.generation = generation_;
        snap.seq = ++snapshot_seq_;
        snap.urgent = (dirty_candidates_[i].priority_key >> 32) == 0u;
        build_padded_textured_snapshot(col.cx, sy, col.cz, snap.padded);
        out.push_back(std::move(snap));
    }
}

}  // namespace ss
